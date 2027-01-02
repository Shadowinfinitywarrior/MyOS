#include "blkdev.h"
#include "gpt.h"
#include "../drivers/ata.h"
#include "../drivers/virtio_blk.h"
#include "../include/spinlock.h"
#include "../kernel/heap.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

/* Mixed-endian GPT type GUIDs, as stored on disk. */
const uint8_t BLKDEV_GUID_EFI_SYSTEM[16]   = {0x28,0x73,0x2A,0xC1,0x1F,0xF8,0xD2,0x11,0xBA,0x4B,0x00,0xA0,0xC9,0x3E,0xC9,0x3B};
const uint8_t BLKDEV_GUID_LINUX_DATA[16]   = {0xAF,0x3D,0xC6,0x0F,0x83,0x84,0x72,0x47,0x8E,0x79,0x3D,0x69,0xD8,0x47,0x7D,0xE4};
const uint8_t BLKDEV_GUID_LINUX_SWAP[16]   = {0x6D,0xFD,0x57,0x06,0xAB,0xA4,0xC4,0x43,0x84,0xE5,0x09,0x33,0xC6,0xB4,0xA2,0xF7};
const uint8_t BLKDEV_GUID_MS_BASIC_DATA[16]= {0xA2,0xA0,0xD0,0xEB,0xE5,0xB9,0x33,0x44,0x87,0xC0,0x68,0xB6,0xB7,0x26,0x99,0xC7};

static block_device_t *devices[BLKDEV_MAX_DEVICES];
static spinlock_t blkdev_lock = SPINLOCK_INIT;
static int next_index = 0;

void blkdev_init(void) {
    spinlock_init(&blkdev_lock);
}

static block_device_t *dev_alloc(void) {
    block_device_t *d = (block_device_t *)kzalloc(sizeof(block_device_t));
    if (!d) return NULL;
    d->sector_size = BLKDEV_SECTOR_SIZE;
    d->max_sectors_per_io = 255;
    d->present = true;
    return d;
}

block_device_t *blkdev_register(const char *name, uint64_t total_sectors, void *priv,
                                int (*read)(block_device_t *, uint64_t, uint32_t, void *),
                                int (*write)(block_device_t *, uint64_t, uint32_t, const void *),
                                int (*flush)(block_device_t *)) {
    if (!name || !read) return NULL;
    uint64_t flags = spin_lock_irqsave(&blkdev_lock);
    block_device_t *dup = NULL;
    for (int i = 0; i < BLKDEV_MAX_DEVICES; i++) {
        if (devices[i] && strcmp(devices[i]->name, name) == 0) { dup = devices[i]; break; }
    }
    if (dup) { spin_unlock_irqrestore(&blkdev_lock, flags); return dup; }

    block_device_t *d = dev_alloc();
    if (!d) { spin_unlock_irqrestore(&blkdev_lock, flags); return NULL; }
    strncpy(d->name, name, BLKDEV_NAME_MAX - 1);
    d->total_sectors = total_sectors;
    d->priv = priv;
    d->read = read;
    d->write = write;
    d->flush = flush;
    d->read_only = true; /* Default safe read-only until verified as MyOS boot/config disk */
    for (int i = 0; i < BLKDEV_MAX_DEVICES; i++) {
        if (!devices[i]) { d->index = next_index++; devices[i] = d; break; }
    }
    spin_unlock_irqrestore(&blkdev_lock, flags);
    kprintf("[BLKDEV] registered %s: %llu sectors\n", d->name,
            (unsigned long long)d->total_sectors);
    return d;
}

/* ---- partition device I/O: shift every LBA by the partition offset ---- */

static int part_read(block_device_t *dev, uint64_t lba, uint32_t count, void *buf) {
    return blkdev_read(dev->whole, dev->part_offset + lba, count, buf);
}

static int part_write(block_device_t *dev, uint64_t lba, uint32_t count, const void *buf) {
    if (!dev || !dev->whole || !dev->whole->write || dev->read_only) return -1;
    if (lba + count > dev->total_sectors) return -1;
    if (dev->part_offset + lba + count > dev->whole->total_sectors) return -1;
    return dev->whole->write(dev->whole, dev->part_offset + lba, count, buf);
}

static int part_flush(block_device_t *dev) {
    return blkdev_flush(dev->whole);
}

block_device_t *blkdev_register_partition(block_device_t *whole, const char *name,
                                          uint64_t offset_sectors, uint64_t total_sectors,
                                          bool removable) {
    if (!whole || !name) return NULL;
    block_device_t *d = dev_alloc();
    if (!d) return NULL;
    strncpy(d->name, name, BLKDEV_NAME_MAX - 1);
    d->total_sectors = total_sectors;
    d->whole = whole;
    d->part_offset = offset_sectors;
    d->removable = removable || whole->removable;
    d->read_only = true; /* Default safe read-only until explicitly unlocked */
    d->max_sectors_per_io = whole->max_sectors_per_io;
    d->read = part_read;
    d->write = part_write;
    d->flush = part_flush;
    d->priv = whole->priv;

    uint64_t flags = spin_lock_irqsave(&blkdev_lock);
    for (int i = 0; i < BLKDEV_MAX_DEVICES; i++) {
        if (!devices[i]) { d->index = next_index++; devices[i] = d; break; }
    }
    spin_unlock_irqrestore(&blkdev_lock, flags);
    kprintf("[BLKDEV] partition %s on %s: offset=%llu size=%llu sectors\n",
            d->name, whole->name, (unsigned long long)offset_sectors,
            (unsigned long long)total_sectors);
    return d;
}

int blkdev_unregister(block_device_t *dev) {
    if (!dev) return -1;
    uint64_t flags = spin_lock_irqsave(&blkdev_lock);
    for (int i = 0; i < BLKDEV_MAX_DEVICES; i++) {
        if (devices[i] == dev) { devices[i] = NULL; break; }
    }
    spin_unlock_irqrestore(&blkdev_lock, flags);
    kfree(dev);
    return 0;
}

block_device_t *blkdev_get(const char *name) {
    if (!name) return NULL;
    uint64_t flags = spin_lock_irqsave(&blkdev_lock);
    block_device_t *found = NULL;
    for (int i = 0; i < BLKDEV_MAX_DEVICES; i++) {
        if (devices[i] && strcmp(devices[i]->name, name) == 0) { found = devices[i]; break; }
    }
    spin_unlock_irqrestore(&blkdev_lock, flags);
    return found;
}

int blkdev_count(void) {
    int n = 0;
    for (int i = 0; i < BLKDEV_MAX_DEVICES; i++) if (devices[i]) n++;
    return n;
}

block_device_t *blkdev_at(int index) {
    block_device_t *d = NULL;
    for (int i = 0; i < BLKDEV_MAX_DEVICES; i++) {
        if (devices[i] && devices[i]->index == index) { d = devices[i]; break; }
    }
    return d;
}

block_device_t *blkdev_first_disk(void) {
    for (int i = 0; i < BLKDEV_MAX_DEVICES; i++) {
        if (devices[i] && !devices[i]->whole) return devices[i];
    }
    return NULL;
}

int blkdev_read(block_device_t *dev, uint64_t lba, uint32_t count, void *buf) {
    if (!dev || !dev->read || !buf) return -1;
    if (count == 0) return 0;
    if (lba + count > dev->total_sectors) return -1;
    uint32_t done = 0;
    while (done < count) {
        uint32_t chunk = count - done;
        if (chunk > dev->max_sectors_per_io) chunk = dev->max_sectors_per_io;
        int rc = dev->read(dev, lba + done, chunk, (uint8_t *)buf + (uint64_t)done * dev->sector_size);
        if (rc != 0) return rc;
        done += chunk;
    }
    return 0;
}

void blkdev_set_verified_boot_disk(block_device_t *dev) {
    /* Whole disks are never unlocked directly; only verified partitions may be written. */
    if (!dev) return;
    kprintf("[BLKDEV] Whole disk %s kept read-only (partition-only write policy)\n", dev->name);
}

void blkdev_set_partition_writable(block_device_t *part, bool allow) {
    if (!part || part->whole == NULL) return; /* refuse whole disks */
    part->read_only = !allow;
    kprintf("[BLKDEV] Partition %s write=%s (parent %s stays read-only)\n",
            part->name, allow ? "enabled" : "blocked", part->whole->name);
}

bool blkdev_is_writable(const block_device_t *dev) {
    if (!dev || !dev->write) return false;
    if (dev->whole == NULL && !dev->installer_unlocked) return false;
    return !dev->read_only;
}

#ifdef MYOS_BLKDEV_TEST
static int g_fake_write_hits = 0;
static int fake_write_spy(block_device_t *dev, uint64_t lba, uint32_t count, const void *buf) {
    (void)dev; (void)lba; (void)count; (void)buf;
    g_fake_write_hits++;
    return 0; /* spy only — never writes to real media */
}

int blkdev_test_ro_protection(void) {
    uint8_t dummy[512];
    memset(dummy, 0xA5, sizeof(dummy));
    int blocked = 0, unexpected_ok = 0;
    g_fake_write_hits = 0;
    for (int i = 0; i < BLKDEV_MAX_DEVICES; i++) {
        block_device_t *d = devices[i];
        if (!d || blkdev_is_writable(d)) continue;
        int (*orig_write)(block_device_t *, uint64_t, uint32_t, const void *) = d->write;
        d->write = fake_write_spy;
        int rc = blkdev_write(d, 0, 1, dummy);
        d->write = orig_write;
        if (rc == 0) {
            unexpected_ok++;
            kprintf("[BLKDEV_TEST] ERROR: write to read-only %s succeeded!\n", d->name);
        } else {
            blocked++;
        }
    }
    kprintf("[BLKDEV_TEST] blocked=%d unexpected_ok=%d spy_hits=%d\n",
            blocked, unexpected_ok, g_fake_write_hits);
    return (unexpected_ok == 0 && g_fake_write_hits == 0) ? 0 : -1;
}
#endif

int blkdev_write(block_device_t *dev, uint64_t lba, uint32_t count, const void *buf) {
    if (!dev || !dev->read || !buf) return -1;
    if (!blkdev_is_writable(dev)) {
        kprintf("[BLKDEV] blocked write to read-only device %s (lba=%llu)\n",
                dev->name, (unsigned long long)lba);
        return -1;
    }
    if (count == 0) return 0;
    if (lba + count > dev->total_sectors) return -1;
    uint32_t done = 0;
    while (done < count) {
        uint32_t chunk = count - done;
        if (chunk > dev->max_sectors_per_io) chunk = dev->max_sectors_per_io;
        int rc = dev->write(dev, lba + done, chunk, (const uint8_t *)buf + (uint64_t)done * dev->sector_size);
        if (rc != 0) return rc;
        done += chunk;
    }
    return 0;
}

int blkdev_flush(block_device_t *dev) {
    if (!dev) return -1;
    if (dev->flush) return dev->flush(dev);
    return 0;
}

/* ---- backend adapters ---- */

static int virtio_backend_read(block_device_t *dev, uint64_t lba, uint32_t count, void *buf) {
    (void)dev;
    return virtio_blk_read((uint32_t)lba, count, buf);
}

static int virtio_backend_write(block_device_t *dev, uint64_t lba, uint32_t count, const void *buf) {
    (void)dev;
    return virtio_blk_write((uint32_t)lba, count, buf);
}

void blkdev_register_virtio_blk(void) {
    uint64_t cap = virtio_blk_get_capacity();
    if (!cap) return;
    block_device_t *d = blkdev_register("vda", cap, NULL,
                                       virtio_backend_read, virtio_backend_write, NULL);
    if (d) {
        /* virtio-blk caps a single request at size_max bytes (512 here), so
         * the layer must chunk to one sector per backend call. */
        d->max_sectors_per_io = 1;
        blkdev_scan_partitions(d);
    }
}

typedef struct ata_backend {
    ata_device_t *dev;
} ata_backend_t;

static int ata_backend_read(block_device_t *dev, uint64_t lba, uint32_t count, void *buf) {
    ata_backend_t *b = (ata_backend_t *)dev->priv;
    return ata_read_sectors(b->dev, (uint32_t)lba, count, buf);
}

static int ata_backend_write(block_device_t *dev, uint64_t lba, uint32_t count, const void *buf) {
    ata_backend_t *b = (ata_backend_t *)dev->priv;
    return ata_write_sectors(b->dev, (uint32_t)lba, count, buf);
}

void blkdev_register_ata_disks(void) {
    for (int i = 0; i < 4; i++) {
        ata_device_t *ad = ata_get_device(i);
        if (!ad || !ad->present || ad->is_atapi) continue;
        ata_backend_t *b = (ata_backend_t *)kmalloc(sizeof(ata_backend_t));
        if (!b) continue;
        b->dev = ad;
        char name[BLKDEV_NAME_MAX];
        ksprintf(name, sizeof(name), "sd%c", 'a' + i);
        block_device_t *d = blkdev_register(name, ad->sectors, b,
                                            ata_backend_read, ata_backend_write, NULL);
        if (d) blkdev_scan_partitions(d);
    }
}

/* ---- partition scanning ---- */

static void register_mbr_name(char *out, size_t n, const char *disk, int part) {
    ksprintf(out, n, "%s%d", disk, part);
}

static void scan_mbr(block_device_t *disk) {
    uint8_t mbr[BLKDEV_SECTOR_SIZE];
    if (blkdev_read(disk, 0, 1, mbr) != 0) return;
    if (mbr[510] != 0x55 || mbr[511] != 0xAA) return;

    /* Extended partition chain: EBR holds a 2-entry table where entry 0
     * describes the volume (relative to the EBR) and entry 1 the next EBR
     * (relative to the extended partition's base). */
    for (int i = 0; i < 4; i++) {
        uint8_t *e = mbr + 446 + i * 16;
        uint8_t type = e[4];
        uint32_t start = (uint32_t)e[8] | ((uint32_t)e[9] << 8) | ((uint32_t)e[10] << 16) | ((uint32_t)e[11] << 24);
        uint32_t count = (uint32_t)e[12] | ((uint32_t)e[13] << 8) | ((uint32_t)e[14] << 16) | ((uint32_t)e[15] << 24);
        if (type == 0 || count == 0) continue;
        if (type == 0x05 || type == 0x0F || type == 0x85) {
            uint64_t ext_base = start;
            uint64_t ebr = start;
            int guard = 0;
            int logical = 4;
            while (ebr && guard++ < 64) {
                uint8_t eb[BLKDEV_SECTOR_SIZE];
                if (blkdev_read(disk, ebr, 1, eb) != 0) break;
                if (eb[510] != 0x55 || eb[511] != 0xAA) break;
                uint8_t *v = eb + 446;
                uint8_t vt = v[4];
                uint32_t vstart = (uint32_t)v[8] | ((uint32_t)v[9] << 8) | ((uint32_t)v[10] << 16) | ((uint32_t)v[11] << 24);
                uint32_t vcount = (uint32_t)v[12] | ((uint32_t)v[13] << 8) | ((uint32_t)v[14] << 16) | ((uint32_t)v[15] << 24);
                if (vt && vcount) {
                    char name[BLKDEV_NAME_MAX];
                    register_mbr_name(name, sizeof(name), disk->name, ++logical);
                    blkdev_register_partition(disk, name, ebr + vstart, vcount, false);
                }
                uint8_t *n = eb + 462;
                uint8_t nt = n[4];
                uint32_t nstart = (uint32_t)n[8] | ((uint32_t)n[9] << 8) | ((uint32_t)n[10] << 16) | ((uint32_t)n[11] << 24);
                if (!nt || !nstart) break;
                ebr = ext_base + nstart;
            }
            continue;
        }
        char name[BLKDEV_NAME_MAX];
        register_mbr_name(name, sizeof(name), disk->name, i + 1);
        blkdev_register_partition(disk, name, start, count, type == 0x0B || type == 0x0C);
    }
}

static block_device_t *scan_disk = NULL;

static int disk_read_fn(uint64_t lba, uint32_t count, void *buf) {
    if (!scan_disk) return -1;
    return blkdev_read(scan_disk, lba, count, buf);
}

static void scan_gpt(block_device_t *disk) {
    scan_disk = disk;
    gpt_detect(disk_read_fn);
    scan_disk = NULL;
    int n = gpt_get_partition_count();
    for (int i = 0; i < n; i++) {
        partition_info_t *p = gpt_get_partition(i);
        if (!p || !p->valid) continue;
        char name[BLKDEV_NAME_MAX];
        ksprintf(name, sizeof(name), "%sp%d", disk->name, i + 1);
        blkdev_register_partition(disk, name, p->start_lba, p->size_sectors, false);
    }
}

int blkdev_scan_partitions(block_device_t *disk) {
    if (!disk || disk->whole) return -1;
    uint8_t mbr[BLKDEV_SECTOR_SIZE];
    if (blkdev_read(disk, 0, 1, mbr) != 0) return -1;
    if (mbr[510] == 0x55 && mbr[511] == 0xAA && mbr[450] == 0xEE) {
        scan_gpt(disk);
        return 0;
    }
    scan_mbr(disk);
    return 0;
}

const char *blkdev_partition_type_name(const uint8_t type_guid[16]) {
    if (memcmp(type_guid, BLKDEV_GUID_EFI_SYSTEM, 16) == 0) return "efi-system";
    if (memcmp(type_guid, BLKDEV_GUID_LINUX_SWAP, 16) == 0) return "swap";
    if (memcmp(type_guid, BLKDEV_GUID_LINUX_DATA, 16) == 0) return "linux-data";
    if (memcmp(type_guid, BLKDEV_GUID_MS_BASIC_DATA, 16) == 0) return "basic-data";
    return "unknown";
}

#define BLK_SCHED_MAX 32U
static blk_io_req_t io_sched_q[BLK_SCHED_MAX];
static uint32_t io_sched_len = 0;

int blkdev_sched_submit(const blk_io_req_t *req) {
    if (!req || !req->dev || !req->buf || req->count == 0) return -1;
    uint64_t flags = spin_lock_irqsave(&blkdev_lock);
    if (io_sched_len >= BLK_SCHED_MAX) {
        spin_unlock_irqrestore(&blkdev_lock, flags);
        return -1;
    }
    /* Insert sorted by ascending LBA (elevator/C-SCAN order) */
    uint32_t pos = io_sched_len;
    while (pos > 0 && io_sched_q[pos - 1U].lba > req->lba) {
        io_sched_q[pos] = io_sched_q[pos - 1U];
        pos--;
    }
    io_sched_q[pos] = *req;
    io_sched_len++;
    spin_unlock_irqrestore(&blkdev_lock, flags);
    return 0;
}

int blkdev_sched_dispatch_all(void) {
    int errs = 0;
    for (;;) {
        uint64_t flags = spin_lock_irqsave(&blkdev_lock);
        if (io_sched_len == 0) {
            spin_unlock_irqrestore(&blkdev_lock, flags);
            break;
        }
        blk_io_req_t req = io_sched_q[0];
        for (uint32_t i = 1; i < io_sched_len; i++) {
            io_sched_q[i - 1U] = io_sched_q[i];
        }
        io_sched_len--;
        spin_unlock_irqrestore(&blkdev_lock, flags);

        int rc = req.is_write
            ? blkdev_write(req.dev, req.lba, req.count, req.buf)
            : blkdev_read(req.dev, req.lba, req.count, req.buf);
        if (rc != 0) errs++;
    }
    return errs ? -1 : 0;
}