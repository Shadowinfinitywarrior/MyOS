#ifndef GPU_VENDOR_H
#define GPU_VENDOR_H

#include "../include/types.h"

#define GPU_VENDOR_NONE   0x0000U
#define GPU_VENDOR_INTEL  0x8086U
#define GPU_VENDOR_AMD    0x1002U
#define GPU_VENDOR_NVIDIA 0x10DEU
#define GPU_VENDOR_QEMU   0x1234U
#define GPU_VENDOR_VIRTIO 0x1AF4U

typedef enum {
    GPU_ARCH_UNKNOWN = 0,
    GPU_ARCH_INTEL_GEN,
    GPU_ARCH_AMD_RDNA,
    GPU_ARCH_NVIDIA_NV,
    GPU_ARCH_BGA_VIRTIO
} gpu_arch_t;

typedef struct gpu_device {
    uint8_t    present;
    uint16_t   vendor_id;
    uint16_t   device_id;
    gpu_arch_t arch;
    uint64_t   mmio_bar;
    uint64_t   vram_bar;
    uint64_t   vram_size;
    uint32_t   crtc_width;
    uint32_t   crtc_height;
    uint32_t   hw_cursor_x;
    uint32_t   hw_cursor_y;
    uint64_t   page_flip_count;
} gpu_device_t;

int  gpu_vendor_probe(void);
int  gpu_vendor_identify(uint16_t vendor_id, uint16_t device_id, gpu_device_t *out);
int  gpu_vendor_page_flip(uint64_t fb_addr);
void gpu_vendor_move_cursor(uint32_t x, uint32_t y);
const gpu_device_t *gpu_vendor_get_primary(void);

#endif
