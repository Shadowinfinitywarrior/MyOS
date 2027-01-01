#include "fat16.h"
#include "bcache.h"
#include "../drivers/rtc.h"
#include "../kernel/heap.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../include/errno.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"
#pragma GCC diagnostic ignored "-Waddress-of-packed-member"

/* ============================ FAT on-disk structures ==================== */

typedef struct fat_bpb {
    uint8_t  jmp[3];
    char     oem_name[8];
    uint16_t bytes_per_sector;
    uint8_t  sectors_per_cluster;
    uint16_t reserved_sectors;
    uint8_t  num_fats;
    uint16_t root_entry_count;
    uint16_t total_sectors_16;
    uint8_t  media_type;
    uint16_t fat_size_16;
    uint16_t sectors_per_track;
    uint16_t num_heads;
    uint32_t hidden_sectors;
    uint32_t total_sectors_32;
    /* FAT32 extension (offsets 36-63) */
    uint32_t fat_size_32;
    uint16_t ext_flags;
    uint16_t fs_version;
    uint32_t root_cluster;
    uint16_t fs_info_sector;
    uint16_t backup_boot_sector;
    uint8_t  reserved[12];
    uint8_t  drive_number;
    uint8_t  reserved2;
    uint8_t  boot_sig;
    uint32_t volume_id;
    char     volume_label[11];
    char     fs_type[8];
} PACKED fat_bpb_t;

typedef struct fat_dir_entry {
    char     name[8];
    char     ext[3];
    uint8_t  attr;
    uint8_t  nt_reserved;
    uint8_t  create_time_tenths;
    uint16_t create_time;
    uint16_t create_date;
    uint16_t access_date;
    uint16_t first_cluster_hi;
    uint16_t modify_time;
    uint16_t modify_date;
    uint16_t first_cluster_lo;
    uint32_t file_size;
} PACKED fat_dir_entry_t;

typedef struct fat_lfn_entry {
    uint8_t  sequence;
    uint16_t name1[5];
    uint8_t  attr;
    uint8_t  type;
    uint8_t  checksum;
    uint16_t name2[6];
    uint16_t zero;
    uint16_t name3[2];
} PACKED fat_lfn_entry_t;

#define FAT_ATTR_READ_ONLY  0x01
#define FAT_ATTR_HIDDEN     0x02
#define FAT_ATTR_SYSTEM     0x04
#define FAT_ATTR_VOLUME_ID  0x08
#define FAT_ATTR_DIRECTORY  0x10
#define FAT_ATTR_ARCHIVE    0x20
#define FAT_ATTR_LFN        0x0F

#define FAT16_EOC           0xFFF8
#define FAT32_EOC           0x0FFFFFF8
#define FAT_BAD             0xFFF7

typedef struct fat_fs {
    block_device_t *dev;
    uint16_t bytes_per_sector;
    uint8_t  sectors_per_cluster;
    uint16_t reserved_sectors;
    uint8_t  num_fats;
    uint16_t fat_size;             /* sectors per FAT */
    uint16_t root_entry_count;
    uint32_t root_cluster;
    uint32_t fat_start;            /* LBA of FAT #1 */
    uint32_t root_dir_start;       /* FAT16 root directory LBA */
    uint32_t data_start;
    uint32_t total_clusters;
    bool     fat32;
} fat_fs_t;

/* ============================ mounted-instance helpers ================== */

static fat_fs_t *fat_of(vfs_node_t *node) {
    return (fat_fs_t *)node->private_data;
}

static int fat_rw_sectors(fat_fs_t *fs, uint32_t lba, uint32_t count, void *buf, bool write) {
    return write ? bcache_write(fs->dev, lba, count, buf)
                 : bcache_read(fs->dev, lba, count, buf);
}

static uint32_t fat_cluster_bytes(fat_fs_t *fs) {
    return (uint32_t)fs->sectors_per_cluster * fs->bytes_per_sector;
}

static int fat_rw_cluster(fat_fs_t *fs, uint32_t cluster, void *buf, bool write) {
    uint32_t lba = fs->data_start + (cluster - 2) * fs->sectors_per_cluster;
    return fat_rw_sectors(fs, lba, fs->sectors_per_cluster, buf, write);
}

/* FAT entry access; entries may straddle a sector boundary. */
static uint32_t fat_entry_offset(fat_fs_t *fs, uint32_t cluster) {
    uint32_t fat_offset = fs->fat32 ? cluster * 4 : cluster * 2;
    return fat_offset;
}

static int fat_read_entry(fat_fs_t *fs, uint32_t cluster, uint32_t *out) {
    uint32_t off = fat_entry_offset(fs, cluster);
    uint32_t sector = fs->fat_start + off / fs->bytes_per_sector;
    uint32_t boff = off % fs->bytes_per_sector;
    uint8_t sec[512];
    if (fat_rw_sectors(fs, sector, 1, sec, false) != 0) return -1;
    if (boff + 4 > fs->bytes_per_sector) {
        /* straddles the sector boundary: fetch the next sector too */
        uint8_t sec2[512];
        if (fat_rw_sectors(fs, sector + 1, 1, sec2, false) != 0) return -1;
        uint8_t raw[8];
        memcpy(raw, sec + boff, 512 - boff);
        memcpy(raw + (512 - boff), sec2, 8 - (512 - boff));
        *out = (uint32_t)raw[0] | ((uint32_t)raw[1] << 8) |
               ((uint32_t)raw[2] << 16) | ((uint32_t)raw[3] << 24);
        return 0;
    }
    uint32_t v = (uint32_t)sec[boff] | ((uint32_t)sec[boff + 1] << 8);
    if (fs->fat32) v |= (uint32_t)sec[boff + 2] << 16 | ((uint32_t)sec[boff + 3] << 24);
    *out = v;
    return 0;
}

static int fat_write_entry(fat_fs_t *fs, uint32_t cluster, uint32_t value) {
    if (fs->fat32) value &= 0x0FFFFFFF; else value &= 0xFFFF;
    uint32_t off = fat_entry_offset(fs, cluster);
    uint32_t sector = fs->fat_start + off / fs->bytes_per_sector;
    uint32_t boff = off % fs->bytes_per_sector;
    uint8_t sec[512];
    if (fat_rw_sectors(fs, sector, 1, sec, false) != 0) return -1;
    sec[boff] = (uint8_t)(value & 0xFF);
    sec[boff + 1] = (uint8_t)((value >> 8) & 0xFF);
    if (fs->fat32) {
        sec[boff + 2] = (uint8_t)((value >> 16) & 0xFF);
        sec[boff + 3] = (uint8_t)((value >> 24) & 0xFF);
    }
    int rc = fat_rw_sectors(fs, sector, 1, sec, true);
    if (rc != 0) return rc;
    /* mirror into every remaining FAT copy */
    for (uint8_t f = 1; f < fs->num_fats; f++) {
        uint32_t msector = sector + f * fs->fat_size;
        uint8_t msec[512];
        if (fat_rw_sectors(fs, msector, 1, msec, false) != 0) continue;
        msec[boff] = sec[boff];
        msec[boff + 1] = sec[boff + 1];
        if (fs->fat32) { msec[boff + 2] = sec[boff + 2]; msec[boff + 3] = sec[boff + 3]; }
        fat_rw_sectors(fs, msector, 1, msec, true);
    }
    return 0;
}

static uint32_t fat_eoc(fat_fs_t *fs) { return fs->fat32 ? FAT32_EOC : FAT16_EOC; }
static uint32_t fat_bad_cluster(fat_fs_t *fs) { return fs->fat32 ? FAT_BAD : FAT_BAD; }

/* ============================ time helpers (E13) ======================== */

/* days_from_civil: days since 1970-01-01 (Howard Hinnant's algorithm) */
static int64_t fat_days_from_civil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

static uint32_t fat_to_unix(uint16_t date, uint16_t time, uint8_t tenths) {
    unsigned day = date & 0x1F;
    unsigned month = (date >> 5) & 0x0F;
    unsigned year = 1980 + ((date >> 9) & 0x7F);
    unsigned hour = (time >> 11) & 0x1F;
    unsigned minute = (time >> 5) & 0x3F;
    unsigned second = (time & 0x1F) * 2 + tenths / 100;
    if (month < 1) month = 1;
    if (month > 12) month = 12;
    if (day < 1) day = 1;
    if (day > 31) day = 31;
    int64_t days = fat_days_from_civil((int)year, month, day);
    return (uint32_t)(days * 86400 + hour * 3600 + minute * 60 + second);
}

static void fat_pack_datetime(uint16_t *date, uint16_t *time, uint8_t *tenths) {
    datetime_t dt;
    rtc_get_time(&dt);
    unsigned year = dt.year >= 1980 ? dt.year : 1980;
    *date = (uint16_t)(((year - 1980) << 9) | (dt.month << 5) | dt.day);
    *time = (uint16_t)((dt.hour << 11) | (dt.minute << 5) | (dt.second / 2));
    *tenths = (uint8_t)((dt.second % 2) * 100);
}

/* ============================ directory access ========================== */

typedef struct {
    uint8_t *data;
    uint32_t size;
} fat_dir_buf_t;

static void fat_dir_free(fat_dir_buf_t *d) {
    if (d->data) kfree(d->data);
    d->data = NULL;
    d->size = 0;
}

/* Load a whole directory (cluster chain, or the fixed FAT16 root region). */
static int fat_dir_load(fat_fs_t *fs, uint32_t cluster, fat_dir_buf_t *out) {
    out->data = NULL;
    out->size = 0;
    if (cluster == 0) {
        if (fs->fat32) cluster = fs->root_cluster;
        else {
            uint32_t root_bytes = fs->root_entry_count * 32;
            uint32_t root_sectors = (root_bytes + fs->bytes_per_sector - 1) / fs->bytes_per_sector;
            uint8_t *buf = (uint8_t *)kmalloc(root_sectors * fs->bytes_per_sector);
            if (!buf) return -1;
            if (fat_rw_sectors(fs, fs->root_dir_start, root_sectors, buf, false) != 0) {
                kfree(buf);
                return -1;
            }
            out->data = buf;
            out->size = root_bytes;
            return 0;
        }
    }
    uint32_t cluster_bytes = fat_cluster_bytes(fs);
    uint32_t slack = 16;
    uint8_t *buf = (uint8_t *)kmalloc(cluster_bytes + slack * cluster_bytes);
    if (!buf) return -1;
    uint32_t total = 0;
    uint32_t chain = cluster;
    uint32_t eoc = fat_eoc(fs);
    for (int guard = 0; guard < 65536; guard++) {
        if (chain < 2 || chain >= eoc) break;
        if (total + cluster_bytes > cluster_bytes + slack * cluster_bytes) {
            uint8_t *bigger = (uint8_t *)kmalloc((size_t)(total + cluster_bytes + slack * cluster_bytes));
            if (!bigger) { kfree(buf); return -1; }
            memcpy(bigger, buf, total);
            kfree(buf);
            buf = bigger;
        }
        if (fat_rw_cluster(fs, chain, buf + total, false) != 0) { kfree(buf); return -1; }
        total += cluster_bytes;
        uint32_t next = 0;
        if (fat_read_entry(fs, chain, &next) != 0) { kfree(buf); return -1; }
        chain = next;
    }
    out->data = buf;
    out->size = total;
    return 0;
}

/* Assemble the pending LFN pieces (UTF-16LE) into an ASCII/Latin-1 name. */
static void fat_lfn_assemble(uint16_t *units, char *out, uint32_t out_size) {
    uint32_t j = 0;
    for (uint32_t i = 0; i < 13; i++) {
        uint16_t u = units[i];
        if (u == 0x0000 || u == 0xFFFF) break;
        if (j + 1 < out_size) out[j++] = (char)(u & 0xFF);
    }
    out[j] = '\0';
}

static void fat_lfn_collect(fat_lfn_entry_t *le, uint16_t *units) {
    uint8_t seq = le->sequence & 0x1F;
    if (seq < 1 || seq > 20) return;
    uint32_t base = (uint32_t)(seq - 1) * 13;
    for (int i = 0; i < 5; i++)  units[base + i] = le->name1[i];
    for (int i = 0; i < 6; i++)  units[base + 5 + i] = le->name2[i];
    for (int i = 0; i < 2; i++)  units[base + 11 + i] = le->name3[i];
}

static void fat_format_name(const fat_dir_entry_t *entry, char *out) {
    int j = 0;
    for (int i = 0; i < 8 && entry->name[i] != ' '; i++)
        out[j++] = (char)tolower((unsigned char)entry->name[i]);
    if (entry->ext[0] != ' ') {
        out[j++] = '.';
        for (int i = 0; i < 3 && entry->ext[i] != ' '; i++)
            out[j++] = (char)tolower((unsigned char)entry->ext[i]);
    }
    out[j] = '\0';
}

/* ============================ VFS node plumbing ======================== */

static int fat_file_read(vfs_node_t *node, uint64_t offset, uint32_t size, void *buf);
static int fat_file_write(vfs_node_t *node, uint64_t offset, uint32_t size, const void *buf);
static vfs_node_t *fat_dir_finddir(vfs_node_t *node, const char *name);
static vfs_node_t *fat_dir_readdir(vfs_node_t *node, uint32_t index);
static int fat_dir_mkdir(vfs_node_t *node, const char *name, uint32_t mode);
static int fat_dir_create(vfs_node_t *node, const char *name, uint32_t mode);
static int fat_dir_unlink(vfs_node_t *node, const char *name);
static int fat_truncate(vfs_node_t *node, uint64_t length);
static int fat_sync(vfs_node_t *node);
static int fat_node_readlink(vfs_node_t *node, char *buf, uint32_t size);
static int fat_node_symlink(vfs_node_t *dir, const char *name, const char *target);

static uint32_t fat_first_cluster(fat_dir_entry_t *e) {
    return ((uint32_t)e->first_cluster_hi << 16) | e->first_cluster_lo;
}

static void fat_fill_times(vfs_node_t *node, fat_dir_entry_t *e) {
    node->ctime = fat_to_unix(e->create_date, e->create_time, e->create_time_tenths);
    node->mtime = fat_to_unix(e->modify_date, e->modify_time, 0);
    node->atime = fat_to_unix(e->access_date, 0, 0);
}

static vfs_node_t *fat_build_node(fat_fs_t *fs, fat_dir_entry_t *e, const char *name,
                                   vfs_node_t *parent) {
    vfs_node_t *n = (vfs_node_t *)kzalloc(sizeof(vfs_node_t));
    if (!n) return NULL;
    strncpy(n->name, name, VFS_NAME_MAX - 1);
    n->private_data = fs;
    n->inode = fat_first_cluster(e);
    n->parent = parent;
    n->length = e->file_size;
    n->uid = 0;
    n->gid = 0;
    fat_fill_times(n, e);
    if (e->attr & FAT_ATTR_DIRECTORY) {
        n->flags = VFS_DIRECTORY;
        n->mode = S_IFDIR | 0755;
        n->finddir = fat_dir_finddir;
        n->readdir = fat_dir_readdir;
        n->mkdir = fat_dir_mkdir;
        n->create = fat_dir_create;
        n->unlink = fat_dir_unlink;
        n->symlink = fat_node_symlink;
        n->readlink = fat_node_readlink;
        if (n->inode == 0 && fs->fat32) n->inode = fs->root_cluster;
    } else {
        n->flags = VFS_FILE;
        uint32_t perm = (e->attr & FAT_ATTR_READ_ONLY) ? 0555 : 0644;
        n->mode = S_IFREG | perm;
        n->read = fat_file_read;
        n->write = fat_file_write;
        n->truncate = fat_truncate;
        n->readlink = fat_node_readlink;
    }
    n->sync = fat_sync;
    return n;
}

/* Look up `name` inside a directory; `slot_index` (optional) receives the
 * 32-byte slot of the matching short entry inside dir_buf. */
static vfs_node_t *fat_dir_lookup(vfs_node_t *node, const char *name, uint32_t *slot_index) {
    fat_fs_t *fs = fat_of(node);
    fat_dir_buf_t dir;
    uint32_t dir_cluster = (uint32_t)(uintptr_t)node->inode;
    if (fat_dir_load(fs, dir_cluster, &dir) != 0) return NULL;

    uint16_t lfn_units[20 * 13];
    memset(lfn_units, 0, sizeof(lfn_units));
    bool lfn_pending = false;
    char longname[VFS_NAME_MAX];
    vfs_node_t *found = NULL;

    for (uint32_t i = 0; i + 32 <= dir.size; i += 32) {
        fat_dir_entry_t *e = (fat_dir_entry_t *)(dir.data + i);
        if ((unsigned char)e->name[0] == 0x00) break;
        if ((unsigned char)e->name[0] == 0xE5) { lfn_pending = false; continue; }
        if ((e->attr & FAT_ATTR_LFN) == FAT_ATTR_LFN) {
            fat_lfn_collect((fat_lfn_entry_t *)e, lfn_units);
            lfn_pending = true;
            continue;
        }
        if (e->attr & FAT_ATTR_VOLUME_ID) { lfn_pending = false; continue; }

        char formatted[13];
        fat_format_name(e, formatted);
        bool match = (strcmp(formatted, name) == 0);
        if (!match && lfn_pending) {
            fat_lfn_assemble(lfn_units, longname, sizeof(longname));
            match = (longname[0] && strcmp(longname, name) == 0);
        }
        if (match) {
            found = fat_build_node(fs, e, lfn_pending && longname[0] ? longname : formatted, node);
            if (slot_index) *slot_index = i;
            break;
        }
        lfn_pending = false;
    }
    fat_dir_free(&dir);
    return found;
}

static vfs_node_t *fat_dir_finddir(vfs_node_t *node, const char *name) {
    return fat_dir_lookup(node, name, NULL);
}

static vfs_node_t *fat_dir_readdir(vfs_node_t *node, uint32_t index) {
    fat_fs_t *fs = fat_of(node);
    fat_dir_buf_t dir;
    uint32_t dir_cluster = (uint32_t)(uintptr_t)node->inode;
    if (fat_dir_load(fs, dir_cluster, &dir) != 0) return NULL;
    uint16_t lfn_units[20 * 13];
    memset(lfn_units, 0, sizeof(lfn_units));
    bool lfn_pending = false;
    char longname[VFS_NAME_MAX];
    uint32_t seen = 0;
    vfs_node_t *found = NULL;
    for (uint32_t i = 0; i + 32 <= dir.size; i += 32) {
        fat_dir_entry_t *e = (fat_dir_entry_t *)(dir.data + i);
        if ((unsigned char)e->name[0] == 0x00) break;
        if ((unsigned char)e->name[0] == 0xE5) { lfn_pending = false; continue; }
        if ((e->attr & FAT_ATTR_LFN) == FAT_ATTR_LFN) {
            fat_lfn_collect((fat_lfn_entry_t *)e, lfn_units);
            lfn_pending = true;
            continue;
        }
        if (e->attr & FAT_ATTR_VOLUME_ID) { lfn_pending = false; continue; }
        char formatted[13];
        fat_format_name(e, formatted);
        if (seen == index) {
            if (lfn_pending) fat_lfn_assemble(lfn_units, longname, sizeof(longname));
            found = fat_build_node(fs, e, lfn_pending && longname[0] ? longname : formatted, node);
            break;
        }
        seen++;
        lfn_pending = false;
    }
    fat_dir_free(&dir);
    return found;
}

/* ============================ data plane ================================ */

static int fat_zero_clusters(fat_fs_t *fs, uint32_t from, uint32_t count) {
    uint32_t cc = fat_cluster_bytes(fs);
    uint8_t *zero = (uint8_t *)kmalloc(cc);
    if (!zero) return -1;
    memset(zero, 0, cc);
    for (uint32_t i = 0; i < count; i++) {
        if (fat_rw_cluster(fs, from + i, zero, true) != 0) { kfree(zero); return -1; }
    }
    kfree(zero);
    return 0;
}

static int fat_chain_append(fat_fs_t *fs, uint32_t *first_ptr, uint32_t clusters) {
    if (clusters == 0) return 0;
    uint32_t eoc = fat_eoc(fs), bad = fat_bad_cluster(fs);
    /* Walk to the end of the existing chain. */
    uint32_t last = 0;
    if (*first_ptr >= 2) {
        uint32_t c = *first_ptr;
        last = c;
        for (int guard = 0; guard < 65536; guard++) {
            uint32_t next = 0;
            if (fat_read_entry(fs, c, &next) != 0) { return -1; }
            if (next >= eoc) break;
            if (next < 2 || next == bad) { return -1; }
            c = next;
            last = c;
        }
    }
    for (uint32_t k = 0; k < clusters; k++) {
        uint32_t alloc = 0;
        uint32_t hint = last ? last + 1 : 2;
        bool found = false;
        for (uint32_t c = hint; c < fs->total_clusters + 2 && !found; c++) {
            uint32_t v = 0;
            if (fat_read_entry(fs, c, &v) != 0) continue;
            if (v == 0) { alloc = c; found = true; }
        }
        if (!found) {
            for (uint32_t c = 2; c < hint && !found; c++) {
                uint32_t v = 0;
                if (fat_read_entry(fs, c, &v) != 0) continue;
                if (v == 0) { alloc = c; found = true; }
            }
        }
        if (!found) { return -1; }
        if (fat_write_entry(fs, alloc, eoc) != 0) { return -1; }
        if (*first_ptr < 2) *first_ptr = alloc;
        else if (fat_write_entry(fs, last, alloc) != 0) { return -1; }
        last = alloc;
    }

    return 0;
}

static int fat_chain_truncate(fat_fs_t *fs, uint32_t first, uint32_t keep) {
    if (first < 2 || keep == 0) return 0;
    uint32_t c = first;
    uint32_t eoc = fat_eoc(fs);
    for (uint32_t i = 1; i < keep; i++) {
        uint32_t next = 0;
        if (fat_read_entry(fs, c, &next) != 0) return -1;
        if (next >= eoc || next < 2) return 0;
        c = next;
    }
    uint32_t rest = 0;
    if (fat_read_entry(fs, c, &rest) != 0) return -1;
    if (fat_write_entry(fs, c, eoc) != 0) return -1;
    while (rest >= 2 && rest < eoc) {
        uint32_t next = 0;
        if (fat_read_entry(fs, rest, &next) != 0) return -1;
        fat_write_entry(fs, rest, 0);
        rest = next;
    }
    return 0;
}

static int fat_file_read(vfs_node_t *node, uint64_t offset, uint32_t size, void *buf) {
    fat_fs_t *fs = fat_of(node);
    if (offset >= node->length) return 0;
    uint64_t to_read = node->length - offset;
    if (to_read > size) to_read = size;
    uint8_t *out = (uint8_t *)buf;
    uint32_t cluster = (uint32_t)(uintptr_t)node->inode;
    uint32_t cluster_bytes = fat_cluster_bytes(fs);
    uint32_t cc = cluster_bytes;
    uint8_t *cb = (uint8_t *)kmalloc(cc);
    if (!cb) return -1;
    uint32_t skip = (uint32_t)(offset / cc);
    uint32_t intra = (uint32_t)(offset % cc);
    uint32_t eoc = fat_eoc(fs);
    for (uint32_t s = 0; s < skip && cluster >= 2 && cluster < eoc; s++) {
        uint32_t next = 0;
        if (fat_read_entry(fs, cluster, &next) != 0) { kfree(cb); return -1; }
        cluster = next;
    }
    uint64_t done = 0;
    while (done < to_read && cluster >= 2 && cluster < eoc) {
        if (intra >= cc) { intra = 0; continue; }
        if (fat_rw_cluster(fs, cluster, cb, false) != 0) { kfree(cb); return -1; }
        uint64_t n = cc - intra;
        if (n > to_read - done) n = to_read - done;
        memcpy(out + done, cb + intra, (size_t)n);
        done += n;
        intra = 0;
        uint32_t next = 0;
        if (fat_read_entry(fs, cluster, &next) != 0) { kfree(cb); return -1; }
        cluster = next;
    }
    kfree(cb);
    return (int)done;
}

/* Write a mutated directory buffer back to disk. */
static int fat_dir_flush(fat_fs_t *fs, vfs_node_t *dir_node, fat_dir_buf_t *dir) {
    uint32_t dir_cluster = (uint32_t)(uintptr_t)dir_node->inode;
    if (dir_cluster == 0 && !fs->fat32) {
        uint32_t root_bytes = fs->root_entry_count * 32;
        uint32_t root_sectors = (root_bytes + fs->bytes_per_sector - 1) / fs->bytes_per_sector;
        if (dir->size < root_bytes) return -1;
        return fat_rw_sectors(fs, fs->root_dir_start, root_sectors, dir->data, true);
    }
    uint32_t cluster_bytes = fat_cluster_bytes(fs);
    uint32_t cluster = dir_cluster;
    uint32_t done = 0;
    uint32_t eoc = fat_eoc(fs);
    for (int guard = 0; guard < 65536; guard++) {
        if (done >= dir->size) break;
        if (cluster < 2 || cluster >= eoc) return -1;
        uint32_t n = dir->size - done;
        if (n > cluster_bytes) n = cluster_bytes;
        if (fat_rw_cluster(fs, cluster, dir->data + done, true) != 0) return -1;
        done += n;
        uint32_t next = 0;
        if (fat_read_entry(fs, cluster, &next) != 0) return -1;
        cluster = next;
    }
    return 0;
}

__attribute__((unused)) static int fat_dir_set_cluster(fat_fs_t *fs, vfs_node_t *dir, uint32_t slot, uint32_t cluster) {
    fat_dir_buf_t db;
    if (fat_dir_load(fs, (uint32_t)(uintptr_t)dir->inode, &db) != 0) return -1;
    if (slot + 32 > db.size) { fat_dir_free(&db); return -1; }
    fat_dir_entry_t *e = (fat_dir_entry_t *)(db.data + slot);
    e->first_cluster_hi = (uint16_t)(cluster >> 16);
    e->first_cluster_lo = (uint16_t)(cluster & 0xFFFF);
    int rc = fat_dir_flush(fs, dir, &db);
    fat_dir_free(&db);
    return rc;
}

/* Persist size/first-cluster/timestamps back into this node's directory slot,
 * leaving the on-disk (possibly LFN) name bytes untouched. */
static int fat_node_touch(vfs_node_t *node) {
    fat_fs_t *fs = fat_of(node);
    if (!node->parent) return 0;
    uint32_t slot = 0;
    vfs_node_t *self = fat_dir_lookup(node->parent, node->name, &slot);
    if (!self) return -1;
    kfree(self);
    fat_dir_buf_t dir;
    if (fat_dir_load(fs, (uint32_t)(uintptr_t)node->parent->inode, &dir) != 0) return -1;
    if (slot + 32 > dir.size) { fat_dir_free(&dir); return -1; }
    fat_dir_entry_t *e = (fat_dir_entry_t *)(dir.data + slot);
    fat_pack_datetime(&e->modify_date, &e->modify_time, &e->create_time_tenths);
    e->access_date = e->modify_date;
    e->file_size = (uint32_t)node->length;
    e->first_cluster_hi = (uint16_t)(((uint32_t)(uintptr_t)node->inode) >> 16);
    e->first_cluster_lo = (uint16_t)(((uint32_t)(uintptr_t)node->inode) & 0xFFFF);
    int rc = fat_dir_flush(fs, node->parent, &dir);
    fat_dir_free(&dir);
    return rc;
}

static int fat_file_write(vfs_node_t *node, uint64_t offset, uint32_t size, const void *buf) {
    fat_fs_t *fs = fat_of(node);
    if ((node->mode & S_IWUSR) == 0) return -EACCES;
    uint32_t cluster_bytes = fat_cluster_bytes(fs);
    uint64_t end = offset + size;
    if (end > node->length) {
        uint64_t have = (node->length + cluster_bytes - 1) / cluster_bytes;
        uint64_t want = (end + cluster_bytes - 1) / cluster_bytes;
        uint32_t first = (uint32_t)(uintptr_t)node->inode;
        if (fat_chain_append(fs, &first, (uint32_t)(want - have)) != 0) return -1;
        node->inode = first;
    }
    uint32_t cluster = (uint32_t)(uintptr_t)node->inode;
    uint32_t skip = (uint32_t)(offset / cluster_bytes);
    uint32_t intra = (uint32_t)(offset % cluster_bytes);
    uint32_t eoc = fat_eoc(fs);
    uint8_t *cb = (uint8_t *)kmalloc(cluster_bytes);
    if (!cb) return -1;
    for (uint32_t s = 0; s < skip && cluster >= 2 && cluster < eoc; s++) {
        uint32_t next = 0;
        if (fat_read_entry(fs, cluster, &next) != 0) { kfree(cb); return -1; }
        cluster = next;
    }
    uint64_t done = 0;
    while (done < size && cluster >= 2 && cluster < eoc) {
        bool whole = (intra == 0 && size - done >= cluster_bytes);
        if (!whole && fat_rw_cluster(fs, cluster, cb, false) != 0) { kfree(cb); return -1; }
        uint64_t n = cluster_bytes - intra;
        if (n > size - done) n = size - done;
        memcpy(cb + intra, (const uint8_t *)buf + done, (size_t)n);
        if (fat_rw_cluster(fs, cluster, cb, true) != 0) { kfree(cb); return -1; }
        done += n;
        intra = 0;
        uint32_t next = 0;
        if (fat_read_entry(fs, cluster, &next) != 0) { kfree(cb); return -1; }
        cluster = next;
    }
    kfree(cb);
    if (end > node->length) node->length = end;
    fat_node_touch(node);
    return (int)done;
}

static int fat_truncate(vfs_node_t *node, uint64_t length) {
    fat_fs_t *fs = fat_of(node);
    uint32_t cluster_bytes = fat_cluster_bytes(fs);
    uint64_t keep = (length + cluster_bytes - 1) / cluster_bytes;
    uint64_t have = (node->length + cluster_bytes - 1) / cluster_bytes;
    uint32_t first = (uint32_t)(uintptr_t)node->inode;
    if (keep < have) {
        if (keep == 0) {
            uint32_t c = first, eoc = fat_eoc(fs);
            while (c >= 2 && c < eoc) {
                uint32_t next = 0;
                if (fat_read_entry(fs, c, &next) != 0) return -1;
                fat_write_entry(fs, c, 0);
                c = next;
            }
            node->inode = 0;
        } else {
            fat_chain_truncate(fs, first, (uint32_t)keep);
        }
    } else if (keep > have) {
        if (fat_chain_append(fs, &first, (uint32_t)(keep - have)) != 0) return -1;
        node->inode = first;
    }
    node->length = length;
    fat_node_touch(node);
    return 0;
}

static int fat_sync(vfs_node_t *node) {
    (void)node;
    return bcache_sync(NULL);
}

static int fat_node_readlink(vfs_node_t *node, char *buf, uint32_t size) {
    if ((node->mode & S_IFMT) != S_IFLNK) return -EINVAL;
    if (node->length == 0 || node->length >= size) return -EINVAL;
    int n = fat_file_read(node, 0, (uint32_t)node->length, buf);
    if (n < 0) return n;
    buf[n] = '\0';
    return n;
}

/* Session symlink: a regular file holding the target path, tagged S_IFLNK
 * in the live node (FAT has no on-disk symlink type). */
static int fat_node_symlink(vfs_node_t *dir, const char *name, const char *target) {
    if (fat_dir_create(dir, name, S_IFREG | 0777) != 0) return -1;
    vfs_node_t *node = fat_dir_finddir(dir, name);
    if (!node) return -1;
    uint32_t len = 0;
    while (target[len]) len++;
    if (fat_file_write(node, 0, len, target) < 0) return -1;
    node->mode = S_IFLNK | 0777;
    node->length = len;
    fat_node_touch(node);
    return 0;
}

/* ============================ directory mutation ======================= */

static bool fat_name_is_8x3(const char *name) {
    uint32_t n = 0, dot = 0;
    while (name[n]) {
        char c = name[n];
        if (c == '.') { dot++; if (dot > 1) return false; }
        n++;
    }
    return n <= 12;
}

static char fat_upper(char c) {
    if (c >= 'a' && c <= 'z') return (char)(c - 'a' + 'A');
    return c;
}

static void fat_make_83(const char *name, char out[11]) {
    memset(out, ' ', 11);
    uint32_t i = 0, j = 0;
    while (name[i] && name[i] != '.' && j < 8) {
        out[j++] = fat_upper(name[i]);
        i++;
    }
    const char *dot = strchr(name, '.');
    if (dot) {
        dot++;
        uint32_t k = 0;
        while (dot[k] && k < 3) {
            out[8 + k] = fat_upper(dot[k]);
            k++;
        }
    }
}

/* Helper to fill a fat_dir_entry's name and ext fields from an 8.3 name */
static void fat_fill_name_ext(const char *name, fat_dir_entry_t *entry) {
    char tmp[11];
    fat_make_83(name, tmp);
    memcpy(entry->name, tmp, 8);
    memcpy(entry->ext, tmp + 8, 3);
}

/* Find a free 32-byte slot (0xE5 = deleted, 0x00 = never used). Extends the
 * directory by one zeroed cluster when full (for FAT32/clustered dirs).
 * For FAT16 root directory, returns -ENOSPC if full. */
static int fat_dir_find_free_slot(fat_fs_t *fs, uint32_t dir_cluster, fat_dir_buf_t *dir,
                                  uint32_t *slot) {
    for (int attempt = 0; attempt < 2; attempt++) {
        if (fat_dir_load(fs, dir_cluster, dir) != 0) return -1;
        for (uint32_t i = 0; i + 32 <= dir->size; i += 32) {
            fat_dir_entry_t *e = (fat_dir_entry_t *)(dir->data + i);
            if ((unsigned char)e->name[0] == 0x00 || (unsigned char)e->name[0] == 0xE5) {
                *slot = i;
                return 0;
            }
        }
        if (dir_cluster == 0 && !fs->fat32) {
            /* FAT16 root directory is fixed-size and full */
            fat_dir_free(dir);
            return -ENOSPC;
        }
        uint32_t first = dir_cluster;
        if (fat_chain_append(fs, &first, 1) != 0) { fat_dir_free(dir); return -1; }
        uint32_t last = first, eoc = fat_eoc(fs), next = 0;
        for (int guard = 0; guard < 65536; guard++) {
            if (fat_read_entry(fs, last, &next) != 0) break;
            if (next >= eoc || next < 2) break;
            last = next;
        }
        fat_zero_clusters(fs, last, 1);
        fat_dir_free(dir);
        dir_cluster = first;
    }
    return -1;
}

static int fat_dir_create(vfs_node_t *node, const char *name, uint32_t mode) {
    fat_fs_t *fs = fat_of(node);
    if (strlen(name) == 0 || strlen(name) >= 13) return -EINVAL;
    if (fat_dir_finddir(node, name)) return -EEXIST;
    if (!fat_name_is_8x3(name) && strlen(name) > 12) return -EINVAL;
    fat_dir_buf_t dir;
    uint32_t slot = 0;
    if (fat_dir_find_free_slot(fs, (uint32_t)(uintptr_t)node->inode, &dir, &slot) != 0) return -1;
    fat_dir_entry_t e;
    memset(&e, 0, sizeof(e));
    fat_fill_name_ext(name, &e);
    e.attr = (mode & S_IWUSR) ? FAT_ATTR_ARCHIVE : (FAT_ATTR_ARCHIVE | FAT_ATTR_READ_ONLY);
    fat_pack_datetime(&e.create_date, &e.create_time, &e.create_time_tenths);
    e.modify_date = e.create_date;
    e.modify_time = e.create_time;
    e.access_date = e.create_date;
    e.file_size = 0;
    memcpy(dir.data + slot, &e, 32);
    int rc = fat_dir_flush(fs, node, &dir);
    fat_dir_free(&dir);
    return rc;
}

/* Helper: write dot/.. entries to a new directory cluster */
static int fat_write_dot_entries(fat_fs_t *fs, uint32_t cluster, uint32_t parent_cluster) {
    uint32_t cc = fat_cluster_bytes(fs);
    uint8_t *cb = (uint8_t *)kmalloc(cc);
    if (!cb) return -1;
    memset(cb, 0, cc);
    fat_dir_entry_t *dot = (fat_dir_entry_t *)cb;
    memcpy(dot->name, ".          ", 11);
    dot->attr = FAT_ATTR_DIRECTORY;
    fat_pack_datetime(&dot->create_date, &dot->create_time, &dot->create_time_tenths);
    dot->modify_date = dot->create_date; dot->modify_time = dot->create_time;
    dot->first_cluster_hi = (uint16_t)(cluster >> 16);
    dot->first_cluster_lo = (uint16_t)(cluster & 0xFFFF);
    fat_dir_entry_t *dotdot = (fat_dir_entry_t *)(cb + 32);
    memcpy(dotdot->name, "..         ", 11);
    dotdot->attr = FAT_ATTR_DIRECTORY;
    fat_pack_datetime(&dotdot->create_date, &dotdot->create_time, &dotdot->create_time_tenths);
    dotdot->modify_date = dotdot->create_date; dotdot->modify_time = dotdot->create_time;
    dotdot->first_cluster_hi = (uint16_t)(parent_cluster >> 16);
    dotdot->first_cluster_lo = (uint16_t)(parent_cluster & 0xFFFF);
    int rc = fat_rw_cluster(fs, cluster, cb, true);
    kfree(cb);
    return rc;
}

static int fat_dir_mkdir(vfs_node_t *parent, const char *name, uint32_t mode) {
    (void)mode;
    fat_fs_t *fs = fat_of(parent);
    if (strlen(name) == 0 || strlen(name) >= 13) return -EINVAL;
    if (fat_dir_finddir(parent, name)) return -EEXIST;

    uint32_t dir_cluster = (uint32_t)(uintptr_t)parent->inode;

    /* Find a free 32-byte slot in the parent. For the fixed FAT16 root
     * region (dir_cluster == 0) this scans the root sectors and only fails
     * with -ENOSPC when the root really is full; clustered directories grow
     * by one zeroed cluster when their chain runs out. */
    fat_dir_buf_t dir;
    uint32_t slot = 0;
    int fr = fat_dir_find_free_slot(fs, dir_cluster, &dir, &slot);
    if (fr != 0) return fr;

    /* Allocate and zero one cluster for the new directory. */
    uint32_t cluster = 0;
    if (fat_chain_append(fs, &cluster, 1) != 0) { fat_dir_free(&dir); return -1; }
    if (fat_zero_clusters(fs, cluster, 1) != 0) { fat_dir_free(&dir); return -1; }

    /* Build the directory entry and point it at the new cluster. The previous
     * version left first_cluster_hi/lo at 0, so even a "successful" mkdir
     * produced an entry that pointed at nothing. */
    fat_dir_entry_t de;
    memset(&de, 0, sizeof(de));
    fat_fill_name_ext(name, &de);
    de.attr = FAT_ATTR_DIRECTORY;
    fat_pack_datetime(&de.create_date, &de.create_time, &de.create_time_tenths);
    de.modify_date = de.create_date;
    de.modify_time = de.create_time;
    de.access_date = de.create_date;
    de.first_cluster_hi = (uint16_t)(cluster >> 16);
    de.first_cluster_lo = (uint16_t)(cluster & 0xFFFF);
    de.file_size = 0;
    memcpy(dir.data + slot, &de, 32);

    /* Persist the mutated parent directory: the fixed root-sector region for
     * the FAT16 root, the cluster chain otherwise. The previous version
     * memcpy'd the entry into the buffer but never wrote it back for the
     * clustered case, so the entry only lived in RAM. */
    int rc = fat_dir_flush(fs, parent, &dir);
    fat_dir_free(&dir);
    if (rc != 0) return rc;

    /* "." -> new cluster, ".." -> parent (0 == FAT16 root). */
    return fat_write_dot_entries(fs, cluster, dir_cluster);
}

static int fat_dir_unlink(vfs_node_t *node, const char *name) {
    fat_fs_t *fs = fat_of(node);
    uint32_t slot = 0;
    vfs_node_t *self = fat_dir_lookup(node, name, &slot);
    if (!self) return -ENOENT;
    if (self->flags & VFS_DIRECTORY) { kfree(self); return -EPERM; }
    uint32_t cluster = (uint32_t)(uintptr_t)self->inode;
    uint32_t eoc = fat_eoc(fs);
    while (cluster >= 2 && cluster < eoc) {
        uint32_t next = 0;
        if (fat_read_entry(fs, cluster, &next) != 0) break;
        fat_write_entry(fs, cluster, 0);
        cluster = next;
    }
    fat_dir_buf_t dir;
    if (fat_dir_load(fs, (uint32_t)(uintptr_t)node->inode, &dir) == 0) {
        fat_dir_entry_t *e = (fat_dir_entry_t *)(dir.data + slot);
        e->name[0] = (char)0xE5;
        fat_dir_flush(fs, node, &dir);
        fat_dir_free(&dir);
    }
    kfree(self);
    return 0;
}

/* ============================ mount / probe ============================= */

static vfs_node_t *fat_mount_internal(block_device_t *dev, fat_fs_t *fs) {
    (void)dev;
    vfs_node_t *root = (vfs_node_t *)kzalloc(sizeof(vfs_node_t));
    if (!root) { kfree(fs); return NULL; }
    strcpy(root->name, "fat");
    root->flags = VFS_DIRECTORY;
    root->mode = S_IFDIR | 0755;
    root->private_data = fs;
    root->inode = 0;
    if (fs->fat32) root->inode = fs->root_cluster;
    root->finddir = fat_dir_finddir;
    root->readdir = fat_dir_readdir;
    root->mkdir = fat_dir_mkdir;
    root->create = fat_dir_create;
    root->unlink = fat_dir_unlink;
    root->symlink = fat_node_symlink;
    root->sync = fat_sync;
    return root;
}

vfs_node_t *fat_mount(block_device_t *dev) {
    if (!dev) return NULL;
    uint8_t sec[512];
    fat_bpb_t bpb;
    if (bcache_read(dev, 0, 1, sec) != 0) {
        kprintf("[FAT] failed to read boot sector\n");
        return NULL;
    }
    memcpy(&bpb, sec, sizeof(bpb));
    if (bpb.bytes_per_sector != 512) {
        kprintf("[FAT] unsupported sector size %u\n", bpb.bytes_per_sector);
        return NULL;
    }
    fat_fs_t *fs = (fat_fs_t *)kzalloc(sizeof(fat_fs_t));
    if (!fs) return NULL;
    fs->dev = dev;
    fs->bytes_per_sector = bpb.bytes_per_sector;
    fs->sectors_per_cluster = bpb.sectors_per_cluster;
    fs->reserved_sectors = bpb.reserved_sectors;
    fs->num_fats = bpb.num_fats ? bpb.num_fats : 1;
    fs->root_entry_count = bpb.root_entry_count;
    fs->fat32 = (bpb.fat_size_16 == 0);
    fs->fat_size = fs->fat32 ? (uint16_t)bpb.fat_size_32 : bpb.fat_size_16;
    fs->root_cluster = bpb.root_cluster;
    fs->fat_start = fs->reserved_sectors;
    fs->root_dir_start = fs->fat_start + (uint32_t)fs->num_fats * fs->fat_size;
    uint32_t root_dir_sectors = (fs->root_entry_count * 32 + 511) / 512;
    fs->data_start = fs->root_dir_start + root_dir_sectors;
    uint32_t total_sectors = bpb.total_sectors_16 ? bpb.total_sectors_16 : bpb.total_sectors_32;
    if (total_sectors == 0 || total_sectors > dev->total_sectors)
        total_sectors = (uint32_t)dev->total_sectors;
    fs->total_clusters = total_sectors > fs->data_start ?
                         (total_sectors - fs->data_start) / fs->sectors_per_cluster : 0;
    if (fs->total_clusters == 0 || fs->sectors_per_cluster == 0) {
        kprintf("[FAT] invalid BPB geometry\n");
        kfree(fs);
        return NULL;
    }
    kprintf("[FAT] mounted %s: %u clusters, %u bytes/cluster\n",
            fs->fat32 ? "fat32" : "fat16", fs->total_clusters, fat_cluster_bytes(fs));
    return fat_mount_internal(dev, fs);
}

const char *fat_probe(block_device_t *dev) {
    uint8_t sec[512];
    fat_bpb_t bpb;
    if (bcache_read(dev, 0, 1, sec) != 0) return NULL;
    memcpy(&bpb, sec, sizeof(bpb));
    if (bpb.bytes_per_sector != 512) return NULL;
    if (bpb.sectors_per_cluster == 0 ||
        (bpb.sectors_per_cluster & (bpb.sectors_per_cluster - 1)) != 0) return NULL;
    if (bpb.num_fats == 0 || bpb.num_fats > 4) return NULL;
    if (bpb.media_type < 0xF0) return NULL;
    uint16_t root_entries = bpb.root_entry_count;
    uint16_t fat_size16 = bpb.fat_size_16;
    if (root_entries != 0) {
        if ((root_entries * 32) % 512 != 0) return NULL;
        if (fat_size16 == 0) return NULL;
        uint32_t clusters = (uint32_t)(bpb.total_sectors_16 ? bpb.total_sectors_16
                                                            : bpb.total_sectors_32);
        if (clusters > 4084) return "fat16";
        return "fat12";
    }
    if (fat_size16 == 0 && bpb.fat_size_32 != 0) return "fat32";
    return NULL;
}