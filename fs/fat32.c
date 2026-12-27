#include "fat32.h"
#include "../lib/string.h"

static inline uint16_t rd16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static inline uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline uint64_t rd64(const uint8_t *p) {
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

int fat32_mount_vol(block_device_t *dev, fat32_vol_t *vol) {
    if (!dev || !dev->read || !vol) return -1;
    uint8_t bpb[512];
    if (dev->read(dev, 0, 1, bpb) != 0) return -1;
    if (bpb[510] != 0x55 || bpb[511] != 0xAA) return -1;

    uint16_t bps = rd16(bpb + 11);
    uint8_t  spc = bpb[13];
    uint16_t rsvd = rd16(bpb + 14);
    uint8_t  nfats = bpb[16];
    uint16_t root_ents = rd16(bpb + 17);
    uint32_t fat_sz32 = rd32(bpb + 36);
    uint32_t tot_sec = rd16(bpb + 19) ? rd16(bpb + 19) : rd32(bpb + 32);
    if (bps != 512 || spc == 0 || root_ents != 0 || fat_sz32 == 0) return -1;

    memset(vol, 0, sizeof(*vol));
    vol->dev = dev;
    vol->bytes_per_sec = bps;
    vol->sec_per_clus = spc;
    vol->rsvd_secs = rsvd;
    vol->num_fats = nfats;
    vol->fat_size_secs = fat_sz32;
    vol->root_clus = rd32(bpb + 44);
    vol->first_data_sec = (uint32_t)rsvd + (uint32_t)nfats * fat_sz32;
    vol->total_clusters = (tot_sec - vol->first_data_sec) / spc;
    vol->valid = 1;
    return 0;
}

uint32_t fat32_next_cluster(const fat32_vol_t *vol, uint32_t clus) {
    if (!vol || !vol->valid || clus < 2) return FAT32_EOC;
    uint32_t fat_off = clus * 4U;
    uint32_t fat_sec = vol->rsvd_secs + (fat_off / 512U);
    uint32_t ent_off = fat_off % 512U;
    uint8_t sec[512];
    if (vol->dev->read(vol->dev, fat_sec, 1, sec) != 0) return FAT32_EOC;
    return rd32(sec + ent_off) & 0x0FFFFFFFU;
}

static uint32_t fat32_clus_to_sec(const fat32_vol_t *vol, uint32_t clus) {
    return vol->first_data_sec + (clus - 2U) * vol->sec_per_clus;
}

int fat32_find_file(const fat32_vol_t *vol, const char *name83,
                    uint32_t *first_clus_out, uint32_t *size_out) {
    if (!vol || !vol->valid || !name83) return -1;
    uint32_t clus = vol->root_clus;
    uint8_t sec[512];
    while (clus >= 2 && clus < FAT32_EOC) {
        uint32_t lba = fat32_clus_to_sec(vol, clus);
        for (uint8_t s = 0; s < vol->sec_per_clus; s++) {
            if (vol->dev->read(vol->dev, lba + s, 1, sec) != 0) return -1;
            for (int off = 0; off < 512; off += 32) {
                if (sec[off] == 0x00) return -1;
                if (sec[off] == 0xE5 || sec[off + 11] == 0x0F) continue;
                if (memcmp(sec + off, name83, 11) == 0) {
                    uint32_t hi = rd16(sec + off + 20);
                    uint32_t lo = rd16(sec + off + 26);
                    if (first_clus_out) *first_clus_out = (hi << 16) | lo;
                    if (size_out) *size_out = rd32(sec + off + 28);
                    return 0;
                }
            }
        }
        clus = fat32_next_cluster(vol, clus);
    }
    return -1;
}

int fat32_read_file(const fat32_vol_t *vol, const char *name83,
                    void *out_buf, size_t max_len, size_t *bytes_read) {
    uint32_t clus = 0, fsize = 0;
    if (fat32_find_file(vol, name83, &clus, &fsize) != 0) return -1;
    size_t to_read = fsize < max_len ? fsize : max_len;
    size_t done = 0;
    uint8_t sec[512];
    uint8_t *dst = (uint8_t *)out_buf;
    while (done < to_read && clus >= 2 && clus < FAT32_EOC) {
        uint32_t lba = fat32_clus_to_sec(vol, clus);
        for (uint8_t s = 0; s < vol->sec_per_clus && done < to_read; s++) {
            if (vol->dev->read(vol->dev, lba + s, 1, sec) != 0) return -1;
            size_t chunk = to_read - done;
            if (chunk > 512) chunk = 512;
            memcpy(dst + done, sec, chunk);
            done += chunk;
        }
        clus = fat32_next_cluster(vol, clus);
    }
    if (bytes_read) *bytes_read = done;
    return 0;
}

uint32_t exfat_boot_checksum(const uint8_t *sectors_11, size_t len) {
    uint32_t sum = 0;
    for (size_t i = 0; i < len; i++) {
        if (i == 106 || i == 107 || i == 112) continue;
        sum = ((sum & 1U) ? 0x80000000U : 0U) + (sum >> 1) + (uint32_t)sectors_11[i];
    }
    return sum;
}

int exfat_mount_vol(block_device_t *dev, exfat_vol_t *vol) {
    if (!dev || !dev->read || !vol) return -1;
    uint8_t vbr[512];
    if (dev->read(dev, 0, 1, vbr) != 0) return -1;
    if (memcmp(vbr + 3, "EXFAT   ", 8) != 0) return -1;
    if (vbr[510] != 0x55 || vbr[511] != 0xAA) return -1;

    memset(vol, 0, sizeof(*vol));
    vol->dev = dev;
    vol->bytes_per_sec = 1U << vbr[108];
    vol->sec_per_clus = 1U << vbr[109];
    vol->fat_offset = rd32(vbr + 80);
    vol->fat_len = rd32(vbr + 84);
    vol->cluster_heap_off = rd32(vbr + 88);
    vol->cluster_count = rd32(vbr + 92);
    vol->root_clus = rd32(vbr + 96);
    vol->valid = 1;
    return 0;
}

int exfat_find_file(const exfat_vol_t *vol, const char *name,
                    uint32_t *first_clus_out, uint64_t *size_out) {
    if (!vol || !vol->valid || !name) return -1;
    uint32_t lba = vol->cluster_heap_off + (vol->root_clus - 2U) * vol->sec_per_clus;
    uint8_t sec[512];
    uint32_t pending_clus = 0;
    uint64_t pending_size = 0;
    int have_stream = 0;

    for (uint32_t s = 0; s < vol->sec_per_clus; s++) {
        if (vol->dev->read(vol->dev, lba + s, 1, sec) != 0) return -1;
        for (int off = 0; off < 512; off += 32) {
            uint8_t etype = sec[off];
            if (etype == 0x00) return -1;
            if (etype == 0xC0) { /* Stream Extension */
                pending_size = rd64(sec + off + 8);
                pending_clus = rd32(sec + off + 20);
                have_stream = 1;
            } else if (etype == 0xC1 && have_stream) { /* File Name */
                char fname[16];
                int nlen = 0;
                for (int c = 0; c < 15; c++) {
                    uint16_t ch = rd16(sec + off + 2 + c * 2);
                    if (ch == 0) break;
                    fname[nlen++] = (char)(ch & 0x7FU);
                }
                fname[nlen] = '\0';
                if (strcmp(fname, name) == 0) {
                    if (first_clus_out) *first_clus_out = pending_clus;
                    if (size_out) *size_out = pending_size;
                    return 0;
                }
                have_stream = 0;
            }
        }
    }
    return -1;
}

int exfat_read_file(const exfat_vol_t *vol, const char *name,
                    void *out_buf, size_t max_len, size_t *bytes_read) {
    uint32_t clus = 0;
    uint64_t fsize = 0;
    if (exfat_find_file(vol, name, &clus, &fsize) != 0) return -1;
    size_t to_read = fsize < max_len ? (size_t)fsize : max_len;
    size_t done = 0;
    uint8_t sec[512];
    uint8_t *dst = (uint8_t *)out_buf;
    uint32_t lba = vol->cluster_heap_off + (clus - 2U) * vol->sec_per_clus;
    for (uint32_t s = 0; s < vol->sec_per_clus && done < to_read; s++) {
        if (vol->dev->read(vol->dev, lba + s, 1, sec) != 0) return -1;
        size_t chunk = to_read - done;
        if (chunk > 512) chunk = 512;
        memcpy(dst + done, sec, chunk);
        done += chunk;
    }
    if (bytes_read) *bytes_read = done;
    return 0;
}
