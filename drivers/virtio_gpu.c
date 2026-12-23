#include "virtio_gpu.h"
#include "framebuffer.h"
#include "pci.h"
#include "driver.h"
#include "../kernel/paging.h"
#include "../lib/printf.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

static uint32_t width=1024,height=768;
static uint32_t* fb=NULL;
static bool virtio_gpu_pci_found = false;

void virtio_gpu_init(void){
    pci_dev_info_t info;
    if (pci_find_device(0x1AF4, 0x1050, &info)) {
        virtio_gpu_pci_found = true;
        pci_enable_bus_master(info.loc.bus, info.loc.slot, info.loc.func);
        uint64_t bar = pci_get_bar64(info.loc.bus, info.loc.slot, info.loc.func, 0);
        if (bar) paging_map_mmio(bar, 65536);
        kprintf("[VIRTIO_GPU] PCI device 1AF4:1050 detected (BAR0=0x%llx)\n", (unsigned long long)bar);
    }
    fb_info_t *info_fb = fb_get_info();
    if (info_fb) {
        width = info_fb->width; height = info_fb->height;
        fb = fb_get_backbuffer();
    }
    driver_register("virtio-gpu", "display", fb ? "ready" : "none",
                    virtio_gpu_pci_found ? "VirtIO-GPU PCI Display Adapter"
                                         : "BGA/VBE Virtual Framebuffer Display Adapter");
    kprintf("[VIRTIO_GPU] framebuffer %ux%u %s\n", width, height,
            fb ? "ready" : "unavailable (text mode)");
}
void virtio_gpu_set_mode(uint32_t w,uint32_t h){ width=w; height=h; }
void virtio_gpu_flush(uint32_t x,uint32_t y,uint32_t w,uint32_t h){
    (void)x;(void)y;(void)w;(void)h;
    fb_flush();
}
uint32_t* virtio_gpu_get_framebuffer(void){ return fb ? fb : fb_get_backbuffer(); }
uint32_t virtio_gpu_get_width(void){ return width; }
uint32_t virtio_gpu_get_height(void){ return height; }
