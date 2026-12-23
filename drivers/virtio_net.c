#include "virtio_net.h"
#include "virtio.h"
#include "driver.h"
#include "../lib/printf.h"
#include "../net/net.h"
#include "../net/eth.h"
#include "../net/dhcp.h"
#include "../kernel/isr.h"
#include "../kernel/heap.h"
#include "../kernel/paging.h"
#include "../lib/string.h"

static virtio_device_t *g_net_dev = NULL;
static uint8_t g_mac[6] = {0};
#define VIRTIO_NET_HDRLEN 12
static uint8_t *g_rx_buffers[16];
static uint32_t g_rx_buffer_phys[16];
static uint8_t g_tx_buffer[2048];

static void virtio_net_irq(registers_t *regs) {
    (void)regs;
    if (!g_net_dev) return;

    /* Acknowledge the device ISR first: virtio asserts INTx as a level until
     * the guest reads this register, so skipping it re-fires the IRQ forever
     * (observed as an IRQ11 storm that froze the scheduler). The PIC EOI is
     * already sent by isr_handler before dispatching here. */
    if (g_net_dev->isr) {
        (void)*(volatile uint8_t *)g_net_dev->isr;
    }

    /* Reclaim completed TX descriptors so the TX free list does not leak.
     * RX stays poll-driven: virtio_net_receive() drains the used ring. */
    virtqueue_t *txq = g_net_dev->queues[1];
    if (txq) {
        uint32_t len;
        int idx;
        while ((idx = virtqueue_get_buf(txq, &len)) >= 0) {
            virtqueue_release_buf(txq, (uint16_t)idx);
        }
    }
}

int virtio_net_init(void) {
    g_net_dev = virtio_find_device(VIRTIO_DEV_NET);
    if (!g_net_dev) {
        kprintf("[VIRTIO-NET] no device\n");
        driver_register("virtio-net", "network", "none", "VirtIO-Net PCI NIC not attached");
        return -1;
    }

    virtio_device_reset(g_net_dev);
    virtio_set_status(g_net_dev, VIRTIO_STATUS_ACK | VIRTIO_STATUS_DRIVER);

    uint64_t features = virtio_get_features(g_net_dev);
    features &= ~(1ULL << VIRTIO_F_VERSION_1);
    virtio_set_features(g_net_dev, features);
    virtio_set_status(g_net_dev, VIRTIO_STATUS_ACK | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_OK);

    uint16_t mac_off = g_net_dev->transitional ? 0 : 8;
    virtio_read_config(g_net_dev, mac_off, g_mac, 6);
    kprintf("[VIRTIO-NET] MAC %02x:%02x:%02x:%02x:%02x:%02x\n",
            g_mac[0], g_mac[1], g_mac[2], g_mac[3], g_mac[4], g_mac[5]);

    if (virtio_setup_queue(g_net_dev, 0, 16) < 0) {
        kprintf("[VIRTIO-NET] rx queue setup failed\n");
        return -1;
    }
    if (virtio_setup_queue(g_net_dev, 1, 16) < 0) {
        kprintf("[VIRTIO-NET] tx queue setup failed\n");
        return -1;
    }

    virtqueue_t *rxq = g_net_dev->queues[0];
    for (int i = 0; i < 16; i++) {
        g_rx_buffers[i] = (uint8_t *)kmalloc(2048);
        if (!g_rx_buffers[i]) return -1;
        g_rx_buffer_phys[i] = paging_get_physical((uint64_t)(uintptr_t)g_rx_buffers[i]);
        vring_desc_t sg;
        sg.addr = g_rx_buffer_phys[i];
        sg.len = 2048;
        sg.flags = VRING_DESC_F_WRITE;
        virtqueue_add_buf(rxq, &sg, 0, 1);
    }
    virtqueue_kick(g_net_dev, 0);

    /* IRQ handler only acknowledges the device ISR and reclaims TX
     * descriptors; the protocol stack stays poll-driven. An earlier version
     * processed RX inside the handler and crashed mid-spin: during the boot
     * DHCP wait interrupts are off, and once on, the handler must not touch
     * the RX ring the poller is consuming. */
    if (g_net_dev->irq) {
        isr_register_handler(g_net_dev->irq + 32, virtio_net_irq);
        kprintf("[VIRTIO-NET] IRQ handler on line %u\n", g_net_dev->irq);
    }

    virtio_device_ready(g_net_dev);

    /* Register with the protocol stack so net_send/net_recv reach this NIC. */
    {
        static net_driver_t drv;
        drv.init = 0;
        drv.send = virtio_net_send;
        drv.recv = virtio_net_receive;
        net_register_driver(&drv);
        net_set_driver_name("virtio-net");
        eth_set_mac(g_mac);
        dhcp_set_mac(g_mac);
        driver_register("virtio-net", "network", "ready", "VirtIO-Net PCI Gigabit Virtual NIC");
    }

    kprintf("[VIRTIO-NET] init complete\n");
    return 0;
}

int virtio_net_send(uint8_t *data, uint16_t len) {
    if (!g_net_dev || len > 2048) return -1;
    virtqueue_t *txq = g_net_dev->queues[1];
    if (!txq) return -1;

    stac();
    memset(g_tx_buffer, 0, VIRTIO_NET_HDRLEN);
    memcpy(g_tx_buffer + VIRTIO_NET_HDRLEN, data, len);
    clac();

    vring_desc_t sg;
    sg.addr = paging_get_physical((uint64_t)(uintptr_t)g_tx_buffer);
    sg.len = len + VIRTIO_NET_HDRLEN;
    sg.flags = 0;
    int id = virtqueue_add_buf(g_net_dev->queues[1], &sg, 1, 0);
    virtqueue_kick(g_net_dev, 1);

    /* Wait for the device to consume the buffer before returning: QEMU reads
     * the TX descriptor in an asynchronous bottom half, so a second send that
     * reused g_tx_buffer immediately would corrupt the in-flight frame (the
     * device then transmits a mix of both frames - seen in pcap captures as
     * header-only duplicate frames). Poll the used ring; the IRQ handler
     * drains it too when interrupts are on, so this exits promptly. */
    for (int spin = 0; spin < 2000000; spin++) {
        uint32_t ulen;
        int done = virtqueue_get_buf(g_net_dev->queues[1], &ulen);
        if (done >= 0) {
            if (done != id) {
                /* Keep accounting sane if the ring wrapped past `id`. */
                virtqueue_release_buf(g_net_dev->queues[1], (uint16_t)done);
            }
            break;
        }
    }
    return len;
}

int virtio_net_receive(uint8_t *buf, uint16_t max_len) {
    if (!g_net_dev) return 0;
    virtqueue_t *rxq = g_net_dev->queues[0];
    if (!rxq) return 0;

    uint32_t len = 0;
    int id = virtqueue_get_buf(rxq, &len);
    if (id < 0) return 0;
    if (len <= VIRTIO_NET_HDRLEN) {
        virtqueue_release_buf(rxq, (uint16_t)id);
        vring_desc_t sg0;
        sg0.addr = g_rx_buffer_phys[id % 16];
        sg0.len = 2048;
        sg0.flags = VRING_DESC_F_WRITE;
        virtqueue_add_buf(rxq, &sg0, 0, 1);
        virtqueue_kick(g_net_dev, 0);
        return 0;
    }
    len -= VIRTIO_NET_HDRLEN;
    if (len > (uint32_t)max_len) len = max_len;

    uint16_t idx = id % 16;
    stac();
    memcpy(buf, g_rx_buffers[idx] + VIRTIO_NET_HDRLEN, len);
    clac();

    virtqueue_release_buf(rxq, (uint16_t)id);
    vring_desc_t sg;
    sg.addr = g_rx_buffer_phys[idx];
    sg.len = 2048;
    sg.flags = VRING_DESC_F_WRITE;
    virtqueue_add_buf(g_net_dev->queues[0], &sg, 0, 1);
    virtqueue_kick(g_net_dev, 0);
    return len;
}

const uint8_t *virtio_net_mac(void) {
    return g_mac;
}