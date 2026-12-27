#include "ahci.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "pci.h"
#include "driver.h"
#include "../kernel/paging.h"
#include "../kernel/pmm.h"
#include "../include/blkdev.h"
#include "../lib/printf.h"
#endif
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

#define MAX_AHCI_PORTS 8

typedef struct hba_port {
    uint32_t clb, clbu, fb, fbu, is, ie, cmd;
    uint32_t reserved0;
    uint32_t tfd;
    uint32_t sig;
    uint32_t ssts;
    uint32_t sctl;
    uint32_t serr;
    uint32_t sact;
    uint32_t ci;
    uint32_t sntf;
    uint32_t fbs;
    uint32_t reserved1[11];
} PACKED hba_port_t;

typedef struct hba_mem {
    uint32_t cap, ghc, is, pi, vs;
    uint32_t ccc_ctl, ccc_pts, em_loc, em_ctl, cap2, bohc;
    uint8_t reserved[0xA0 - 0x2C];
    hba_port_t ports[32];
} PACKED hba_mem_t;

typedef struct {
    int hw_port;
    uint64_t cl_phys;
    uint64_t fb_phys;
    uint64_t ct_phys;
    uint64_t sectors;
} ahci_port_state_t;

#ifndef MYOS_HOST_TEST
static hba_mem_t *hba = NULL;
static ahci_port_state_t port_states[MAX_AHCI_PORTS];
#endif
static int num_ports = 0;

int ahci_build_rw_fis(fis_reg_h2d_t *fis, uint8_t cmd, uint64_t lba, uint16_t count) {
    if (!fis) return -1;
    memset(fis, 0, sizeof(*fis));
    fis->fis_type = FIS_TYPE_REG_H2D;
    fis->c = 1;
    fis->command = cmd;
    fis->lba0 = (uint8_t)(lba & 0xFFU);
    fis->lba1 = (uint8_t)((lba >> 8) & 0xFFU);
    fis->lba2 = (uint8_t)((lba >> 16) & 0xFFU);
    fis->device = 1U << 6; /* LBA mode */
    fis->lba3 = (uint8_t)((lba >> 24) & 0xFFU);
    fis->lba4 = (uint8_t)((lba >> 32) & 0xFFU);
    fis->lba5 = (uint8_t)((lba >> 40) & 0xFFU);
    fis->countl = (uint8_t)(count & 0xFFU);
    fis->counth = (uint8_t)((count >> 8) & 0xFFU);
    return 0;
}

#ifndef MYOS_HOST_TEST
static int ahci_issue_cmd(int port_idx, uint8_t ata_cmd, uint64_t lba,
                          uint16_t count, uint64_t buf_phys, uint32_t bytes, int write) {
    if (!hba || port_idx < 0 || port_idx >= num_ports) return -1;
    ahci_port_state_t *ps = &port_states[port_idx];
    volatile hba_port_t *port = &hba->ports[ps->hw_port];

    for (volatile int spin = 0; spin < 1000000; spin++) {
        if (!(port->tfd & 0x88U)) break; /* BSY | DRQ clear */
    }
    if (port->tfd & 0x88U) return -1;

    port->is = 0xFFFFFFFFU;
    ahci_cmd_header_t *hdr = (ahci_cmd_header_t *)(uintptr_t)ps->cl_phys;
    memset(hdr, 0, sizeof(*hdr));
    hdr->cfl = sizeof(fis_reg_h2d_t) / 4;
    hdr->w = write ? 1 : 0;
    hdr->prdtl = 1;
    hdr->ctba = (uint32_t)(ps->ct_phys & 0xFFFFFFFFULL);
    hdr->ctbau = (uint32_t)(ps->ct_phys >> 32);

    ahci_cmd_table_t *tbl = (ahci_cmd_table_t *)(uintptr_t)ps->ct_phys;
    memset(tbl, 0, sizeof(*tbl));
    tbl->prdt[0].dba = (uint32_t)(buf_phys & 0xFFFFFFFFULL);
    tbl->prdt[0].dbau = (uint32_t)(buf_phys >> 32);
    tbl->prdt[0].dbc = bytes > 0 ? (bytes - 1U) : 0;
    tbl->prdt[0].i = 1;

    ahci_build_rw_fis((fis_reg_h2d_t *)tbl->cfis, ata_cmd, lba, count);
    port->ci = 1U;

    for (volatile int spin = 0; spin < 2000000; spin++) {
        if (!(port->ci & 1U)) {
            if (port->is & (1U << 30)) return -1; /* TFES */
            return 0;
        }
    }
    return -1;
}

static int ahci_blk_read(block_device_t *dev, uint64_t lba, uint32_t count, void *buf) {
    int idx = (int)(uintptr_t)dev->priv;
    return ahci_read(idx, (uint32_t)lba, count, buf);
}

static int ahci_blk_write(block_device_t *dev, uint64_t lba, uint32_t count, const void *buf) {
    int idx = (int)(uintptr_t)dev->priv;
    return ahci_write(idx, (uint32_t)lba, count, buf);
}

void ahci_init(uint32_t mmio_base) {
    void *mapped = paging_map_mmio((uint64_t)mmio_base, 0x2000);
    if (!mapped) {
        driver_register("ahci", "storage", "error", "AHCI MMIO mapping failed");
        return;
    }
    hba = (hba_mem_t *)mapped;
    hba->ghc |= AHCI_GHC_AE;
    uint32_t pi = hba->pi;
    kprintf("[AHCI] PI=0x%08X\n", pi);
    num_ports = 0;
    for (int i = 0; i < 32 && num_ports < MAX_AHCI_PORTS; i++) {
        if (!(pi & (1U << i))) continue;
        volatile hba_port_t *port = &hba->ports[i];
        uint8_t det = (uint8_t)(port->ssts & 0x0FU);
        if (det != 3) continue;
        if (port->sig != SATA_SIG_ATA) continue;

        uint64_t cl_phys = pmm_alloc_page();
        uint64_t fb_phys = pmm_alloc_page();
        uint64_t ct_phys = pmm_alloc_page();
        if (!cl_phys || !fb_phys || !ct_phys) continue;
        memset((void *)(uintptr_t)cl_phys, 0, 4096);
        memset((void *)(uintptr_t)fb_phys, 0, 4096);
        memset((void *)(uintptr_t)ct_phys, 0, 4096);

        port->cmd &= ~0x11U;
        for (volatile int s = 0; s < 500000; s++) {
            if (!(port->cmd & 0xC000U)) break;
        }
        port->clb = (uint32_t)(cl_phys & 0xFFFFFFFFULL);
        port->clbu = (uint32_t)(cl_phys >> 32);
        port->fb = (uint32_t)(fb_phys & 0xFFFFFFFFULL);
        port->fbu = (uint32_t)(fb_phys >> 32);
        port->cmd |= 0x11U; /* FRE | ST */

        int idx = num_ports++;
        port_states[idx].hw_port = i;
        port_states[idx].cl_phys = cl_phys;
        port_states[idx].fb_phys = fb_phys;
        port_states[idx].ct_phys = ct_phys;
        port_states[idx].sectors = 0;

        uint64_t id_phys = pmm_alloc_page();
        if (id_phys) {
            memset((void *)(uintptr_t)id_phys, 0, 4096);
            if (ahci_issue_cmd(idx, ATA_CMD_IDENTIFY, 0, 0, id_phys, 512, 0) == 0) {
                uint16_t *idw = (uint16_t *)(uintptr_t)id_phys;
                uint64_t lba48 = ((uint64_t)idw[103] << 48) | ((uint64_t)idw[102] << 32) |
                                 ((uint64_t)idw[101] << 16) | idw[100];
                if (lba48 == 0) {
                    lba48 = ((uint64_t)idw[61] << 16) | idw[60];
                }
                port_states[idx].sectors = lba48;
                if (lba48 > 0) {
                    char bname[16];
                    snprintf(bname, sizeof(bname), "ahci%d", idx);
                    blkdev_register(bname, lba48, (void *)(uintptr_t)idx,
                                    ahci_blk_read, ahci_blk_write, NULL);
                }
            }
            pmm_free_page(id_phys);
        }
        kprintf("[AHCI] Port %d active (sectors=%llu)\n", i,
                (unsigned long long)port_states[idx].sectors);
    }
    kprintf("[AHCI] %d ports\n", num_ports);
    driver_register("ahci", "storage", num_ports > 0 ? "ready" : "standby",
                    "SATA AHCI Storage Controller");
}

int ahci_probe(void) {
    pci_device_t dev;
    if (pci_find_by_class(0x01, 0x06, &dev)) {
        pci_enable_bus_master(dev.loc.bus, dev.loc.slot, dev.loc.func);
        uint64_t abar = pci_get_bar64(dev.loc.bus, dev.loc.slot, dev.loc.func, 5);
        if (abar) {
            ahci_init((uint32_t)abar);
            return 0;
        }
    }
    driver_register("ahci", "storage", "none", "SATA AHCI controller not attached");
    return -1;
}

int ahci_read(int port_idx, uint32_t lba, uint32_t count, void *buf) {
    if (!buf || count == 0) return -1;
    uint64_t bounce = pmm_alloc_page();
    if (!bounce) return -1;
    uint8_t *dst = (uint8_t *)buf;
    uint32_t done = 0;
    while (done < count) {
        uint32_t chunk = count - done;
        if (chunk > 8) chunk = 8;
        if (ahci_issue_cmd(port_idx, ATA_CMD_READ_DMA_EXT, (uint64_t)lba + done,
                           (uint16_t)chunk, bounce, chunk * 512U, 0) != 0) {
            pmm_free_page(bounce);
            return -1;
        }
        memcpy(dst + (size_t)done * 512U, (const void *)(uintptr_t)bounce,
               (size_t)chunk * 512U);
        done += chunk;
    }
    pmm_free_page(bounce);
    return 0;
}

int ahci_write(int port_idx, uint32_t lba, uint32_t count, const void *buf) {
    if (!buf || count == 0) return -1;
    uint64_t bounce = pmm_alloc_page();
    if (!bounce) return -1;
    const uint8_t *src = (const uint8_t *)buf;
    uint32_t done = 0;
    while (done < count) {
        uint32_t chunk = count - done;
        if (chunk > 8) chunk = 8;
        memcpy((void *)(uintptr_t)bounce, src + (size_t)done * 512U,
               (size_t)chunk * 512U);
        if (ahci_issue_cmd(port_idx, ATA_CMD_WRITE_DMA_EXT, (uint64_t)lba + done,
                           (uint16_t)chunk, bounce, chunk * 512U, 1) != 0) {
            pmm_free_page(bounce);
            return -1;
        }
        done += chunk;
    }
    pmm_free_page(bounce);
    return 0;
}
#else
int ahci_read(int port_idx, uint32_t lba, uint32_t count, void *buf) { (void)port_idx; (void)lba; (void)count; (void)buf; return -1; }
int ahci_write(int port_idx, uint32_t lba, uint32_t count, const void *buf) { (void)port_idx; (void)lba; (void)count; (void)buf; return -1; }
#endif

int ahci_get_port_count(void) { return num_ports; }
