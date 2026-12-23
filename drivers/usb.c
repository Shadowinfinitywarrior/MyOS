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

    if (pci_find_device(USB_XHCI_VENDOR, USB_XHCI_DEVICE, &info)) {
        bar0 = info.bar0_64 ? info.bar0_64 : (uint64_t)info.bar0;
        loc = info.loc;
        irq = info.irq_line;
        found = true;
        kprintf("[XHCI] found 0x%X:0x%X at %u:%u.%u IRQ line %u\n",
                info.vendor, info.device, loc.bus, loc.slot, loc.func, irq);
    } else if (pci_find_by_class_progif(0x0C, 0x03, 0x30, &pdev)) {
        bar0 = pci_get_bar64(pdev.loc.bus, pdev.loc.slot, pdev.loc.func, 0);
        loc = pdev.loc;
        irq = pdev.irq_line;
        found = true;
        kprintf("[XHCI] found generic xHCI 0x%X:0x%X at %u:%u.%u IRQ line %u\n",
                pdev.vendor, pdev.device, loc.bus, loc.slot, loc.func, irq);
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

int usb_probe(usb_dev_t *d) {
    (void)d;
    return 0;
}