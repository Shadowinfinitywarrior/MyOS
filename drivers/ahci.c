#include "ahci.h"
#include "pci.h"
#include "driver.h"
#include "../kernel/paging.h"
#include "../kernel/pmm.h"
#include "../lib/string.h"
#include "../lib/printf.h"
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
    uint8_t reserved[0xA0-0x2C];
    hba_port_t ports[32];
} PACKED hba_mem_t;

static hba_mem_t *hba = NULL;
static int num_ports = 0;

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
        if (!(pi & (1 << i))) continue;
        hba_port_t *port = &hba->ports[i];
        uint32_t ssts = port->ssts;
        uint8_t det = ssts & 0x0F;
        if (det != 3) continue;
        if (port->sig != SATA_SIG_ATA) continue;
        uint64_t cl_phys = pmm_alloc_page();
        uint64_t fb_phys = pmm_alloc_page();
        if (cl_phys) memset((void *)(uintptr_t)cl_phys, 0, 4096);
        if (fb_phys) memset((void *)(uintptr_t)fb_phys, 0, 4096);
        port->clb = (uint32_t)(cl_phys & 0xFFFFFFFFULL);
        port->clbu = (uint32_t)(cl_phys >> 32);
        port->fb = (uint32_t)(fb_phys & 0xFFFFFFFFULL);
        port->fbu = (uint32_t)(fb_phys >> 32);
        port->cmd = 0x11; /* FRE | ST */
        num_ports++;
        kprintf("[AHCI] Port %d active\n", i);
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

int ahci_read(int port_idx, uint32_t lba, uint32_t count, void *buf) { (void)port_idx;(void)lba;(void)count;(void)buf; return -1; }
int ahci_write(int port_idx, uint32_t lba, uint32_t count, const void *buf) { (void)port_idx;(void)lba;(void)count;(void)buf; return -1; }
int ahci_get_port_count(void) { return num_ports; }
