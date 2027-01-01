#include "usb.h"
#include "pci.h"
#include "xhci.h"
#include "driver.h"
#include "../lib/printf.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

#define USB_XHCI_VENDOR 0x1B36   /* RedHat */
#define USB_XHCI_DEVICE 0x000D   /* qemu-xhci */

int usb_init(void) {
    pci_dev_info_t info;
    pci_device_t pdev;
    uint64_t bar0 = 0;
    pci_loc_t loc = {0};
    uint8_t irq = 0;
    bool found = false;

    /* Try to find xHCI (USB 3.0) by vendor:device first */
    if (pci_find_device(USB_XHCI_VENDOR, USB_XHCI_DEVICE, &info)) {
        bar0 = info.bar0_64 ? info.bar0_64 : (uint64_t)info.bar0;
        loc = info.loc;
        irq = info.irq_line;
        found = true;
        kprintf("[XHCI] found 0x%X:0x%X at %u:%u.%u IRQ line %u\n",
                info.vendor, info.device, loc.bus, loc.slot, loc.func, irq);
    }
    /* Fall back to class-based search (0x0C=PCI, 0x03=PCI bridge, 0x30=USB host controller) */
    else if (pci_find_by_class_progif(0x0C, 0x03, 0x30, &pdev)) {
        bar0 = pci_get_bar64(pdev.loc.bus, pdev.loc.slot, pdev.loc.func, 0);
        loc = pdev.loc;
        irq = pdev.irq_line;
        found = true;
        kprintf("[XHCI] found generic xHCI 0x%X:0x%X at %u:%u.%u IRQ line %u\n",
                pdev.vendor, pdev.device, loc.bus, loc.slot, loc.func, irq);
    }
    /* Final fallback: direct PCI scan for known QEMU xHCI device at common locations */
    else {
        /* QEMU xHCI is typically at 00:03.0 or 00:03.1 */
        for (int bus = 0; bus < 8 && !found; bus++) {
            for (int slot = 0; slot < 4 && !found; slot++) {
                for (int func = 0; func < 8 && !found; func++) {
                    uint32_t vd = pci_read_cfg(bus, slot, func, 0x00);
                    if ((vd & 0xFFFF) == 0x1B36 && (vd >> 16) == 0x000D) {
                        bar0 = pci_get_bar64(bus, slot, func, 0);
                        loc.bus = bus;
                        loc.slot = slot;
                        loc.func = func;
                        irq = pci_read_cfg8(bus, slot, func, 0x3C);
                        found = true;
                        kprintf("[XHCI] found via direct scan 0x%X:0x%X at %u:%u.%u IRQ line %u\n",
                                0x1B36, 0x000D, bus, slot, func, irq);
                    }
                }
            }
        }
    }

    if (!found) {
        /* Detect EHCI (USB 2.0) for diagnostics, but do not pass its BAR to
         * xhci_init_pci() — EHCI uses an incompatible register layout. */
        if (pci_find_by_class_progif(0x0C, 0x03, 0x20, &pdev)) {
            kprintf("[EHCI] found USB 2.0 controller 0x%X:0x%X at %u:%u.%u (no EHCI driver yet)\n",
                    pdev.vendor, pdev.device, pdev.loc.bus, pdev.loc.slot, pdev.loc.func);
            driver_register("xhci", "usb", "none", "USB 2.0 EHCI detected (xHCI not attached)");
            return -1;
        }
    }

    if (!found) {
        kprintf("[XHCI] no controller found\n");
        driver_register("xhci", "usb", "none", "USB 3.0 xHCI controller not attached");
        return -1;
    }

    kprintf("[XHCI] BAR0 (MMIO base) = 0x%llx\n", (unsigned long long)bar0);
    xhci_init_pci(bar0, &loc, irq);
    int devs = xhci_enum_devices();
    driver_register("xhci", "usb", xhci_is_ready() ? "ready" : "error",
                    "QEMU USB 3.0 xHCI Host Controller");
    return devs;
}

int usb_hub_probe(usb_dev_t *hub) {
    if (!hub || hub->class != USB_CLASS_HUB) return -1;
    uint8_t ports = hub->ports ? hub->ports : 4;
    kprintf("[USB-HUB] Root/external hub %04x:%04x (%u downstream ports)\n",
            hub->vid, hub->pid, ports);
    return (int)ports;
}

int usb_probe(usb_dev_t *d) {
    if (!d) return -1;
    if (d->class == USB_CLASS_HUB) return usb_hub_probe(d);
    return 0;
}