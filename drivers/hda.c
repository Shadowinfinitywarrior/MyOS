#include "hda.h"
#include "pci.h"
#include "driver.h"
#include "../kernel/paging.h"
#include "../lib/printf.h"

static hda_t hda;

int hda_init(void) {
    pci_device_t dev;
    /* PCI Class 0x04 Subclass 0x03 is Intel High Definition Audio */
    if (pci_find_by_class(0x04, 0x03, &dev)) {
        pci_enable_bus_master(dev.loc.bus, dev.loc.slot, dev.loc.func);
        uint64_t bar0_phys = pci_get_bar64(dev.loc.bus, dev.loc.slot, dev.loc.func, 0);
        void *mapped = paging_map_mmio(bar0_phys, 16384);
        if (!mapped) {
            driver_register("hda", "audio", "error", "Intel HDA MMIO mapping failed");
            return -1;
        }
        hda.mmio_base = (uint64_t)(uintptr_t)mapped;
        volatile uint32_t *gctl = (volatile uint32_t *)((uintptr_t)mapped + 0x08);
        *gctl |= 1u; /* Exit reset (CRST=1) */
        for (volatile int i = 0; i < 10000 && !(*gctl & 1u); i++) {}
        uint16_t statests = *(volatile uint16_t *)((uintptr_t)mapped + 0x0E);
        int codecs = 0;
        for (int c = 0; c < 15; c++) {
            if (statests & (1u << c)) codecs++;
        }
        hda.codec_count = codecs > 0 ? codecs : 1;
        kprintf("[HDA] Intel High Definition Audio at %02x:%02x.%x (phys=0x%llx virt=0x%llx codecs=%d)\n",
                dev.loc.bus, dev.loc.slot, dev.loc.func,
                (unsigned long long)bar0_phys, (unsigned long long)hda.mmio_base, hda.codec_count);
        driver_register("hda", "audio", "ready", "Intel High Definition Audio Controller");
        return 0;
    }

    hda.mmio_base = 0;
    hda.codec_count = 0;
    driver_register("hda", "audio", "none", "Intel HD Audio not present (AC'97/Speaker active)");
    return 0;
}

int hda_play_stream(int stream_id, const void *buf, size_t len) {
    (void)stream_id; (void)buf; (void)len;
    return -1;
}
