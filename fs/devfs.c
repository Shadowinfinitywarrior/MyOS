#include "devfs.h"
#include "ramfs.h"
#include "../kernel/heap.h"
#include "../kernel/timer.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../drivers/framebuffer.h"
#include "../drivers/screen.h"
#include "../drivers/keyboard.h"
#include "../drivers/rtc.h"
#include "../drivers/ata.h"
#include "../include/blkdev.h"
#include "../lib/ipc.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

extern char keyboard_getchar(void);

/* /dev/null — discards all writes, reads return EOF */
static int devnull_read(vfs_node_t *n, uint64_t off, uint32_t sz, void *buf) {
    (void)n; (void)off; (void)sz; (void)buf;
    return 0;
}
static int devnull_write(vfs_node_t *n, uint64_t off, uint32_t sz, const void *buf) {
    (void)n; (void)off; (void)buf;
    return sz;   /* Pretend we wrote everything */
}

/* /dev/zero — reads return zeros */
static int devzero_read(vfs_node_t *n, uint64_t off, uint32_t sz, void *buf) {
    (void)n; (void)off;
    memset(buf, 0, sz);
    return sz;
}
static int devzero_write(vfs_node_t *n, uint64_t off, uint32_t sz, const void *buf) {
    (void)n; (void)off; (void)buf;
    return sz;
}

/* /dev/random — simple PRNG */
static uint32_t prng_state = 12345;
static int devrandom_read(vfs_node_t *n, uint64_t off, uint32_t sz, void *buf) {
    (void)n; (void)off;
    uint8_t *p = (uint8_t *)buf;
    for (uint32_t i = 0; i < sz; i++) {
        prng_state = prng_state * 1103515245 + 12345;
        p[i] = (prng_state >> 16) & 0xFF;
    }
    return sz;
}

/* /dev/console — keyboard input, screen output */
static int devconsole_read(vfs_node_t *n, uint64_t off, uint32_t sz, void *buf) {
    (void)n; (void)off;
    char *p = (char *)buf;
    for (uint32_t i = 0; i < sz; i++) {
        p[i] = keyboard_getchar();
        if (p[i] == '\n') return i + 1;
    }
    return sz;
}
static int devconsole_write(vfs_node_t *n, uint64_t off, uint32_t sz, const void *buf) {
    (void)n; (void)off;
    const char *p = (const char *)buf;
    for (uint32_t i = 0; i < sz; i++)
        screen_putchar(p[i]);
    screen_sync_vga();
    return sz;
}

/* /dev/rtc — returns current time as string on read */
static int devrtc_read(vfs_node_t *n, uint64_t off, uint32_t sz, void *buf) {
    (void)n; (void)off;
    datetime_t dt;
    rtc_get_time(&dt);
    char timebuf[32];
    ksprintf(timebuf, sizeof(timebuf), "%04d-%02d-%02d %02d:%02d:%02d\n",
             dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second);
    uint32_t len = MIN(sz, strlen(timebuf));
    memcpy(buf, timebuf, len);
    return len;
}

/* /dev/uptime — returns uptime as string */
static int devuptime_read(vfs_node_t *n, uint64_t off, uint32_t sz, void *buf) {
    (void)n; (void)off;
    uint32_t secs = timer_get_seconds();
    char buf2[32];
    ksprintf(buf2, sizeof(buf2), "%u\n", secs);
    uint32_t len = MIN(sz, strlen(buf2));
    memcpy(buf, buf2, len);
    return len;
}

/* Block device read/write — exposes every registered block_device_t (sd*, vda, ahci*, nvme*) */
static int devblock_read(vfs_node_t *n, uint64_t off, uint32_t sz, void *buf) {
    block_device_t *bdev = (block_device_t *)n->private_data;
    if (!bdev || !bdev->present || !buf) return -1;
    if (sz == 0) return 0;
    uint32_t sec_sz = bdev->sector_size ? bdev->sector_size : BLKDEV_SECTOR_SIZE;
    uint64_t total_bytes = bdev->total_sectors * (uint64_t)sec_sz;
    if (off >= total_bytes) return 0;
    if ((uint64_t)sz > total_bytes - off) sz = (uint32_t)(total_bytes - off);
    uint64_t sector = off / sec_sz;
    uint32_t sec_off = (uint32_t)(off % sec_sz);
    uint32_t count = (sec_off + sz + sec_sz - 1U) / sec_sz;
    uint8_t *tmp = (uint8_t *)kmalloc((size_t)count * sec_sz);
    if (!tmp) return -1;
    int ret = blkdev_read(bdev, sector, count, tmp);
    if (ret == 0) {
        memcpy(buf, tmp + sec_off, sz);
        ret = (int)sz;
    } else {
        ret = -1;
    }
    kfree(tmp);
    return ret;
}

static int devblock_write(vfs_node_t *n, uint64_t off, uint32_t sz, const void *buf) {
    block_device_t *bdev = (block_device_t *)n->private_data;
    if (!bdev || !bdev->present || bdev->read_only || !buf) return -1;
    if (sz == 0) return 0;
    uint32_t sec_sz = bdev->sector_size ? bdev->sector_size : BLKDEV_SECTOR_SIZE;
    uint64_t total_bytes = bdev->total_sectors * (uint64_t)sec_sz;
    if (off >= total_bytes) return 0;
    if ((uint64_t)sz > total_bytes - off) sz = (uint32_t)(total_bytes - off);
    uint64_t sector = off / sec_sz;
    uint32_t sec_off = (uint32_t)(off % sec_sz);
    uint32_t count = (sec_off + sz + sec_sz - 1U) / sec_sz;
    uint8_t *tmp = (uint8_t *)kmalloc((size_t)count * sec_sz);
    if (!tmp) return -1;
    /* Read-modify-write for partial sectors */
    if (sec_off != 0 || (sz % sec_sz) != 0) {
        if (blkdev_read(bdev, sector, count, tmp) != 0) {
            kfree(tmp);
            return -1;
        }
    }
    memcpy(tmp + sec_off, buf, sz);
    int ret = blkdev_write(bdev, sector, count, tmp);
    kfree(tmp);
    return ret == 0 ? (int)sz : -1;
}

/* Open/close for block devices to add logging */
static int devblock_open(vfs_node_t *node, uint32_t flags) {
    (void)flags;
    kprintf("[DEVFS] Opening block device /dev/%s\n", node->name);
    return 0;
}

static int devblock_close(vfs_node_t *node) {
    kprintf("[DEVFS] Closing block device /dev/%s\n", node->name);
    return 0;
}

/* Device descriptor table. Nodes are created ONCE at devfs_init and cached:
 * vfs_resolve_path("/dev/...") must hand back a stable pointer without a
 * fresh allocation, otherwise every open/read/write leaks a node. */
static int __attribute__((unused)) devfb_read (vfs_node_t *n, uint64_t off, uint32_t sz, void *buf) {
    (void)n;
    fb_info_t *fb = fb_get_info();
    if (!fb) return 0;
    uint32_t *back = fb_get_backbuffer();
    if (!back) return 0;
    size_t total_bytes = (size_t)fb->width * fb->height * fb->bpp / 8;
    if (off >= total_bytes) return 0;
    size_t readable = sz;
    if (off + readable > total_bytes) readable = total_bytes - off;
    memcpy(buf, ((uint8_t*)back) + off, readable);
    return (int)readable;
}
static int __attribute__((unused)) devfb_write (vfs_node_t *n, uint64_t off, uint32_t sz, const void *buf) {
    (void)n;
    fb_info_t *fb = fb_get_info();
    if (!fb) return 0;
    uint32_t *back = fb_get_backbuffer();
    if (!back) return 0;
    size_t total_bytes = (size_t)fb->width * fb->height * fb->bpp / 8;
    if (off >= total_bytes) return 0;
    size_t writable = sz;
    if (off + writable > total_bytes) writable = total_bytes - off;
    memcpy(((uint8_t*)back) + off, buf, writable);
    fb_add_damage(0, 0, fb->width, fb->height);
    return (int)writable;
}
enum {
    DEV_NULL,
    DEV_ZERO,
    DEV_RANDOM,
    DEV_CONSOLE,
    DEV_RTC,
    DEV_UPTIME,
    DEV_COUNT
};

static vfs_node_t *g_dev_nodes[DEV_COUNT] = {0};
static vfs_node_t *g_blk_nodes[BLKDEV_MAX_DEVICES] = {0};
static int g_blk_node_count = 0;

static vfs_node_t *devfs_finddir(vfs_node_t *node, const char *name) {
    (void)node;
    if (!name) return NULL;

    for (int i = 0; i < DEV_COUNT; i++) {
        if (g_dev_nodes[i] && strcmp(name, g_dev_nodes[i]->name) == 0) {
            return g_dev_nodes[i];
        }
    }
    for (int i = 0; i < g_blk_node_count; i++) {
        if (g_blk_nodes[i] && strcmp(name, g_blk_nodes[i]->name) == 0) {
            return g_blk_nodes[i];
        }
    }
    return NULL;
}

static vfs_node_t *devfs_readdir(vfs_node_t *node, uint32_t index) {
    (void)node;
    if (index < DEV_COUNT) {
        return g_dev_nodes[index];
    }
    int blk_idx = (int)(index - DEV_COUNT);
    if (blk_idx >= 0 && blk_idx < g_blk_node_count) {
        return g_blk_nodes[blk_idx];
    }
    return NULL;
}

static struct dev_entry {
    const char *name;
    read_fn  read;
    write_fn write;
} g_devices[] = {
    { "null",    devnull_read,    devnull_write    },
    { "zero",    devzero_read,    devzero_write    },
    { "random",  devrandom_read,  NULL             },
    { "console", devconsole_read, devconsole_write },
    { "rtc",     devrtc_read,     NULL             },
    { "uptime",  devuptime_read,  NULL             },
    { NULL, NULL, NULL }
};

static int devfs_has_blk(const char *name) {
    for (int i = 0; i < g_blk_node_count; i++) {
        if (g_blk_nodes[i] && strcmp(g_blk_nodes[i]->name, name) == 0) {
            return 1;
        }
    }
    return 0;
}

/* Create /dev/<name> for every present registered block_device_t (sd*, vda,
 * ahci*, nvme*, partitions). Safe to call multiple times: skips duplicates.
 * devfs_init runs in PHASE2 before storage probing (PHASE3), so this is
 * called again after ahci_probe() and nvme_probe(). */
void devfs_register_blocks(void) {
    for (int i = 0; i < BLKDEV_MAX_DEVICES && g_blk_node_count < BLKDEV_MAX_DEVICES; i++) {
        block_device_t *bdev = blkdev_at(i);
        if (!bdev || !bdev->present || !bdev->name[0]) continue;
        if (devfs_has_blk(bdev->name)) continue;

        uint32_t sec_sz = bdev->sector_size ? bdev->sector_size : BLKDEV_SECTOR_SIZE;
        vfs_node_t *blk = (vfs_node_t *)kzalloc(sizeof(vfs_node_t));
        if (!blk) break;
        strncpy(blk->name, bdev->name, VFS_NAME_MAX - 1);
        blk->flags = VFS_FILE;
        blk->length = bdev->total_sectors * (uint64_t)sec_sz;
        blk->read = devblock_read;
        blk->write = devblock_write;
        blk->open = devblock_open;
        blk->close = devblock_close;
        blk->private_data = (void *)bdev;
        g_blk_nodes[g_blk_node_count++] = blk;
        kprintf("[DEVFS]   /dev/%s (%llu sectors, %llu MB)\n",
                blk->name,
                (unsigned long long)bdev->total_sectors,
                (unsigned long long)(blk->length / (1024ULL * 1024ULL)));
    }
}

vfs_node_t *devfs_init(void) {
    /* Initialize IPC system before exposing /dev/shm/wm_pipe */
    ipc_init();

    for (int i = 0; g_devices[i].name; i++) {
        vfs_node_t *dev = (vfs_node_t *)kzalloc(sizeof(vfs_node_t));
        strncpy(dev->name, g_devices[i].name, VFS_NAME_MAX);
        dev->flags = VFS_FILE;
        dev->read = g_devices[i].read;
        dev->write = g_devices[i].write;
        g_dev_nodes[i] = dev;
    }

    devfs_register_blocks();

    /* The VFS root (ramfs) links this node into its children list as a
     * ramfs_node_t, so the allocation must cover ramfs's trailing link
     * fields; a bare vfs_node_t overflows the heap block. The extra fields
     * stay zero - devfs resolves children by name, not by the child list. */
    vfs_node_t *root_dev = (vfs_node_t *)kzalloc(sizeof(ramfs_node_t));
    strcpy(root_dev->name, "dev");
    root_dev->flags = VFS_DIRECTORY;
    root_dev->finddir = devfs_finddir;
    root_dev->readdir = devfs_readdir;

    kprintf("[DEVFS] Device filesystem initialized\n");
    kprintf("[DEVFS]   /dev/null, /dev/zero, /dev/random\n");
    kprintf("[DEVFS]   /dev/console, /dev/rtc, /dev/uptime\n");

    return root_dev;
}

