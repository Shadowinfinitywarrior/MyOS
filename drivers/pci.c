#include "pci.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

static uint32_t pci_make_addr(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    return 0x80000000u                       /* config enable */
         | ((uint32_t)bus << 16)
         | ((uint32_t)slot << 11)
         | ((uint32_t)func << 8)
         | (offset & 0xFC);
}

uint32_t pci_read_cfg(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    outl(PCI_CONFIG_ADDRESS, pci_make_addr(bus, slot, func, offset));
    return inl(PCI_CONFIG_DATA);
}

uint8_t pci_read_cfg8(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    uint32_t v = pci_read_cfg(bus, slot, func, offset & 0xFC);
    return (uint8_t)(v >> ((offset & 3) * 8));
}

uint16_t pci_read_cfg16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    uint32_t v = pci_read_cfg(bus, slot, func, offset & 0xFE);
    return (uint16_t)(v >> ((offset & 2) * 8));
}

void pci_write_cfg(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t value) {
    outl(PCI_CONFIG_ADDRESS, pci_make_addr(bus, slot, func, offset));
    outl(PCI_CONFIG_DATA, value);
}

int pci_find_device(uint16_t vendor, uint16_t device, pci_dev_info_t *info) {
    for (int bus = 0; bus < 256; bus++) {
        for (int slot = 0; slot < 32; slot++) {
            for (int func = 0; func < 8; func++) {
                uint32_t vd = pci_read_cfg(bus, slot, func, 0x00);
                if ((vd & 0xFFFF) == 0xFFFF) {
                    if (func == 0) break;   /* empty slot, skip remaining funcs */
                    continue;
                }
                if ((vd & 0xFFFF) != vendor || (vd >> 16) != device)
                    continue;

                if (info) {
                    info->loc.bus  = (uint8_t)bus;
                    info->loc.slot = (uint8_t)slot;
                    info->loc.func = (uint8_t)func;
                    info->vendor   = (uint16_t)(vd & 0xFFFF);
                    info->device   = (uint16_t)(vd >> 16);

                    /* BAR0 decode: i/o or mmio flag in bit0, 64-bit marker in bit2. */
                    uint32_t bar0_lo = pci_read_cfg(bus, slot, func, 0x10);
                    if (bar0_lo & 0x01) {
                        info->bar0_64 = bar0_lo & 0xFFFFFFFCULL;
                        info->bar0 = (uint32_t)info->bar0_64;
                    } else if (bar0_lo & 0x04) {
                        uint32_t bar0_hi = pci_read_cfg(bus, slot, func, 0x14);
                        info->bar0_64 = ((uint64_t)bar0_hi << 32) | (bar0_lo & 0xFFFFFFF0ULL);
                        info->bar0 = bar0_hi ? 0 : (bar0_lo & 0xFFFFFFF0u);
                    } else {
                        info->bar0_64 = bar0_lo & 0xFFFFFFF0ULL;
                        info->bar0 = bar0_lo & 0xFFFFFFF0u;
                    }

                    info->irq_line = pci_read_cfg8(bus, slot, func, 0x3C);
                }
                return 1;
            }
        }
    }
    return 0;
}

#define MAX_PCI_DEVICES 64
static pci_device_t pci_devices[MAX_PCI_DEVICES];
static int pci_dev_count = 0;

int pci_device_count(void) {
    return pci_dev_count;
}

const pci_device_t *pci_get_device(int idx) {
    if (idx < 0 || idx >= pci_dev_count) return NULL;
    return &pci_devices[idx];
}

int pci_find_by_class(uint8_t class_code, uint8_t subclass, pci_device_t *out) {
    for (int i = 0; i < pci_dev_count; i++) {
        if (pci_devices[i].class_code == class_code && pci_devices[i].subclass == subclass) {
            if (out) *out = pci_devices[i];
            return 1;
        }
    }
    return 0;
}

int pci_find_by_class_progif(uint8_t class_code, uint8_t subclass, uint8_t progif, pci_device_t *out) {
    for (int i = 0; i < pci_dev_count; i++) {
        if (pci_devices[i].class_code == class_code &&
            pci_devices[i].subclass == subclass &&
            pci_devices[i].progif == progif) {
            if (out) *out = pci_devices[i];
            return 1;
        }
    }
    return 0;
}

int pci_enable_bus_master(uint8_t bus, uint8_t slot, uint8_t func) {
    uint16_t cmd = pci_read_cfg16(bus, slot, func, 0x04);
    cmd |= (1 << 0) | (1 << 1) | (1 << 2); /* I/O Space + Memory Space + Bus Master */
    pci_write_cfg(bus, slot, func, 0x04, (uint32_t)cmd);
    return 0;
}

uint32_t pci_get_bar(uint8_t bus, uint8_t slot, uint8_t func, int bar_idx) {
    if (bar_idx < 0 || bar_idx > 5) return 0;
    uint32_t raw = pci_read_cfg(bus, slot, func, 0x10 + (bar_idx * 4));
    if (raw & 1) {
        return raw & ~0x3u; /* I/O Port */
    } else {
        return raw & ~0xFu; /* MMIO Base */
    }
}

uint64_t pci_get_bar64(uint8_t bus, uint8_t slot, uint8_t func, int bar_idx) {
    if (bar_idx < 0 || bar_idx > 5) return 0;
    uint32_t raw = pci_read_cfg(bus, slot, func, (uint8_t)(0x10 + bar_idx * 4));
    if (raw & 1) {
        return (uint64_t)(raw & ~0x3u);
    }
    uint64_t addr = (uint64_t)(raw & ~0xFu);
    if ((raw & 0x6u) == 0x4u && bar_idx < 5) {
        uint32_t hi = pci_read_cfg(bus, slot, func, (uint8_t)(0x10 + (bar_idx + 1) * 4));
        addr |= ((uint64_t)hi << 32);
    }
    return addr;
}

void pci_init(void) {
    pci_dev_count = 0;

    for (int bus = 0; bus < 256; bus++) {
        for (int slot = 0; slot < 32; slot++) {
            uint32_t vd0 = pci_read_cfg((uint8_t)bus, (uint8_t)slot, 0, 0x00);
            if ((vd0 & 0xFFFF) == 0xFFFF || (vd0 & 0xFFFF) == 0x0000) continue;

            uint8_t ht0 = pci_read_cfg8((uint8_t)bus, (uint8_t)slot, 0, 0x0E);
            int max_func = (ht0 & 0x80) ? 8 : 1;

            for (int func = 0; func < max_func; func++) {
                uint32_t vd = (func == 0) ? vd0 : pci_read_cfg((uint8_t)bus, (uint8_t)slot, (uint8_t)func, 0x00);
                uint16_t vendor = (uint16_t)(vd & 0xFFFF);
                uint16_t device = (uint16_t)(vd >> 16);

                if (vendor == 0xFFFF || vendor == 0x0000) {
                    continue;
                }

                if (pci_dev_count < MAX_PCI_DEVICES) {
                    pci_device_t *dev = &pci_devices[pci_dev_count++];
                    dev->loc.bus = (uint8_t)bus;
                    dev->loc.slot = (uint8_t)slot;
                    dev->loc.func = (uint8_t)func;
                    dev->vendor = vendor;
                    dev->device = device;
                    dev->header_type = pci_read_cfg8((uint8_t)bus, (uint8_t)slot, (uint8_t)func, 0x0E);

                    uint32_t class_rev = pci_read_cfg((uint8_t)bus, (uint8_t)slot, (uint8_t)func, 0x08);
                    dev->revision = (uint8_t)(class_rev & 0xFF);
                    dev->progif = (uint8_t)((class_rev >> 8) & 0xFF);
                    dev->subclass = (uint8_t)((class_rev >> 16) & 0xFF);
                    dev->class_code = (uint8_t)((class_rev >> 24) & 0xFF);

                    dev->irq_line = pci_read_cfg8((uint8_t)bus, (uint8_t)slot, (uint8_t)func, 0x3C);

                    for (int b = 0; b < 6; b++) {
                        uint32_t raw_bar = pci_read_cfg((uint8_t)bus, (uint8_t)slot, (uint8_t)func, 0x10 + b * 4);
                        if (raw_bar & 1) {
                            dev->bar_is_io[b] = 1;
                            dev->bars[b] = raw_bar & ~0x3u;
                            dev->bars64[b] = dev->bars[b];
                        } else {
                            dev->bar_is_io[b] = 0;
                            dev->bars[b] = raw_bar & ~0xFu;
                            dev->bars64[b] = dev->bars[b];
                            if ((raw_bar & 0x6u) == 0x4u && b < 5) {
                                uint32_t hi = pci_read_cfg((uint8_t)bus, (uint8_t)slot, (uint8_t)func, 0x10 + (b + 1) * 4);
                                dev->bars64[b] |= ((uint64_t)hi << 32);
                                b++;
                                dev->bar_is_io[b] = 0;
                                dev->bars[b] = hi;
                                dev->bars64[b] = 0;
                            }
                        }
                    }
                }
            }
        }
    }
}