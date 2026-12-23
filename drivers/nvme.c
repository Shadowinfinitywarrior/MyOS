#include "nvme.h"
#include "pci.h"
#include "driver.h"
#include "../kernel/paging.h"
#include "../lib/printf.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

static bool ready = false;
static volatile uint32_t *nvme_mmio = NULL;

void nvme_init(uint32_t bar) {
    void *mapped = paging_map_mmio((uint64_t)bar, 16384);
    if (!mapped) {
        driver_register("nvme", "storage", "error", "NVMe MMIO mapping failed");
        return;
    }
    nvme_mmio = (volatile uint32_t *)mapped;
    uint32_t vs = nvme_mmio[2]; /* NVMe VS register @ 0x08 */
    ready = true;
    kprintf("[NVMe] init at phys=0x%08X virt=0x%llx (VS=%u.%u)\n",
            bar, (unsigned long long)(uintptr_t)mapped, (vs >> 16) & 0xFFFF, (vs >> 8) & 0xFF);
    driver_register("nvme", "storage", "ready", "NVMe PCIe Solid State Storage Controller");
}

int nvme_probe(void) {
    pci_device_t dev;
    if (pci_find_by_class(0x01, 0x08, &dev)) {
        pci_enable_bus_master(dev.loc.bus, dev.loc.slot, dev.loc.func);
        uint64_t bar0 = pci_get_bar64(dev.loc.bus, dev.loc.slot, dev.loc.func, 0);
        if (bar0) {
            void *mapped = paging_map_mmio(bar0, 16384);
            if (mapped) {
                nvme_mmio = (volatile uint32_t *)mapped;
                ready = true;
                uint32_t vs = nvme_mmio[2];
                kprintf("[NVMe] PCI %02x:%02x.%x phys=0x%llx virt=0x%llx (VS=%u.%u)\n",
                        dev.loc.bus, dev.loc.slot, dev.loc.func,
                        (unsigned long long)bar0, (unsigned long long)(uintptr_t)mapped,
                        (vs >> 16) & 0xFFFF, (vs >> 8) & 0xFF);
                driver_register("nvme", "storage", "ready", "NVMe PCIe Solid State Storage Controller");
                return 0;
            }
        }
    }
    driver_register("nvme", "storage", "none", "NVMe controller not attached");
    return -1;
}

int nvme_read(uint64_t l, uint32_t c, void *b) { (void)l; (void)c; (void)b; return -1; }
int nvme_write(uint64_t l, uint32_t c, const void *b) { (void)l; (void)c; (void)b; return -1; }
uint64_t nvme_get_capacity(void) { return 0; }