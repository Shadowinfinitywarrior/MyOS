#include "gpu_vendor.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "pci.h"
#include "driver.h"
#include "../lib/printf.h"
#endif

static gpu_device_t g_primary_gpu;

int gpu_vendor_identify(uint16_t vendor_id, uint16_t device_id, gpu_device_t *out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    out->present = 1;
    out->vendor_id = vendor_id;
    out->device_id = device_id;
    out->crtc_width = 1600;
    out->crtc_height = 900;

    switch (vendor_id) {
        case GPU_VENDOR_INTEL:
            out->arch = GPU_ARCH_INTEL_GEN;
            out->vram_size = 256ULL * 1024ULL * 1024ULL;
            return 0;
        case GPU_VENDOR_AMD:
            out->arch = GPU_ARCH_AMD_RDNA;
            out->vram_size = 512ULL * 1024ULL * 1024ULL;
            return 0;
        case GPU_VENDOR_NVIDIA:
            out->arch = GPU_ARCH_NVIDIA_NV;
            out->vram_size = 512ULL * 1024ULL * 1024ULL;
            return 0;
        case GPU_VENDOR_QEMU:
        case GPU_VENDOR_VIRTIO:
            out->arch = GPU_ARCH_BGA_VIRTIO;
            out->vram_size = 64ULL * 1024ULL * 1024ULL;
            return 0;
        default:
            out->arch = GPU_ARCH_UNKNOWN;
            return -1;
    }
}

int gpu_vendor_probe(void) {
    memset(&g_primary_gpu, 0, sizeof(g_primary_gpu));
#ifndef MYOS_HOST_TEST
    pci_device_t dev;
    if (pci_find_by_class(0x03, 0x00, &dev)) {
        pci_enable_bus_master(dev.loc.bus, dev.loc.slot, dev.loc.func);
        gpu_vendor_identify(dev.vendor, dev.device, &g_primary_gpu);
        g_primary_gpu.mmio_bar = pci_get_bar64(dev.loc.bus, dev.loc.slot, dev.loc.func, 0);
        g_primary_gpu.vram_bar = pci_get_bar64(dev.loc.bus, dev.loc.slot, dev.loc.func, 2);
        kprintf("[GPU] PCI %04x:%04x arch=%d mmio=0x%llx\n",
                dev.vendor, dev.device, (int)g_primary_gpu.arch,
                (unsigned long long)g_primary_gpu.mmio_bar);
        driver_register("gpu_vendor", "graphics", "ready",
                        "Intel/AMD/NVIDIA/Bochs PCI Graphics Driver");
        return 0;
    }
    driver_register("gpu_vendor", "graphics", "standby",
                    "PCI Display Controller not found");
#endif
    return 0;
}

int gpu_vendor_page_flip(uint64_t fb_addr) {
    if (!g_primary_gpu.present || fb_addr == 0) return -1;
    g_primary_gpu.page_flip_count++;
    return 0;
}

void gpu_vendor_move_cursor(uint32_t x, uint32_t y) {
    g_primary_gpu.hw_cursor_x = x;
    g_primary_gpu.hw_cursor_y = y;
}

const gpu_device_t *gpu_vendor_get_primary(void) {
    return &g_primary_gpu;
}
