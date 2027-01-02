#include "framebuffer.h"
#include "../kernel/paging.h"
#include "../kernel/pmm.h"
#include "../include/system.h"
#include "../include/boot_info.h"
#include "../lib/printf.h"
#include "../lib/string.h"
#include "../kernel/timer.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

/* Optional VirtIO-GPU 2D acceleration hooks (implemented in drivers/virtio_gpu.c). */
extern bool virtio_gpu_is_active(void);
extern void virtio_gpu_flush(uint32_t x, uint32_t y, uint32_t w, uint32_t h);
extern void virtio_gpu_set_mode(uint32_t w, uint32_t h);

static fb_info_t fb = {0};

/* Fast 64-bit aligned row copy for 32-bit pixels (used for LFB flushes). */
static inline void fb_copy_row32(uint32_t *dst, const uint32_t *src, size_t count) {
    if (count == 0) return;
    if (((uintptr_t)dst & 7U) && count > 0) {
        *dst++ = *src++;
        count--;
    }
    size_t qwords = count >> 1;
    if (qwords) {
        uint64_t *d8 = (uint64_t *)dst;
        const uint64_t *s8 = (const uint64_t *)src;
        __asm__ volatile("rep movsq"
                         : "+D"(d8), "+S"(s8), "+c"(qwords)
                         :
                         : "memory");
        dst = (uint32_t *)d8;
        src = (const uint32_t *)s8;
    }
    if (count & 1U) {
        *dst = *src;
    }
}

/* Fast 64-bit aligned row fill for 32-bit pixels. */
static inline void fb_fill_row32(uint32_t *dst, uint32_t color, size_t count) {
    if (count == 0) return;
    if (((uintptr_t)dst & 7U) && count > 0) {
        *dst++ = color;
        count--;
    }
    size_t qwords = count >> 1;
    if (qwords) {
        uint64_t *d8 = (uint64_t *)dst;
        uint64_t color64 = ((uint64_t)color << 32) | (uint64_t)color;
        __asm__ volatile("rep stosq"
                         : "+D"(d8), "+c"(qwords)
                         : "a"(color64)
                         : "memory");
        dst = (uint32_t *)d8;
    }
    if (count & 1U) {
        *dst = color;
    }
}

/* Map the linear framebuffer write-combining, using 2 MiB leaves for the
 * aligned bulk (a 1600x900x32 LFB would otherwise cost ~1400 page-table
 * entries) and 4 KiB pages for the unaligned remainder. */
static void fb_map_lfb(uint64_t virt, uint64_t phys, uint32_t bytes) {
    uint32_t offset = 0;
    while (bytes - offset >= 2u * 1024u * 1024u &&
           ((phys + offset) & 0x1FFFFFUL) == 0 &&
           ((virt + offset) & 0x1FFFFFUL) == 0) {
        paging_map_large(virt + offset, phys + offset,
                         PAGE_PRESENT | PAGE_WRITE | PAGE_WC);
        offset += 2u * 1024u * 1024u;
    }
    for (; offset < bytes; offset += PAGE_SIZE) {
        paging_map(virt + offset, phys + offset, PAGE_PRESENT | PAGE_WRITE | PAGE_WC);
    }
}

/* ---- Back buffer + damage tracking -------------------------------------- */

static uint32_t *bb;                 /* cached software render target      */
static int bb_stride;                /* pixels per row (== fb.width)       */
static bool bb_ready;
static bool damage_suppress;         /* temporary guard for unchanged blit */

/* Damage is kept as a union of the requested rects. A GUI frame touches many
 * separate pieces (window, shadow, taskbar, cursor) but the LFB copy is much
 * cheaper as a handful of large spans than as dozens of small ones, so rects
 * are accumulated and flushed together rather than immediately. */
#define FB_DAMAGE_MAX 64
#define FB_MERGE_WASTE_LIMIT 4096    /* max extra pixels allowed on merge  */
typedef struct { int x, y, w, h; } fb_rect_t;
static fb_rect_t damage[FB_DAMAGE_MAX];
static int damage_count;

void fb_set_damage_suppress(bool suppress) { damage_suppress = suppress; }

/* Attach a contiguous PMM-allocated backing buffer provided by virtio-gpu-pci
 * when no Bochs BGA / GOP framebuffer was initialized at boot (-vga none). */
void fb_attach_virtio_backing(uint64_t phys, uint64_t virt, uint32_t width, uint32_t height) {
    uint32_t pages = (uint32_t)(((uint64_t)width * (uint64_t)height * 4ULL + PAGE_SIZE - 1) / PAGE_SIZE);
    for (uint32_t i = 0; i < pages; i++) {
        paging_map(virt + (uint64_t)i * PAGE_SIZE, phys + (uint64_t)i * PAGE_SIZE,
                   PAGE_PRESENT | PAGE_WRITE);
    }
    fb.width = width;
    fb.height = height;
    fb.pitch = width * 4;
    fb.bpp = 32;
    fb.depth = 32;
    fb.refresh_rate = 60;
    fb.vsync_enabled = false;
    bb = (uint32_t *)(uintptr_t)virt;
    bb_stride = (int)width;
    bb_ready = true;
    fb_clear_damage();
    kprintf("[FB] Attached VirtIO-GPU 2D backing %ux%u phys=0x%llx virt=0x%llx\n",
            width, height, (unsigned long long)phys, (unsigned long long)virt);
}

/* LFB accessors: the back buffer when present, the LFB directly otherwise. */
static inline uint32_t *fb_dst(void) { return bb ? bb : (uint32_t *)(uintptr_t)fb.virt_addr; }

#define VBE_DISPI_IOPORT_INDEX 0x01CE
#define VBE_DISPI_IOPORT_DATA  0x01CF

#define VBE_DISPI_INDEX_ID     0x0
#define VBE_DISPI_INDEX_XRES   0x1
#define VBE_DISPI_INDEX_YRES   0x2
#define VBE_DISPI_INDEX_BPP    0x3
#define VBE_DISPI_INDEX_ENABLE 0x4
#define VBE_DISPI_INDEX_BANK   0x5
#define VBE_DISPI_INDEX_VIRT_WIDTH 0x6
#define VBE_DISPI_INDEX_VIRT_HEIGHT 0x7
#define VBE_DISPI_INDEX_X_OFFSET 0x8
#define VBE_DISPI_INDEX_Y_OFFSET 0x9

#define VBE_DISPI_DISABLED     0x00
#define VBE_DISPI_ENABLED      0x01
#define VBE_DISPI_LFB_ENABLED  0x40

static void bga_write(uint16_t index, uint16_t data) {
    outw(VBE_DISPI_IOPORT_INDEX, index);
    outw(VBE_DISPI_IOPORT_DATA, data);
}

static uint16_t bga_read(uint16_t index) {
    outw(VBE_DISPI_IOPORT_INDEX, index);
    return inw(VBE_DISPI_IOPORT_DATA);
}

static uint32_t pci_read(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    uint32_t address = (uint32_t)((bus << 16) | (slot << 11) | (func << 8) | (offset & 0xFC) | 0x80000000);
    outl(0xCF8, address);
    return inl(0xCFC);
}

static uint32_t find_bga_pci_bar0(void) {
    for (int bus = 0; bus < 256; bus++) {
        for (int slot = 0; slot < 32; slot++) {
            uint32_t vendor_device = pci_read(bus, slot, 0, 0);
            if (vendor_device == 0xFFFFFFFF) continue;
            uint16_t vendor = vendor_device & 0xFFFF;
            uint16_t device = vendor_device >> 16;
            if (vendor == 0x1234 && device == 0x1111) {
                uint32_t bar0 = pci_read(bus, slot, 0, 0x10);
                return bar0 & 0xFFFFFFF0;
            }
        }
    }
    return 0;
}

#ifndef MYOS_FB_WIDTH
#define MYOS_FB_WIDTH  1280
#endif
#ifndef MYOS_FB_HEIGHT
#define MYOS_FB_HEIGHT 720
#endif
#define FB_MAX_W 1920
#define FB_MAX_H 1080

/* Switch the display mode at runtime (BGA VBE). The LFB mapping and back
 * buffer are sized for FB_MAX_W/H at boot, so only the BGA mode registers,
 * fb metadata and back-buffer stride change here. Returns false if the mode
 * is unsupported or too large. */
bool fb_set_mode(uint16_t w, uint16_t h) {
    bool has_bga = fb_detect();
    bool has_vgpu = virtio_gpu_is_active();
    if (!has_bga && !has_vgpu) return false;
    if (w < 640 || h < 480 || w > FB_MAX_W || h > FB_MAX_H) return false;

    if (has_bga) {
        bga_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
        bga_write(VBE_DISPI_INDEX_XRES, w);
        bga_write(VBE_DISPI_INDEX_YRES, h);
        bga_write(VBE_DISPI_INDEX_VIRT_WIDTH, w);
        bga_write(VBE_DISPI_INDEX_VIRT_HEIGHT, h);
        bga_write(VBE_DISPI_INDEX_BPP, 32);
        bga_write(VBE_DISPI_INDEX_X_OFFSET, 0);
        bga_write(VBE_DISPI_INDEX_Y_OFFSET, 0);
        bga_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_ENABLED | VBE_DISPI_LFB_ENABLED);
    }

    fb.width = w; fb.height = h;
    fb.pitch = (uint32_t)w * 4;
    bb_stride = (int)w;
    if (has_vgpu) virtio_gpu_set_mode((uint32_t)w, (uint32_t)h);
    fb_clear_damage();
    fb_flush_all();
    return true;
}

bool fb_detect(void) {
    uint16_t id = bga_read(VBE_DISPI_INDEX_ID);
    return (id >= 0xB0C0 && id <= 0xB0CF);
}

void fb_init(void) {
    if (!fb_detect()) {
        if (fb.phys_addr && fb.width && fb.height) {
            uint64_t cr0 = read_cr0();
            if (cr0 & 0x80000000ULL) {
                fb.virt_addr = 0xE0000000;
                uint32_t row_bytes = fb.pitch ? fb.pitch : (fb.width * (fb.bpp / 8));
                uint32_t fb_size = row_bytes * fb.height;
                uint32_t fb_size_pages = (fb_size + PAGE_SIZE - 1) / PAGE_SIZE;
                fb_map_lfb(fb.virt_addr, fb.phys_addr, fb_size_pages * PAGE_SIZE);
                kprintf("[FB] GOP LFB re-mapped at virt=0x%X (%u bytes)\n",
                        fb.virt_addr, fb_size_pages * PAGE_SIZE);
            }
            if (!bb_ready) {
                uint32_t pages = (uint32_t)(((uint64_t)FB_MAX_W * FB_MAX_H * 4 + PAGE_SIZE - 1) / PAGE_SIZE);
                uint64_t p = pmm_alloc_contiguous(pages);
                if (p) {
                    uint64_t base = 0xE4000000ULL;
                    for (uint32_t i = 0; i < pages; i++) {
                        paging_map(base + (uint64_t)i * PAGE_SIZE, p + (uint64_t)i * PAGE_SIZE,
                                   PAGE_PRESENT | PAGE_WRITE);
                    }
                    bb = (uint32_t *)(uintptr_t)base;
                    bb_stride = (int)fb.width;
                    bb_ready = true;
                    kprintf("[FB] GOP back buffer allocated at 0x%lx (%u pages, %ux%u)\n",
                            base, pages, fb.width, fb.height);
                }
            }
            return;
        }
        kprintf("[FB] BGA not found.\n");
        return;
    }
    uint32_t fb_phys = find_bga_pci_bar0();
    if (!fb_phys) fb_phys = 0xFD000000;

    /* Boot mode: overridable at build time (-DMYOS_FB_WIDTH=... / ...HEIGHT=...).
     * Default 1280x720; any mode above FB_MAX_W/H is clamped. */
    uint16_t w = MYOS_FB_WIDTH, h = MYOS_FB_HEIGHT, bpp = 32;
    if (w > FB_MAX_W) w = FB_MAX_W;
    if (h > FB_MAX_H) h = FB_MAX_H;

    bga_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
    bga_write(VBE_DISPI_INDEX_XRES, w);
    bga_write(VBE_DISPI_INDEX_YRES, h);
    bga_write(VBE_DISPI_INDEX_VIRT_WIDTH, w);
    bga_write(VBE_DISPI_INDEX_VIRT_HEIGHT, h);
    bga_write(VBE_DISPI_INDEX_BPP, bpp);
    bga_write(VBE_DISPI_INDEX_X_OFFSET, 0);
    bga_write(VBE_DISPI_INDEX_Y_OFFSET, 0);
    bga_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_ENABLED | VBE_DISPI_LFB_ENABLED);

    fb.phys_addr = fb_phys;

    uint64_t cr0 = read_cr0();
    if (cr0 & 0x80000000ULL) {
        fb.virt_addr = 0xE0000000;
        uint32_t fb_size = (uint32_t)w * (uint32_t)h * (bpp / 8);
        uint32_t fb_size_pages = (fb_size + PAGE_SIZE - 1) / PAGE_SIZE;
        fb_map_lfb(fb.virt_addr, fb.phys_addr, fb_size_pages * PAGE_SIZE);
    } else {
        fb.virt_addr = fb_phys;
    }

    fb.width = w; fb.height = h; fb.pitch = w * (bpp / 8); fb.bpp = bpp; fb.depth = bpp;
    fb.refresh_rate = 60;
    fb.vsync_enabled = false;

    /* Back buffer: one 32-bit pixel per LFB pixel, sized for the largest
     * supported mode so a runtime mode switch keeps the same allocation.
     * Allocated through the PMM (not the heap). */
    uint32_t pages = (uint32_t)(((uint64_t)FB_MAX_W * FB_MAX_H * 4 + PAGE_SIZE - 1) / PAGE_SIZE);
    uint64_t p = pmm_alloc_contiguous(pages);
    if (p) {
        /* Map the physical run into a fixed high kernel virtual slot. A second
         * mapping is harmless: the LFB mapping above uses 0xE0000000, so the
         * back buffer takes 0xE4000000. */
        uint64_t base = 0xE4000000ULL;
        for (uint32_t i = 0; i < pages; i++) {
            paging_map(base + (uint64_t)i * PAGE_SIZE, p + (uint64_t)i * PAGE_SIZE,
                       PAGE_PRESENT | PAGE_WRITE);
        }
        bb = (uint32_t *)(uintptr_t)base;
        bb_stride = (int)w;
        bb_ready = true;
    } else {
        bb = NULL;
        bb_stride = (int)w;
    }

    kprintf("[FB] Initialized BGA %ux%u pitch=%u phys=0x%X%s\n",
            fb.width, fb.height, fb.pitch, fb.phys_addr,
            bb_ready ? " (double-buffered)" : " (direct)");

    if (bb) {
        fb_fill(0x000000);
        fb_flush_all();
    }
}

/* Initialize framebuffer from UEFI GOP boot info */
void fb_init_from_bootinfo(void *fb_info) {
    boot_fb_info_t *info = (boot_fb_info_t *)fb_info;

    if (!info->phys_addr || !info->width || !info->height) {
        kprintf("[FB] Invalid boot info framebuffer\n");
        return;
    }

    kprintf("[FB] Using UEFI GOP framebuffer: %ux%u phys=0x%lx pitch=%u bpp=%u\n",
            info->width, info->height, info->phys_addr, info->pitch, info->bpp);

    fb.phys_addr = (uint32_t)info->phys_addr;
    fb.width = info->width;
    fb.height = info->height;
    fb.pitch = info->pitch;
    fb.bpp = info->bpp;
    fb.depth = info->bpp;
    fb.refresh_rate = 60;
    fb.vsync_enabled = false;

    /* Map framebuffer into kernel virtual address space */
    uint64_t cr0 = read_cr0();
    if (cr0 & 0x80000000ULL) {
        fb.virt_addr = 0xE0000000;
        uint32_t row_bytes = fb.pitch ? fb.pitch : (fb.width * (fb.bpp / 8));
        uint32_t fb_size = row_bytes * fb.height;
        uint32_t fb_size_pages = (fb_size + PAGE_SIZE - 1) / PAGE_SIZE;
        fb_map_lfb(fb.virt_addr, fb.phys_addr, fb_size_pages * PAGE_SIZE);
        kprintf("[FB] Mapped LFB at virt=0x%X (%u bytes, 2 MiB leaves where aligned)\n",
                fb.virt_addr, fb_size_pages * PAGE_SIZE);
    } else {
        fb.virt_addr = fb.phys_addr;
    }

    /* Allocate back buffer */
    uint32_t pages = (uint32_t)(((uint64_t)FB_MAX_W * FB_MAX_H * 4 + PAGE_SIZE - 1) / PAGE_SIZE);
    uint64_t p = pmm_alloc_contiguous(pages);
    if (p) {
        uint64_t base = 0xE4000000ULL;
        for (uint32_t i = 0; i < pages; i++) {
            paging_map(base + (uint64_t)i * PAGE_SIZE, p + (uint64_t)i * PAGE_SIZE,
                       PAGE_PRESENT | PAGE_WRITE);
        }
        bb = (uint32_t *)(uintptr_t)base;
        bb_stride = (int)fb.width;
        bb_ready = true;
        kprintf("[FB] Back buffer allocated at 0x%lx (%u pages)\n", base, pages);
    } else {
        bb = NULL;
        bb_stride = (int)fb.width;
        kprintf("[FB] Failed to allocate back buffer\n");
    }

    kprintf("[FB] Initialized UEFI GOP %ux%u pitch=%u phys=0x%X%s\n",
            fb.width, fb.height, fb.pitch, fb.phys_addr,
            bb_ready ? " (double-buffered)" : " (direct)");

    if (bb) {
        fb_fill(0x000000);
        fb_flush_all();
    }
}

uint32_t *fb_get_backbuffer(void) { return bb_ready ? bb : NULL; }
int fb_get_stride(void) { return bb_stride; }
uint32_t fb_damage_count(void) { return (uint32_t)damage_count; }

void fb_clear_damage(void) { damage_count = 0; }
bool fb_has_damage(void) { return damage_count > 0; }

static bool fb_rect_can_merge(const fb_rect_t *a, const fb_rect_t *b,
                              fb_rect_t *out) {
    /* Only consider overlapping or directly touching rects. */
    if (a->x > b->x + b->w || b->x > a->x + a->w ||
        a->y > b->y + b->h || b->y > a->y + a->h)
        return false;
    int nx = a->x < b->x ? a->x : b->x;
    int ny = a->y < b->y ? a->y : b->y;
    int ex = (a->x + a->w) > (b->x + b->w) ? (a->x + a->w) : (b->x + b->w);
    int ey = (a->y + a->h) > (b->y + b->h) ? (a->y + a->h) : (b->y + b->h);
    int nw = ex - nx;
    int nh = ey - ny;
    uint64_t area_u = (uint64_t)nw * (uint64_t)nh;
    uint64_t area_sum = (uint64_t)a->w * (uint64_t)a->h +
                        (uint64_t)b->w * (uint64_t)b->h;
    if (area_u > area_sum + FB_MERGE_WASTE_LIMIT) return false;
    out->x = nx; out->y = ny; out->w = nw; out->h = nh;
    return true;
}

void fb_add_damage(int x, int y, int w, int h) {
    if (damage_suppress) return;
    if (w <= 0 || h <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)fb.width)  w = (int)fb.width - x;
    if (y + h > (int)fb.height) h = (int)fb.height - y;
    if (w <= 0 || h <= 0) return;

    /* Fast path: already contained by an existing rect. */
    for (int i = 0; i < damage_count; i++) {
        fb_rect_t *r = &damage[i];
        if (x >= r->x && y >= r->y && x + w <= r->x + r->w && y + h <= r->y + r->h)
            return;
    }

    fb_rect_t cur = { x, y, w, h };
    bool merged = true;
    while (merged) {
        merged = false;
        for (int i = 0; i < damage_count; i++) {
            fb_rect_t u;
            if (cur.x >= damage[i].x && cur.y >= damage[i].y &&
                cur.x + cur.w <= damage[i].x + damage[i].w &&
                cur.y + cur.h <= damage[i].y + damage[i].h)
                return;
            if (damage[i].x >= cur.x && damage[i].y >= cur.y &&
                damage[i].x + damage[i].w <= cur.x + cur.w &&
                damage[i].y + damage[i].h <= cur.y + cur.h) {
                damage[i] = damage[--damage_count];
                merged = true;
                break;
            }
            if (fb_rect_can_merge(&damage[i], &cur, &u)) {
                cur = u;
                damage[i] = damage[--damage_count];
                merged = true;
                break;
            }
        }
    }

    if (damage_count < FB_DAMAGE_MAX) {
        damage[damage_count++] = cur;
    } else {
        /* Fall back to repainting everything rather than dropping damage. */
        damage[0].x = 0; damage[0].y = 0;
        damage[0].w = (int)fb.width; damage[0].h = (int)fb.height;
        damage_count = 1;
    }
}

static void fb_copy_to_lfb(int x, int y, int w, int h) {
    if (!bb || fb.virt_addr == 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)fb.width)  w = (int)fb.width - x;
    if (y + h > (int)fb.height) h = (int)fb.height - y;
    if (w <= 0 || h <= 0) return;

    uint32_t *dst = (uint32_t *)(uintptr_t)fb.virt_addr;
    uint32_t lfb_stride = fb.pitch / 4;
    for (int row = 0; row < h; row++) {
        const uint32_t *s = bb + (size_t)(y + row) * (size_t)bb_stride + (size_t)x;
        uint32_t *d = dst + (size_t)(y + row) * (size_t)lfb_stride + (size_t)x;
        fb_copy_row32(d, s, (size_t)w);
    }
}

void fb_flush(void) {
    bool use_vgpu = virtio_gpu_is_active();
    if (!bb || (fb.virt_addr == 0 && !use_vgpu)) { fb_clear_damage(); return; }
    if (damage_count == 0) return;
    for (int i = 0; i < damage_count; i++) {
        int rx = damage[i].x, ry = damage[i].y;
        int rw = damage[i].w, rh = damage[i].h;
        if (fb.virt_addr != 0)
            fb_copy_to_lfb(rx, ry, rw, rh);
        if (use_vgpu)
            virtio_gpu_flush((uint32_t)rx, (uint32_t)ry, (uint32_t)rw, (uint32_t)rh);
    }
    fb_clear_damage();
    fb.frame_count++;
}

void fb_flush_all(void) {
    bool use_vgpu = virtio_gpu_is_active();
    if (!bb || (fb.virt_addr == 0 && !use_vgpu)) return;
    if (fb.virt_addr != 0)
        fb_copy_to_lfb(0, 0, (int)fb.width, (int)fb.height);
    if (use_vgpu)
        virtio_gpu_flush(0, 0, fb.width, fb.height);
    fb_clear_damage();
    fb.frame_count++;
}

void fb_fill(uint32_t color) {
    if (fb.virt_addr == 0 && !bb) return;
    uint32_t *dst = fb_dst();
    int stride = bb ? bb_stride : (int)(fb.pitch / 4);
    for (uint32_t y = 0; y < fb.height; y++) {
        uint32_t *row = dst + y * (uint32_t)stride;
        fb_fill_row32(row, color, (size_t)fb.width);
    }
    fb_add_damage(0, 0, (int)fb.width, (int)fb.height);
}

void fb_draw_pixel(uint32_t x, uint32_t y, uint32_t color) {
    if (fb.virt_addr == 0 && !bb) return;
    if (x >= fb.width || y >= fb.height) return;
    uint32_t *dst = fb_dst();
    int stride = bb ? bb_stride : (int)(fb.pitch / 4);
    dst[y * (uint32_t)stride + x] = color;
}

uint32_t fb_get_pixel(uint32_t x, uint32_t y) {
    if (fb.virt_addr == 0 && !bb) return 0;
    if (x >= fb.width || y >= fb.height) return 0;
    uint32_t *dst = fb_dst();
    int stride = bb ? bb_stride : (int)(fb.pitch / 4);
    return dst[y * (uint32_t)stride + x];
}

void fb_wait_vsync(void) {
    uint32_t guard = 2000000;   /* ~0.5s worth at worst; never hang the boot */
    while (inb(0x3DA) & 0x08 && --guard);
    guard = 2000000;
    while (!(inb(0x3DA) & 0x08) && --guard);
}

fb_info_t *fb_get_info(void) { return &fb; }
