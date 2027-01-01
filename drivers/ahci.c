#include "ahci.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "pci.h"
#include "driver.h"
#include "../kernel/paging.h"
#include "../kernel/pmm.h"
#include "../include/blkdev.h"
#include "../include/system.h"
#include "../lib/printf.h"
#endif
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

#define MAX_AHCI_PORTS 8

#define AHCI_CMD_ST   (1U << 0)
#define AHCI_CMD_FRE  (1U << 4)
#define AHCI_CMD_FR   (1U << 14)
#define AHCI_CMD_CR   (1U << 15)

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
    uint32_t devslp;
    uint32_t reserved1[10];
    uint32_t vendor[4];
} PACKED hba_port_t;

typedef struct hba_mem {
    uint32_t cap, ghc, is, pi, vs;
    uint32_t ccc_ctl, ccc_pts, em_loc, em_ctl, cap2, bohc;
    uint8_t reserved[0xA0 - 0x2C];
    uint8_t vendor[0x100 - 0xA0];
    hba_port_t ports[32];
} PACKED hba_mem_t;

_Static_assert(sizeof(hba_port_t) == 0x80, "hba_port_t must be 0x80 bytes per AHCI 1.3");
_Static_assert(offsetof(hba_port_t, tfd) == 0x20, "hba_port_t.tfd must be at offset 0x20");
_Static_assert(offsetof(hba_port_t, sig) == 0x24, "hba_port_t.sig must be at offset 0x24");
_Static_assert(offsetof(hba_port_t, ssts) == 0x28, "hba_port_t.ssts must be at offset 0x28");
_Static_assert(offsetof(hba_port_t, sctl) == 0x2C, "hba_port_t.sctl must be at offset 0x2C");
_Static_assert(offsetof(hba_port_t, serr) == 0x30, "hba_port_t.serr must be at offset 0x30");
_Static_assert(offsetof(hba_port_t, ci) == 0x38, "hba_port_t.ci must be at offset 0x38");
_Static_assert(offsetof(hba_mem_t, ports) == 0x100, "hba_mem_t.ports must start at offset 0x100");
_Static_assert(sizeof(hba_mem_t) == 0x1100, "hba_mem_t must be 0x1100 bytes per AHCI 1.3");

typedef struct {
    int hw_port;
    uint64_t cl_phys;
    uint64_t fb_phys;
    uint64_t ct_phys;
    uint64_t sectors;
} ahci_port_state_t;

#ifndef MYOS_HOST_TEST
static volatile hba_mem_t *hba = NULL;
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
static void ahci_stop_port(volatile hba_port_t *port) {
    port->cmd &= ~AHCI_CMD_ST;
    barrier();
    port->cmd &= ~AHCI_CMD_FRE;
    for (volatile int s = 0; s < 500000; s++) {
        if (!(port->cmd & (AHCI_CMD_FR | AHCI_CMD_CR))) break;
    }
    barrier();
}

static void ahci_start_port(volatile hba_port_t *port) {
    for (volatile int s = 0; s < 500000; s++) {
        if (!(port->cmd & AHCI_CMD_CR)) break;
    }
    port->cmd |= AHCI_CMD_FRE;
    barrier();
    port->cmd |= AHCI_CMD_ST;
    barrier();
}

static int ahci_issue_cmd(int port_idx, uint8_t ata_cmd, uint64_t lba,
                          uint16_t count, uint64_t buf_phys, uint32_t bytes, int write) {
    if (!hba || port_idx < 0 || port_idx >= num_ports) return -1;
    if (bytes > 0x400000U) return -1; /* PRD dbc is 22-bit (max 4 MiB) */
    ahci_port_state_t *ps = &port_states[port_idx];
    volatile hba_port_t *port = &hba->ports[ps->hw_port];

    for (volatile int spin = 0; spin < 1000000; spin++) {
        if (!(port->tfd & 0x88U)) break; /* BSY | DRQ clear */
    }
    if (port->tfd & 0x88U) return -1;

    port->is = 0xFFFFFFFFU;
    port->serr = 0xFFFFFFFFU;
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
    barrier();
    port->ci = 1U;
    barrier();

    for (volatile int spin = 0; spin < 2000000; spin++) {
        if (!(port->ci & 1U)) {
            barrier();
            if ((port->is & (1U << 30)) || (port->tfd & 0x01U)) {
                return -1; /* TFES or ERR */
            }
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
    if (!mmio_base) {
        driver_register("ahci", "storage", "error", "AHCI ABAR unassigned");
        return;
    }
    void *mapped = paging_map_mmio((uint64_t)mmio_base, 0x2000);
    if (!mapped) {
        driver_register("ahci", "storage", "error", "AHCI MMIO mapping failed");
        return;
    }
    hba = (volatile hba_mem_t *)mapped;
    if (hba->vs == 0xFFFFFFFFU) {
        hba = NULL;
        driver_register("ahci", "storage", "error", "AHCI controller unresponsive");
        return;
    }

    /* Enable AHCI mode (GHC.AE) before reading/programming port registers */
    hba->ghc |= AHCI_GHC_AE;
    barrier();
    uint32_t pi = hba->pi;

    num_ports = 0;
    for (int i = 0; i < 32 && num_ports < MAX_AHCI_PORTS; i++) {
        if (!(pi & (1U << i))) continue;

        volatile hba_port_t *port = &hba->ports[i];
        uint32_t ssts = port->ssts;
        uint8_t det = (uint8_t)(ssts & 0x0FU);
        uint8_t spd = (uint8_t)((ssts >> 4) & 0x0FU);
        uint8_t ipm = (uint8_t)((ssts >> 8) & 0x0FU);
        uint32_t sig = port->sig;
        uint32_t ssts_before = ssts;
        uint32_t sig_before = sig;

        if (det == 3U && ipm == 1U && sig == SATA_SIG_ATAPI) {
            kprintf("[AHCI] Port %d: ATAPI optical device (SIG=0x%08X), skipping\n",
                    i, sig);
            continue;
        }

        if (det != 3U || ipm != 1U || sig != SATA_SIG_ATA) {
            /* Stop command engine and FIS receive, then issue SATA COMRESET */
            ahci_stop_port(port);
            port->sctl = (port->sctl & ~0x0FU) | 1U;
            barrier();
            for (volatile int d = 0; d < 2000; d++) {
                io_wait();
            }
            port->sctl = (port->sctl & ~0x0FU);
            barrier();

            /* Bounded wait for link detection (DET == 3) */
            for (volatile int w = 0; w < 50000; w++) {
                if ((port->ssts & 0x0FU) == 3U) break;
                io_wait();
            }
            /* If device is present, wait briefly for BSY to clear / SIG to settle */
            if ((port->ssts & 0x0FU) == 3U && port->sig == 0U) {
                for (volatile int w = 0; w < 100000; w++) {
                    if (!(port->tfd & 0x80U) && port->sig != 0U) break;
                }
            }
            port->serr = 0xFFFFFFFFU;
            port->is = 0xFFFFFFFFU;
            barrier();

            ssts = port->ssts;
            det = (uint8_t)(ssts & 0x0FU);
            spd = (uint8_t)((ssts >> 4) & 0x0FU);
            ipm = (uint8_t)((ssts >> 8) & 0x0FU);
            sig = port->sig;

            if (ssts != ssts_before || sig != sig_before) {
                kprintf("[AHCI] Port %d COMRESET: SSTS=0x%08X DET=%u SPD=%u IPM=%u SIG=0x%08X\n",
                        i, ssts, det, spd, ipm, sig);
            }
        }

        if (det != 3U || ipm != 1U || sig != SATA_SIG_ATA) {
            if (sig == SATA_SIG_ATAPI) {
                kprintf("[AHCI] Port %d: ATAPI optical device (SIG=0x%08X), skipping\n",
                        i, sig);
            }
            continue;
        }

        uint64_t cl_phys = pmm_alloc_page();
        uint64_t fb_phys = pmm_alloc_page();
        uint64_t ct_phys = pmm_alloc_page();
        if (!cl_phys || !fb_phys || !ct_phys) {
            if (cl_phys) pmm_free_page(cl_phys);
            if (fb_phys) pmm_free_page(fb_phys);
            if (ct_phys) pmm_free_page(ct_phys);
            continue;
        }
        memset((void *)(uintptr_t)cl_phys, 0, 4096);
        memset((void *)(uintptr_t)fb_phys, 0, 4096);
        memset((void *)(uintptr_t)ct_phys, 0, 4096);
        barrier();

        ahci_stop_port(port);
        port->clb = (uint32_t)(cl_phys & 0xFFFFFFFFULL);
        port->clbu = (uint32_t)(cl_phys >> 32);
        port->fb = (uint32_t)(fb_phys & 0xFFFFFFFFULL);
        port->fbu = (uint32_t)(fb_phys >> 32);
        port->serr = 0xFFFFFFFFU;
        port->is = 0xFFFFFFFFU;
        barrier();
        ahci_start_port(port);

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
                barrier();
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
            } else {
                kprintf("[AHCI] Port %d: IDENTIFY failed (TFD=0x%08X IS=0x%08X SERR=0x%08X CI=0x%08X)\n",
                        i, port->tfd, port->is, port->serr, port->ci);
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
        if (dev.bar_is_io[5] || !abar) {
            kprintf("[AHCI] BAR5 unassigned or I/O on %02x:%02x.%x\n",
                    dev.loc.bus, dev.loc.slot, dev.loc.func);
            driver_register("ahci", "storage", "error", "SATA AHCI BAR5 invalid");
            return -1;
        }
        if (abar > 0xFFFFFFFFULL) {
            kprintf("[AHCI] Warning: BAR5 above 4GiB unsupported (0x%llx)\n",
                    (unsigned long long)abar);
            driver_register("ahci", "storage", "error", "SATA AHCI BAR5 above 4GiB unsupported");
            return -1;
        }
        kprintf("[AHCI] %02x:%02x.%x (%04x:%04x) ABAR=0x%llx\n",
                dev.loc.bus, dev.loc.slot, dev.loc.func, dev.vendor, dev.device,
                (unsigned long long)abar);
        ahci_init((uint32_t)abar);
        return 0;
    } else {
        kprintf("[AHCI] No AHCI controller found\n");
    }
    driver_register("ahci", "storage", "none", "SATA AHCI controller not attached");
    return -1;
}

int ahci_read(int port_idx, uint32_t lba, uint32_t count, void *buf) {
    if (!hba || port_idx < 0 || port_idx >= num_ports || !buf || count == 0) return -1;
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
        barrier();
        memcpy(dst + (size_t)done * 512U, (const void *)(uintptr_t)bounce,
               (size_t)chunk * 512U);
        done += chunk;
    }
    pmm_free_page(bounce);
    return 0;
}

int ahci_write(int port_idx, uint32_t lba, uint32_t count, const void *buf) {
    if (!hba || port_idx < 0 || port_idx >= num_ports || !buf || count == 0) return -1;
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
