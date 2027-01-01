#include "e1000.h"
#include "pci.h"
#include "driver.h"
#include "../kernel/paging.h"
#include "../kernel/pmm.h"
#include "../kernel/isr.h"
#include "../kernel/timer.h"
#include "../net/net.h"
#include "../net/eth.h"
#include "../net/dhcp.h"
#include "../lib/string.h"
#include "../lib/printf.h"

#define E1000_REG_CTRL      0x0000
#define E1000_REG_STATUS    0x0008
#define E1000_REG_EERD      0x0014
#define E1000_REG_ICR       0x00C0
#define E1000_REG_IMS       0x00D0
#define E1000_REG_IMC       0x00D8
#define E1000_REG_RCTL      0x0100
#define E1000_REG_TCTL      0x0400
#define E1000_REG_RDBAL     0x2800
#define E1000_REG_RDBAH     0x2804
#define E1000_REG_RDLEN     0x2808
#define E1000_REG_RDH       0x2810
#define E1000_REG_RDT       0x2818
#define E1000_REG_TDBAL     0x3800
#define E1000_REG_TDBAH     0x3804
#define E1000_REG_TDLEN     0x3808
#define E1000_REG_TDH       0x3810
#define E1000_REG_TDT       0x3818
#define E1000_REG_RAL0      0x5400
#define E1000_REG_RAH0      0x5404

#define E1000_CTRL_SLU      (1u << 6)
#define E1000_CTRL_RST      (1u << 26)
#define E1000_STATUS_LU     (1u << 1)
#define E1000_RCTL_EN       (1u << 1)
#define E1000_RCTL_BAM      (1u << 15)
#define E1000_RCTL_BSIZE_2K (0u << 16)
#define E1000_RCTL_SECRC    (1u << 26)
#define E1000_TCTL_EN       (1u << 1)
#define E1000_TCTL_PSP      (1u << 3)

#define E1000_NUM_RX 16
#define E1000_NUM_TX 16

typedef struct {
    uint64_t addr;
    uint16_t length;
    uint16_t checksum;
    uint8_t  status;
    uint8_t  errors;
    uint16_t special;
} __attribute__((packed)) e1000_rx_desc_t;

typedef struct {
    uint64_t addr;
    uint16_t length;
    uint8_t  cso;
    uint8_t  cmd;
    uint8_t  status;
    uint8_t  css;
    uint16_t special;
} __attribute__((packed)) e1000_tx_desc_t;

static e1000_t nic;
static e1000_rx_desc_t rx_descs[E1000_NUM_RX] __attribute__((aligned(16)));
static e1000_tx_desc_t tx_descs[E1000_NUM_TX] __attribute__((aligned(16)));
static uint8_t rx_bufs[E1000_NUM_RX][2048] __attribute__((aligned(16)));
static uint8_t tx_bufs[E1000_NUM_TX][2048] __attribute__((aligned(16)));
static uint16_t rx_cur = 0;
static uint16_t tx_cur = 0;
static bool e1000_ready = false;

static inline uint32_t e1000_r32(uint32_t reg) {
    return *(volatile uint32_t *)((uintptr_t)nic.mmio_base + reg);
}
static inline void e1000_w32(uint32_t reg, uint32_t val) {
    *(volatile uint32_t *)((uintptr_t)nic.mmio_base + reg) = val;
}

static uint16_t e1000_read_eeprom(uint8_t addr) {
    e1000_w32(E1000_REG_EERD, 1u | ((uint32_t)addr << 8));
    for (int i = 0; i < 10000; i++) {
        uint32_t v = e1000_r32(E1000_REG_EERD);
        if (v & (1u << 4)) return (uint16_t)(v >> 16);
    }
    return 0xFFFF;
}

static void e1000_irq(registers_t *regs) {
    (void)regs;
    if (!e1000_ready) return;
    (void)e1000_r32(E1000_REG_ICR);
}

static int e1000_net_send_cb(uint8_t *buf, uint16_t len) {
    return e1000_send(buf, len) == 0 ? (int)len : -1;
}

static int e1000_net_recv_cb(uint8_t *buf, uint16_t max_len) {
    size_t len = max_len;
    if (e1000_recv(buf, &len) == 0) return (int)len;
    return 0;
}

int e1000_init(void) {
    pci_dev_info_t info;
    /* Intel 82540EM / 82545EM / 82574L Gigabit Ethernet */
    if (!pci_find_device(0x8086, 0x100E, &info) &&
        !pci_find_device(0x8086, 0x100F, &info) &&
        !pci_find_device(0x8086, 0x10D3, &info)) {
        nic.mmio_base = 0;
        nic.link_up = 0;
        driver_register("e1000", "network", "none",
                        "Intel PRO/1000 not attached (VirtIO-Net active)");
        return 0;
    }

    pci_enable_bus_master(info.loc.bus, info.loc.slot, info.loc.func);
    uint32_t raw_bar0 = pci_read_cfg(info.loc.bus, info.loc.slot, info.loc.func, 0x10);
    uint64_t bar0_phys = info.bar0_64 ? info.bar0_64 : (uint64_t)info.bar0;
    if ((raw_bar0 & 1u) || !bar0_phys) {
        driver_register("e1000", "network", "error", "E1000 BAR0 invalid or unassigned");
        return -1;
    }
    void *mapped = paging_map_mmio(bar0_phys, 128 * 1024);
    if (!mapped) {
        driver_register("e1000", "network", "error", "Failed to map E1000 MMIO BAR0");
        return -1;
    }
    nic.mmio_base = (uint64_t)(uintptr_t)mapped;
    if (e1000_r32(E1000_REG_STATUS) == 0xFFFFFFFFu) {
        nic.mmio_base = 0;
        driver_register("e1000", "network", "error", "E1000 controller unresponsive");
        return -1;
    }

    /* Reset NIC and mask interrupts during ring setup */
    e1000_w32(E1000_REG_IMC, 0xFFFFFFFFu);
    barrier();
    e1000_w32(E1000_REG_CTRL, e1000_r32(E1000_REG_CTRL) | E1000_CTRL_RST);
    barrier();
    for (volatile int i = 0; i < 10000; i++) {}
    for (int i = 0; i < 100000; i++) {
        if (!(e1000_r32(E1000_REG_CTRL) & E1000_CTRL_RST)) break;
    }
    barrier();
    e1000_w32(E1000_REG_IMC, 0xFFFFFFFFu);
    e1000_w32(E1000_REG_CTRL, e1000_r32(E1000_REG_CTRL) | E1000_CTRL_SLU);
    barrier();

    /* Read MAC from EEPROM or RAL0/RAH0 */
    uint16_t w0 = e1000_read_eeprom(0);
    if (w0 != 0xFFFF) {
        uint16_t w1 = e1000_read_eeprom(1);
        uint16_t w2 = e1000_read_eeprom(2);
        nic.mac_bytes[0] = (uint8_t)(w0 & 0xFF);
        nic.mac_bytes[1] = (uint8_t)(w0 >> 8);
        nic.mac_bytes[2] = (uint8_t)(w1 & 0xFF);
        nic.mac_bytes[3] = (uint8_t)(w1 >> 8);
        nic.mac_bytes[4] = (uint8_t)(w2 & 0xFF);
        nic.mac_bytes[5] = (uint8_t)(w2 >> 8);
    } else {
        uint32_t ral = e1000_r32(E1000_REG_RAL0);
        uint32_t rah = e1000_r32(E1000_REG_RAH0);
        nic.mac_bytes[0] = (uint8_t)(ral & 0xFF);
        nic.mac_bytes[1] = (uint8_t)((ral >> 8) & 0xFF);
        nic.mac_bytes[2] = (uint8_t)((ral >> 16) & 0xFF);
        nic.mac_bytes[3] = (uint8_t)((ral >> 24) & 0xFF);
        nic.mac_bytes[4] = (uint8_t)(rah & 0xFF);
        nic.mac_bytes[5] = (uint8_t)((rah >> 8) & 0xFF);
    }

    /* Setup RX ring */
    for (int i = 0; i < E1000_NUM_RX; i++) {
        rx_descs[i].addr = paging_virt_to_phys(rx_bufs[i]);
        rx_descs[i].status = 0;
    }
    barrier();
    uint64_t rdb_phys = paging_virt_to_phys(rx_descs);
    e1000_w32(E1000_REG_RDBAL, (uint32_t)(rdb_phys & 0xFFFFFFFFULL));
    e1000_w32(E1000_REG_RDBAH, (uint32_t)(rdb_phys >> 32));
    e1000_w32(E1000_REG_RDLEN, (uint32_t)(E1000_NUM_RX * sizeof(e1000_rx_desc_t)));
    e1000_w32(E1000_REG_RDH, 0);
    e1000_w32(E1000_REG_RDT, E1000_NUM_RX - 1);
    rx_cur = 0;
    barrier();
    e1000_w32(E1000_REG_RCTL, E1000_RCTL_EN | E1000_RCTL_BAM | E1000_RCTL_BSIZE_2K | E1000_RCTL_SECRC);

    /* Setup TX ring */
    for (int i = 0; i < E1000_NUM_TX; i++) {
        tx_descs[i].addr = paging_virt_to_phys(tx_bufs[i]);
        tx_descs[i].status = 1; /* DD */
        tx_descs[i].cmd = 0;
    }
    barrier();
    uint64_t tdb_phys = paging_virt_to_phys(tx_descs);
    e1000_w32(E1000_REG_TDBAL, (uint32_t)(tdb_phys & 0xFFFFFFFFULL));
    e1000_w32(E1000_REG_TDBAH, (uint32_t)(tdb_phys >> 32));
    e1000_w32(E1000_REG_TDLEN, (uint32_t)(E1000_NUM_TX * sizeof(e1000_tx_desc_t)));
    e1000_w32(E1000_REG_TDH, 0);
    e1000_w32(E1000_REG_TDT, 0);
    tx_cur = 0;
    barrier();
    e1000_w32(E1000_REG_TCTL, E1000_TCTL_EN | E1000_TCTL_PSP | (15u << 4) | (64u << 12));

    if (info.irq_line && info.irq_line < 16) {
        isr_register_handler((uint8_t)(32 + info.irq_line), e1000_irq);
    }

    /* Wait briefly for link-up (LU) using real millisecond ticks so KVM
     * does not race DHCPDISCOVER ahead of NIC link establishment. */
    uint32_t lu_start = timer_get_ms();
    int link_up = 0;
    for (uint32_t spin = 0; spin < 20000000u; spin++) {
        if (e1000_r32(E1000_REG_STATUS) & E1000_STATUS_LU) {
            link_up = 1;
            break;
        }
        if ((spin & 0x3FFu) == 0 && (uint32_t)(timer_get_ms() - lu_start) >= 500u) {
            break;
        }
        __asm__ __volatile__("pause");
    }

    nic.link_up = link_up ? 1 : 0;
    e1000_ready = true;
    kprintf("[E1000] Intel PRO/1000 at %02x:%02x.%x MAC=%02x:%02x:%02x:%02x:%02x:%02x BAR0=0x%llx IRQ=%u\n",
            info.loc.bus, info.loc.slot, info.loc.func,
            nic.mac_bytes[0], nic.mac_bytes[1], nic.mac_bytes[2],
            nic.mac_bytes[3], nic.mac_bytes[4], nic.mac_bytes[5],
            (unsigned long long)bar0_phys, info.irq_line);
    driver_register("e1000", "network", "ready", "Intel PRO/1000 Gigabit Ethernet Controller");

    if (net_current_driver == NULL) {
        static net_driver_t e1000_net_drv = {
            .init = NULL,
            .send = e1000_net_send_cb,
            .recv = e1000_net_recv_cb
        };
        net_register_driver(&e1000_net_drv);
        net_set_driver_name("e1000");
        eth_set_mac(nic.mac_bytes);
        dhcp_set_mac(nic.mac_bytes);
    }
    return 0;
}

int e1000_send(const void *pkt, size_t len) {
    if (!e1000_ready || !pkt || len == 0 || len > 1518) return -1;
    uint16_t cur = tx_cur;
    volatile e1000_tx_desc_t *d = &tx_descs[cur];
    memcpy(tx_bufs[cur], pkt, len);
    d->addr = paging_virt_to_phys(tx_bufs[cur]);
    d->length = (uint16_t)len;
    d->cmd = (1u << 0) | (1u << 1) | (1u << 3); /* EOP | IFCS | RS */
    d->status = 0;
    tx_cur = (uint16_t)((cur + 1) % E1000_NUM_TX);
    barrier();
    e1000_w32(E1000_REG_TDT, tx_cur);
    barrier();
    uint32_t tx_start = timer_get_ms();
    for (uint32_t spin = 0; spin < 5000000u; spin++) {
        if (d->status & 1) return 0;
        if ((spin & 0x3FFu) == 0 && (uint32_t)(timer_get_ms() - tx_start) >= 100u) {
            break;
        }
        __asm__ __volatile__("pause");
    }
    return 0;
}

int e1000_recv(void *pkt, size_t *len) {
    if (!e1000_ready || !pkt || !len) return -1;
    uint16_t cur = rx_cur;
    volatile e1000_rx_desc_t *d = &rx_descs[cur];
    if (!(d->status & 1)) return -1;
    barrier();
    uint16_t pkt_len = d->length;
    if (pkt_len > 2048) pkt_len = 2048;
    if (pkt_len > *len) pkt_len = (uint16_t)*len;
    memcpy(pkt, rx_bufs[cur], pkt_len);
    *len = pkt_len;
    d->status = 0;
    barrier();
    e1000_w32(E1000_REG_RDT, cur);
    rx_cur = (uint16_t)((cur + 1) % E1000_NUM_RX);
    return 0;
}

const uint8_t *e1000_mac(void) { return nic.mac_bytes; }
bool e1000_is_ready(void) { return e1000_ready; }