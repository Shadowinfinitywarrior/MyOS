#ifndef VIRTIO_GPU_H
#define VIRTIO_GPU_H
#include "../include/types.h"

typedef struct {
    const char *backend;      /* "BGA", "virtio-gpu 2D", or "virtio-gpu VirGL 3D" */
    uint16_t    pci_vendor;   /* 0x1AF4 when virtio-gpu present, 0 otherwise */
    uint16_t    pci_device;   /* 0x1050 when virtio-gpu present, 0 otherwise */
    uint32_t    width;
    uint32_t    height;
    uint32_t    num_capsets;
    bool        virgl_enabled;
    bool        edid_enabled;
    bool        ctx_active;
} gpu_info_t;

void virtio_gpu_init(void);
void virtio_gpu_set_mode(uint32_t w, uint32_t h);
void virtio_gpu_flush(uint32_t x, uint32_t y, uint32_t w, uint32_t h);
uint32_t *virtio_gpu_get_framebuffer(void);
uint32_t virtio_gpu_get_width(void);
uint32_t virtio_gpu_get_height(void);
bool virtio_gpu_is_active(void);
void gpu_get_info(gpu_info_t *out);
#endif
