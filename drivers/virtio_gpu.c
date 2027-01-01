#include "virtio_gpu.h"
#include "virtio.h"
#include "framebuffer.h"
#include "pci.h"
#include "driver.h"
#include "../include/spinlock.h"
#include "../kernel/paging.h"
#include "../kernel/pmm.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

/* Optional framebuffer helper for pure virtio-gpu boot (-vga none). */
extern void fb_attach_virtio_backing(uint64_t phys, uint64_t virt,
                                     uint32_t width, uint32_t height);

/* ---- VirtIO PCI capability constants ------------------------------------ */
#define PCI_CAP_ID_VNDR             0x09
#define VIRTIO_PCI_CAP_COMMON_CFG   1
#define VIRTIO_PCI_CAP_NOTIFY_CFG   2
#define VIRTIO_PCI_CAP_ISR_CFG      3
#define VIRTIO_PCI_CAP_DEVICE_CFG   4

#define VIRTIO_STATUS_FEATURES_OK   8
#define VIRTIO_DEV_GPU              16

/* ---- VirtIO-GPU feature bits -------------------------------------------- */
#define VIRTIO_GPU_F_EDID                       1

/* ---- VirtIO-GPU 2D command / response IDs ------------------------------- */
#define VIRTIO_GPU_CMD_GET_DISPLAY_INFO         0x0100
#define VIRTIO_GPU_CMD_RESOURCE_CREATE_2D       0x0101
#define VIRTIO_GPU_CMD_RESOURCE_UNREF           0x0102
#define VIRTIO_GPU_CMD_SET_SCANOUT              0x0103
#define VIRTIO_GPU_CMD_RESOURCE_FLUSH           0x0104
#define VIRTIO_GPU_CMD_TRANSFER_TO_HOST_2D      0x0105
#define VIRTIO_GPU_CMD_RESOURCE_ATTACH_BACKING  0x0106
#define VIRTIO_GPU_CMD_RESOURCE_DETACH_BACKING  0x0107

#define VIRTIO_GPU_RESP_OK_NODATA               0x1100
#define VIRTIO_GPU_RESP_OK_DISPLAY_INFO         0x1101

/* Little-endian memory layout [B, G, R, X] matches MyOS 0x00RRGGBB pixels. */
#define VIRTIO_GPU_FORMAT_B8G8R8X8_UNORM        2
#define VIRTIO_GPU_MAX_SCANOUTS                 16

#define GPU_RESOURCE_ID                         1
#define GPU_SCANOUT_ID                          0
#define GPU_MAX_W                               1920
#define GPU_MAX_H                               1080
#define GPU_DEFAULT_W                           1280
#define GPU_DEFAULT_H                           720
#define GPU_BACKING_VIRT_BASE                   0xE4000000ULL
#define GPU_CMD_SPIN_TIMEOUT                    5000000U

/* ---- VirtIO-GPU wire structures (packed, integer-only) ------------------ */
typedef struct {
    uint32_t type;
    uint32_t flags;
    uint64_t fence_id;
    uint32_t ctx_id;
    uint32_t padding;
} __attribute__((packed)) vgpu_ctrl_hdr_t;

typedef struct {
    uint32_t x;
    uint32_t y;
    uint32_t width;
    uint32_t height;
} __attribute__((packed)) vgpu_rect_t;

typedef struct {
    vgpu_rect_t r;
    uint32_t enabled;
    uint32_t flags;
} __attribute__((packed)) vgpu_display_one_t;

typedef struct {
    vgpu_ctrl_hdr_t hdr;
    vgpu_display_one_t pmodes[VIRTIO_GPU_MAX_SCANOUTS];
} __attribute__((packed)) vgpu_resp_display_info_t;

typedef struct {
    vgpu_ctrl_hdr_t hdr;
    uint32_t resource_id;
    uint32_t format;
    uint32_t width;
    uint32_t height;
} __attribute__((packed)) vgpu_resource_create_2d_t;

typedef struct {
    vgpu_ctrl_hdr_t hdr;
    uint32_t resource_id;
    uint32_t padding;
} __attribute__((packed)) vgpu_resource_unref_t;

typedef struct {
    uint64_t addr;
    uint32_t length;
    uint32_t padding;
} __attribute__((packed)) vgpu_mem_entry_t;

typedef struct {
    vgpu_ctrl_hdr_t hdr;
    uint32_t resource_id;
    uint32_t nr_entries;
    vgpu_mem_entry_t entry;
} __attribute__((packed)) vgpu_attach_backing_one_t;

typedef struct {
    vgpu_ctrl_hdr_t hdr;
    uint32_t resource_id;
    uint32_t padding;
} __attribute__((packed)) vgpu_detach_backing_t;

typedef struct {
    vgpu_ctrl_hdr_t hdr;
    vgpu_rect_t r;
    uint32_t scanout_id;
    uint32_t resource_id;
} __attribute__((packed)) vgpu_set_scanout_t;

typedef struct {
    vgpu_ctrl_hdr_t hdr;
    vgpu_rect_t r;
    uint64_t offset;
    uint32_t resource_id;
    uint32_t padding;
} __attribute__((packed)) vgpu_transfer_to_host_2d_t;

typedef struct {
    vgpu_ctrl_hdr_t hdr;
    vgpu_rect_t r;
    uint32_t resource_id;
    uint32_t padding;
} __attribute__((packed)) vgpu_resource_flush_t;

/* ---- Driver state ------------------------------------------------------- */
static uint32_t width = 1024, height = 768;
static uint32_t *fb = NULL;
static bool virtio_gpu_pci_found = false;
static bool g_gpu_active = false;
static bool g_res_live = false;
static bool g_edid_enabled = false;
static uint32_t g_res_w = 0, g_res_h = 0;

static virtio_device_t g_gpu_dev;
static virtqueue_t *g_ctrl_vq = NULL;
static uint64_t g_cmd_phys = 0;
static uint8_t *g_cmd_virt = NULL;
static uint64_t g_backing_phys = 0;
static uint32_t g_backing_bytes = 0;
static spinlock_t g_gpu_lock = SPINLOCK_INIT;

bool virtio_gpu_is_active(void) { return g_gpu_active; }

/* ---- PCI capability lookup (non-destructive BAR sizing) ----------------- */
static int gpu_find_cap(uint8_t bus, uint8_t slot, uint8_t func, uint8_t want,
                        virtio_pci_cap_t *out) {
    uint8_t status = pci_read_cfg8(bus, slot, func, 0x06);
    if (!(status & 0x10)) return -1;
    uint8_t off = (uint8_t)(pci_read_cfg8(bus, slot, func, 0x34) & 0xFC);
    for (int guard = 0; guard < 48 && off >= 0x40 && off < 0xFC; guard++) {
        uint8_t id = pci_read_cfg8(bus, slot, func, off);
        uint8_t next = pci_read_cfg8(bus, slot, func, (uint8_t)(off + 1));
        if (id == PCI_CAP_ID_VNDR) {
            virtio_pci_cap_t c;
            c.cap_vndr = id;
            c.cap_next = next;
            c.cap_len = pci_read_cfg8(bus, slot, func, (uint8_t)(off + 2));
            c.cfg_type = pci_read_cfg8(bus, slot, func, (uint8_t)(off + 3));
            c.bar = pci_read_cfg8(bus, slot, func, (uint8_t)(off + 4));
            c.offset = pci_read_cfg(bus, slot, func, (uint8_t)(off + 8));
            c.length = pci_read_cfg(bus, slot, func, (uint8_t)(off + 12));
            if (c.cfg_type == want) {
                *out = c;
                return (int)off;
            }
        }
        if (!next || next == off) break;
        off = (uint8_t)(next & 0xFC);
    }
    return -1;
}

static bool gpu_probe_modern_pci(const pci_dev_info_t *info) {
    virtio_pci_cap_t common, notify, devcfg, isr;
    int co = gpu_find_cap(info->loc.bus, info->loc.slot, info->loc.func,
                          VIRTIO_PCI_CAP_COMMON_CFG, &common);
    int no = gpu_find_cap(info->loc.bus, info->loc.slot, info->loc.func,
                          VIRTIO_PCI_CAP_NOTIFY_CFG, &notify);
    int dco = gpu_find_cap(info->loc.bus, info->loc.slot, info->loc.func,
                           VIRTIO_PCI_CAP_DEVICE_CFG, &devcfg);
    int iso = gpu_find_cap(info->loc.bus, info->loc.slot, info->loc.func,
                           VIRTIO_PCI_CAP_ISR_CFG, &isr);
    if (co < 0 || no < 0 || dco < 0) {
        kprintf("[VIRTIO_GPU] missing modern PCI caps (c=%d n=%d d=%d)\n", co, no, dco);
        return false;
    }
    if (common.bar > 5 || notify.bar > 5 || devcfg.bar > 5 || (iso >= 0 && isr.bar > 5)) {
        kprintf("[VIRTIO_GPU] invalid capability BAR index\n");
        return false;
    }

    pci_enable_bus_master(info->loc.bus, info->loc.slot, info->loc.func);

    /* Compute required map span per BAR without writing 0xFFFFFFFF to BARs. */
    uint32_t bar_need[6] = {0};
    uint32_t end;
    end = common.offset + (common.length ? common.length : sizeof(virtio_pci_common_cfg_t));
    if (end > bar_need[common.bar]) bar_need[common.bar] = end;
    end = notify.offset + (notify.length ? notify.length : 4096U);
    if (end > bar_need[notify.bar]) bar_need[notify.bar] = end;
    end = devcfg.offset + (devcfg.length ? devcfg.length : 64U);
    if (end > bar_need[devcfg.bar]) bar_need[devcfg.bar] = end;
    if (iso >= 0) {
        end = isr.offset + (isr.length ? isr.length : 4U);
        if (end > bar_need[isr.bar]) bar_need[isr.bar] = end;
    }

    uint64_t bar_virt[6] = {0};
    for (uint8_t b = 0; b < 6; b++) {
        if (!bar_need[b]) continue;
        uint64_t phys = pci_get_bar64(info->loc.bus, info->loc.slot, info->loc.func, b);
        if (!phys) {
            kprintf("[VIRTIO_GPU] BAR%u unassigned\n", (unsigned)b);
            return false;
        }
        uint32_t span = (bar_need[b] + PAGE_SIZE - 1U) & ~(uint32_t)(PAGE_SIZE - 1U);
        if (span < PAGE_SIZE) span = PAGE_SIZE;
        void *va = paging_map_mmio(phys, span);
        if (!va) {
            kprintf("[VIRTIO_GPU] failed to map BAR%u phys=0x%llx\n",
                    (unsigned)b, (unsigned long long)phys);
            return false;
        }
        bar_virt[b] = (uint64_t)(uintptr_t)va;
    }

    memset(&g_gpu_dev, 0, sizeof(g_gpu_dev));
    g_gpu_dev.transport = VIRTIO_TRANSPORT_PCI;
    g_gpu_dev.device_id = VIRTIO_DEV_GPU;
    g_gpu_dev.irq = info->irq_line;
    g_gpu_dev.common = (volatile virtio_pci_common_cfg_t *)(uintptr_t)(bar_virt[common.bar] + common.offset);
    g_gpu_dev.notify = (volatile uint8_t *)(uintptr_t)(bar_virt[notify.bar] + notify.offset);
    g_gpu_dev.devcfg = (volatile uint8_t *)(uintptr_t)(bar_virt[devcfg.bar] + devcfg.offset);
    g_gpu_dev.isr = (iso >= 0) ? (volatile uint8_t *)(uintptr_t)(bar_virt[isr.bar] + isr.offset) : NULL;
    uint32_t mult = pci_read_cfg(info->loc.bus, info->loc.slot, info->loc.func, (uint8_t)(no + 16));
    g_gpu_dev.notify_mult = mult ? mult : 4;
    g_gpu_dev.devcfg_len = devcfg.length;
    g_gpu_dev.transitional = 0;
    return true;
}

/* ---- Control virtqueue command execution (bounded polling) -------------- */
static int gpu_send_cmd_locked(const void *req, uint32_t req_len,
                               void *resp, uint32_t resp_len,
                               uint32_t expect_resp) {
    if (!g_ctrl_vq || !g_cmd_virt || req_len > 2048 || resp_len > 2048) return -1;

    uint8_t *req_buf = g_cmd_virt;
    uint8_t *resp_buf = g_cmd_virt + 2048;
    memcpy(req_buf, req, req_len);
    memset(resp_buf, 0, resp_len);

    vring_desc_t sg[2];
    sg[0].addr = g_cmd_phys;
    sg[0].len = req_len;
    sg[0].flags = 0;
    sg[1].addr = g_cmd_phys + 2048ULL;
    sg[1].len = resp_len;
    sg[1].flags = VRING_DESC_F_WRITE;

    int head = virtqueue_add_buf(g_ctrl_vq, sg, 1, 1);
    if (head < 0) return -1;

    __asm__ volatile("mfence" ::: "memory");
    virtqueue_kick(&g_gpu_dev, 0);

    uint32_t used_len = 0;
    int done = -1;
    for (uint32_t spin = 0; spin < GPU_CMD_SPIN_TIMEOUT; spin++) {
        done = virtqueue_get_buf(g_ctrl_vq, &used_len);
        if (done >= 0) break;
        __asm__ volatile("pause");
    }
    if (done < 0) {
        while ((done = virtqueue_get_buf(g_ctrl_vq, &used_len)) >= 0)
            virtqueue_release_buf(g_ctrl_vq, (uint16_t)done);
        virtqueue_reset(g_ctrl_vq);
        kprintf("[VIRTIO_GPU] controlq command timeout; queue reset\n");
        return -1;
    }

    __asm__ volatile("mfence" ::: "memory");
    virtqueue_release_buf(g_ctrl_vq, (uint16_t)done);

    if (resp && resp_len > 0) memcpy(resp, resp_buf, resp_len);
    const vgpu_ctrl_hdr_t *rh = (const vgpu_ctrl_hdr_t *)resp_buf;
    if (expect_resp && rh->type != expect_resp) {
        return -1;
    }
    return 0;
}

static int gpu_cmd_get_display_info(vgpu_resp_display_info_t *out) {
    vgpu_ctrl_hdr_t req;
    memset(&req, 0, sizeof(req));
    req.type = VIRTIO_GPU_CMD_GET_DISPLAY_INFO;
    uint64_t flags = spin_lock_irqsave(&g_gpu_lock);
    int rc = gpu_send_cmd_locked(&req, sizeof(req), out, sizeof(*out),
                                 VIRTIO_GPU_RESP_OK_DISPLAY_INFO);
    spin_unlock_irqrestore(&g_gpu_lock, flags);
    return rc;
}

static int gpu_cmd_resource_create_2d(uint32_t res_id, uint32_t w, uint32_t h) {
    vgpu_resource_create_2d_t req;
    vgpu_ctrl_hdr_t resp;
    memset(&req, 0, sizeof(req));
    req.hdr.type = VIRTIO_GPU_CMD_RESOURCE_CREATE_2D;
    req.resource_id = res_id;
    req.format = VIRTIO_GPU_FORMAT_B8G8R8X8_UNORM;
    req.width = w;
    req.height = h;
    uint64_t flags = spin_lock_irqsave(&g_gpu_lock);
    int rc = gpu_send_cmd_locked(&req, sizeof(req), &resp, sizeof(resp),
                                 VIRTIO_GPU_RESP_OK_NODATA);
    spin_unlock_irqrestore(&g_gpu_lock, flags);
    return rc;
}

static int gpu_cmd_attach_backing(uint32_t res_id, uint64_t phys, uint32_t len) {
    vgpu_attach_backing_one_t req;
    vgpu_ctrl_hdr_t resp;
    memset(&req, 0, sizeof(req));
    req.hdr.type = VIRTIO_GPU_CMD_RESOURCE_ATTACH_BACKING;
    req.resource_id = res_id;
    req.nr_entries = 1;
    req.entry.addr = phys;
    req.entry.length = len;
    req.entry.padding = 0;
    uint64_t flags = spin_lock_irqsave(&g_gpu_lock);
    int rc = gpu_send_cmd_locked(&req, sizeof(req), &resp, sizeof(resp),
                                 VIRTIO_GPU_RESP_OK_NODATA);
    spin_unlock_irqrestore(&g_gpu_lock, flags);
    return rc;
}

static int gpu_cmd_set_scanout(uint32_t scanout_id, uint32_t res_id,
                               uint32_t w, uint32_t h) {
    vgpu_set_scanout_t req;
    vgpu_ctrl_hdr_t resp;
    memset(&req, 0, sizeof(req));
    req.hdr.type = VIRTIO_GPU_CMD_SET_SCANOUT;
    req.r.x = 0;
    req.r.y = 0;
    req.r.width = w;
    req.r.height = h;
    req.scanout_id = scanout_id;
    req.resource_id = res_id;
    uint64_t flags = spin_lock_irqsave(&g_gpu_lock);
    int rc = gpu_send_cmd_locked(&req, sizeof(req), &resp, sizeof(resp),
                                 VIRTIO_GPU_RESP_OK_NODATA);
    spin_unlock_irqrestore(&g_gpu_lock, flags);
    return rc;
}

static void gpu_cmd_teardown_resource(uint32_t res_id) {
    vgpu_ctrl_hdr_t resp;
    (void)gpu_cmd_set_scanout(GPU_SCANOUT_ID, 0, 0, 0);

    vgpu_detach_backing_t db;
    memset(&db, 0, sizeof(db));
    db.hdr.type = VIRTIO_GPU_CMD_RESOURCE_DETACH_BACKING;
    db.resource_id = res_id;
    uint64_t flags = spin_lock_irqsave(&g_gpu_lock);
    (void)gpu_send_cmd_locked(&db, sizeof(db), &resp, sizeof(resp), 0);
    spin_unlock_irqrestore(&g_gpu_lock, flags);

    vgpu_resource_unref_t ur;
    memset(&ur, 0, sizeof(ur));
    ur.hdr.type = VIRTIO_GPU_CMD_RESOURCE_UNREF;
    ur.resource_id = res_id;
    flags = spin_lock_irqsave(&g_gpu_lock);
    (void)gpu_send_cmd_locked(&ur, sizeof(ur), &resp, sizeof(resp), 0);
    spin_unlock_irqrestore(&g_gpu_lock, flags);
    g_res_live = false;
}

static int gpu_cmd_transfer_and_flush(uint32_t res_id, uint32_t x, uint32_t y,
                                      uint32_t w, uint32_t h, uint32_t stride_px) {
    vgpu_transfer_to_host_2d_t xfer;
    vgpu_resource_flush_t fl;
    vgpu_ctrl_hdr_t resp;

    memset(&xfer, 0, sizeof(xfer));
    xfer.hdr.type = VIRTIO_GPU_CMD_TRANSFER_TO_HOST_2D;
    xfer.r.x = x;
    xfer.r.y = y;
    xfer.r.width = w;
    xfer.r.height = h;
    xfer.offset = ((uint64_t)y * (uint64_t)stride_px + (uint64_t)x) * 4ULL;
    xfer.resource_id = res_id;

    memset(&fl, 0, sizeof(fl));
    fl.hdr.type = VIRTIO_GPU_CMD_RESOURCE_FLUSH;
    fl.r.x = x;
    fl.r.y = y;
    fl.r.width = w;
    fl.r.height = h;
    fl.resource_id = res_id;

    uint64_t flags = spin_lock_irqsave(&g_gpu_lock);
    int rc = gpu_send_cmd_locked(&xfer, sizeof(xfer), &resp, sizeof(resp),
                                 VIRTIO_GPU_RESP_OK_NODATA);
    if (rc == 0) {
        rc = gpu_send_cmd_locked(&fl, sizeof(fl), &resp, sizeof(resp),
                                 VIRTIO_GPU_RESP_OK_NODATA);
    }
    spin_unlock_irqrestore(&g_gpu_lock, flags);
    return rc;
}

/* Verify that virtual range [virt, virt+bytes) maps to physically contiguous RAM. */
static bool gpu_verify_contiguous(uint64_t virt, uint32_t bytes, uint64_t *out_phys) {
    uint64_t base = paging_get_physical(virt);
    if (!base) return false;
    uint32_t pages = (bytes + PAGE_SIZE - 1U) / PAGE_SIZE;
    for (uint32_t i = 1; i < pages; i++) {
        uint64_t pa = paging_get_physical(virt + (uint64_t)i * PAGE_SIZE);
        if (pa != base + (uint64_t)i * PAGE_SIZE) return false;
    }
    if (out_phys) *out_phys = base;
    return true;
}

static bool gpu_setup_scanout_2d(uint32_t target_w, uint32_t target_h,
                                 uint64_t backing_phys, uint32_t backing_bytes) {
    uint32_t need_bytes = target_w * target_h * 4U;
    if (!backing_phys || need_bytes == 0 || need_bytes > backing_bytes) return false;

    if (gpu_cmd_resource_create_2d(GPU_RESOURCE_ID, target_w, target_h) < 0) {
        kprintf("[VIRTIO_GPU] RESOURCE_CREATE_2D %ux%u failed\n", target_w, target_h);
        return false;
    }
    if (gpu_cmd_attach_backing(GPU_RESOURCE_ID, backing_phys, need_bytes) < 0) {
        kprintf("[VIRTIO_GPU] RESOURCE_ATTACH_BACKING failed\n");
        gpu_cmd_teardown_resource(GPU_RESOURCE_ID);
        return false;
    }
    if (gpu_cmd_set_scanout(GPU_SCANOUT_ID, GPU_RESOURCE_ID, target_w, target_h) < 0) {
        kprintf("[VIRTIO_GPU] SET_SCANOUT failed\n");
        gpu_cmd_teardown_resource(GPU_RESOURCE_ID);
        return false;
    }
    g_res_live = true;
    g_res_w = target_w;
    g_res_h = target_h;
    return true;
}

static bool gpu_hw_init(const pci_dev_info_t *info) {
    if (!gpu_probe_modern_pci(info)) return false;

    virtio_device_reset(&g_gpu_dev);
    virtio_set_status(&g_gpu_dev, VIRTIO_STATUS_ACK);
    virtio_set_status(&g_gpu_dev, VIRTIO_STATUS_ACK | VIRTIO_STATUS_DRIVER);

    uint64_t host_feat = virtio_get_features(&g_gpu_dev);
    uint64_t want_feat = host_feat & ((1ULL << VIRTIO_F_VERSION_1) |
                                      (1ULL << VIRTIO_GPU_F_EDID));
    if (!(want_feat & (1ULL << VIRTIO_F_VERSION_1))) {
        kprintf("[VIRTIO_GPU] device missing VIRTIO_F_VERSION_1 (host=0x%llx)\n",
                (unsigned long long)host_feat);
        virtio_device_reset(&g_gpu_dev);
        return false;
    }
    virtio_set_features(&g_gpu_dev, want_feat);
    g_edid_enabled = (want_feat & (1ULL << VIRTIO_GPU_F_EDID)) != 0;

    uint32_t st = VIRTIO_STATUS_ACK | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK;
    virtio_set_status(&g_gpu_dev, st);
    if (!(virtio_get_status(&g_gpu_dev) & VIRTIO_STATUS_FEATURES_OK)) {
        kprintf("[VIRTIO_GPU] FEATURES_OK rejected\n");
        virtio_device_reset(&g_gpu_dev);
        return false;
    }

    if (virtio_setup_queue(&g_gpu_dev, 0, 16) < 0) {
        kprintf("[VIRTIO_GPU] controlq (queue 0) setup failed\n");
        virtio_device_reset(&g_gpu_dev);
        return false;
    }
    g_ctrl_vq = g_gpu_dev.queues[0];

    g_cmd_phys = pmm_alloc_page();
    if (!g_cmd_phys || g_cmd_phys >= 0x40000000ULL) {
        kprintf("[VIRTIO_GPU] command DMA page allocation failed\n");
        virtio_device_reset(&g_gpu_dev);
        return false;
    }
    g_cmd_virt = (uint8_t *)(uintptr_t)g_cmd_phys;
    memset(g_cmd_virt, 0, PAGE_SIZE);

    virtio_device_ready(&g_gpu_dev);

    vgpu_resp_display_info_t dinfo;
    memset(&dinfo, 0, sizeof(dinfo));
    uint32_t host_w = 0, host_h = 0;
    if (gpu_cmd_get_display_info(&dinfo) == 0) {
        if (dinfo.pmodes[0].enabled &&
            dinfo.pmodes[0].r.width >= 640 && dinfo.pmodes[0].r.height >= 480) {
            host_w = dinfo.pmodes[0].r.width;
            host_h = dinfo.pmodes[0].r.height;
        }
        kprintf("[VIRTIO_GPU] GET_DISPLAY_INFO pmode0=%ux%u enabled=%u\n",
                dinfo.pmodes[0].r.width, dinfo.pmodes[0].r.height,
                dinfo.pmodes[0].enabled);
    } else {
        kprintf("[VIRTIO_GPU] GET_DISPLAY_INFO failed\n");
        virtio_device_reset(&g_gpu_dev);
        return false;
    }

    /* Choose backing buffer & mode: reuse BGA's contiguous PMM backbuffer when
     * present so guest rendering stays zero-copy; otherwise allocate one. */
    fb_info_t *info_fb = fb_get_info();
    uint32_t *existing_bb = fb_get_backbuffer();
    uint32_t target_w = 0, target_h = 0;

    if (existing_bb && info_fb && info_fb->width >= 640 && info_fb->height >= 480 &&
        info_fb->width <= GPU_MAX_W && info_fb->height <= GPU_MAX_H &&
        (uint32_t)fb_get_stride() == info_fb->width) {
        target_w = info_fb->width;
        target_h = info_fb->height;
        uint32_t max_bytes = target_w * target_h * 4U;
        if (!gpu_verify_contiguous((uint64_t)(uintptr_t)existing_bb, max_bytes,
                                   &g_backing_phys)) {
            kprintf("[VIRTIO_GPU] existing backbuffer not contiguous\n");
            virtio_device_reset(&g_gpu_dev);
            return false;
        }
        if (gpu_verify_contiguous((uint64_t)(uintptr_t)existing_bb,
                                  GPU_MAX_W * GPU_MAX_H * 4U, NULL)) {
            g_backing_bytes = GPU_MAX_W * GPU_MAX_H * 4U;
        } else {
            g_backing_bytes = max_bytes;
        }
        fb = existing_bb;
    } else {
        target_w = (host_w >= 640 && host_w <= 1600) ? host_w : GPU_DEFAULT_W;
        target_h = (host_h >= 480 && host_h <= 900) ? host_h : GPU_DEFAULT_H;
        uint32_t alloc_bytes = GPU_MAX_W * GPU_MAX_H * 4U;
        uint32_t pages = (alloc_bytes + PAGE_SIZE - 1U) / PAGE_SIZE;
        uint64_t phys = pmm_alloc_contiguous(pages);
        if (!phys) {
            alloc_bytes = target_w * target_h * 4U;
            pages = (alloc_bytes + PAGE_SIZE - 1U) / PAGE_SIZE;
            phys = pmm_alloc_contiguous(pages);
        }
        if (!phys) {
            kprintf("[VIRTIO_GPU] guest backing alloc failed\n");
            virtio_device_reset(&g_gpu_dev);
            return false;
        }
        g_backing_phys = phys;
        g_backing_bytes = pages * PAGE_SIZE;
        fb_attach_virtio_backing(phys, GPU_BACKING_VIRT_BASE, target_w, target_h);
        fb = (uint32_t *)(uintptr_t)GPU_BACKING_VIRT_BASE;
        memset(fb, 0, (size_t)target_w * (size_t)target_h * 4U);
    }

    if (!gpu_setup_scanout_2d(target_w, target_h, g_backing_phys, g_backing_bytes)) {
        virtio_device_reset(&g_gpu_dev);
        return false;
    }

    width = target_w;
    height = target_h;
    g_gpu_active = true;
    (void)gpu_cmd_transfer_and_flush(GPU_RESOURCE_ID, 0, 0, width, height, width);
    return true;
}

/* ---- Public API (signatures preserved) ---------------------------------- */
void virtio_gpu_init(void) {
    pci_dev_info_t info;
    if (pci_find_device(0x1AF4, 0x1050, &info)) {
        virtio_gpu_pci_found = true;
        kprintf("[VIRTIO_GPU] PCI device 1AF4:1050 detected (%02x:%02x.%u)\n",
                info.loc.bus, info.loc.slot, info.loc.func);
        if (gpu_hw_init(&info)) {
            driver_register("virtio-gpu", "display", "ready", "VirtIO-GPU 2D PCI");
            kprintf("[GPU] Backend=virtio-gpu 2D virgl=0 ctx=0 %ux%u\n", width, height);
            return;
        }
        kprintf("[VIRTIO_GPU] 2D init failed; falling back to BGA/VBE\n");
    }

    fb_info_t *info_fb = fb_get_info();
    if (info_fb) {
        width = info_fb->width;
        height = info_fb->height;
        fb = fb_get_backbuffer();
    }
    driver_register("virtio-gpu", "display", fb ? "fallback" : "none",
                    "Bochs BGA / VBE framebuffer");
    kprintf("[GPU] Backend=BGA virgl=0 ctx=0 %ux%u%s\n",
            width, height, fb ? "" : " (text mode)");
}

void virtio_gpu_set_mode(uint32_t w, uint32_t h) {
    if (w < 640 || h < 480 || w > GPU_MAX_W || h > GPU_MAX_H) return;
    if (g_gpu_active && (w != g_res_w || h != g_res_h)) {
        if (w * h * 4U <= g_backing_bytes) {
            if (g_res_live) gpu_cmd_teardown_resource(GPU_RESOURCE_ID);
            if (!gpu_setup_scanout_2d(w, h, g_backing_phys, g_backing_bytes)) {
                g_gpu_active = false;
                kprintf("[VIRTIO_GPU] mode switch %ux%u failed; disabling 2D\n", w, h);
            }
        }
    }
    width = w;
    height = h;
}

void virtio_gpu_flush(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    if (!g_gpu_active) {
        fb_flush();
        return;
    }
    if (w == 0 || h == 0 || x >= g_res_w || y >= g_res_h) return;
    if (x + w > g_res_w) w = g_res_w - x;
    if (y + h > g_res_h) h = g_res_h - y;
    if (w == 0 || h == 0) return;
    (void)gpu_cmd_transfer_and_flush(GPU_RESOURCE_ID, x, y, w, h, g_res_w);
}

uint32_t *virtio_gpu_get_framebuffer(void) { return fb ? fb : fb_get_backbuffer(); }
uint32_t virtio_gpu_get_width(void) { return width; }
uint32_t virtio_gpu_get_height(void) { return height; }

void gpu_get_info(gpu_info_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->backend = g_gpu_active ? "virtio-gpu 2D" : "BGA";
    out->pci_vendor = virtio_gpu_pci_found ? 0x1AF4 : 0;
    out->pci_device = virtio_gpu_pci_found ? 0x1050 : 0;
    out->width = width;
    out->height = height;
    out->num_capsets = 0;
    out->virgl_enabled = false;
    out->edid_enabled = g_edid_enabled;
    out->ctx_active = false;
}
