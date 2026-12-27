#include "extra_fs.h"
#include "../lib/string.h"

static inline uint16_t r16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static inline uint32_t r32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline uint64_t r64(const uint8_t *p) {
    return (uint64_t)r32(p) | ((uint64_t)r32(p + 4) << 32);
}

/* --- NTFS --- */
int ntfs_mount_vol(block_device_t *dev, ntfs_vol_t *vol) {
    if (!dev || !dev->read || !vol) return -1;
    uint8_t bpb[512];
    if (dev->read(dev, 0, 1, bpb) != 0) return -1;
    if (memcmp(bpb + 3, "NTFS    ", 8) != 0) return -1;

    memset(vol, 0, sizeof(*vol));
    vol->dev = dev;
    vol->bytes_per_sec = r16(bpb + 11);
    vol->sec_per_clus = bpb[13];
    vol->mft_lcn = r64(bpb + 48);
    int8_t raw_mft = (int8_t)bpb[64];
    vol->mft_record_size = (raw_mft < 0) ? (1U << (uint32_t)(-raw_mft))
                                         : ((uint32_t)raw_mft * vol->sec_per_clus * vol->bytes_per_sec);
    vol->valid = 1;
    return 0;
}

int ntfs_apply_fixup(uint8_t *record, size_t rec_size) {
    if (!record || rec_size < 512) return -1;
    if (memcmp(record, "FILE", 4) != 0) return -1;
    uint16_t usa_off = r16(record + 4);
    uint16_t usa_cnt = r16(record + 6);
    if (usa_cnt < 2 || usa_off + usa_cnt * 2U > rec_size) return -1;

    uint16_t usn = r16(record + usa_off);
    for (uint16_t i = 1; i < usa_cnt; i++) {
        size_t sec_end = (size_t)i * 512U - 2U;
        if (sec_end + 2U > rec_size) break;
        if (r16(record + sec_end) != usn) return -1;
        record[sec_end]     = record[usa_off + i * 2U];
        record[sec_end + 1] = record[usa_off + i * 2U + 1];
    }
    return 0;
}

int ntfs_read_resident_data(const uint8_t *mft_rec, size_t rec_size,
                            void *out, size_t max_len, size_t *bytes_read) {
    if (!mft_rec || !out || rec_size < 48) return -1;
    uint16_t off = r16(mft_rec + 20);
    while ((size_t)off + 16U <= rec_size) {
        uint32_t attr_type = r32(mft_rec + off);
        if (attr_type == 0xFFFFFFFFU) break;
        uint32_t attr_len = r32(mft_rec + off + 4);
        if (attr_len < 16 || (size_t)off + attr_len > rec_size) break;
        if (attr_type == 0x80U && mft_rec[off + 8] == 0) { /* $DATA resident */
            uint32_t val_len = r32(mft_rec + off + 16);
            uint16_t val_off = r16(mft_rec + off + 20);
            if (off + val_off + val_len > rec_size) return -1;
            size_t cp = val_len < max_len ? val_len : max_len;
            memcpy(out, mft_rec + off + val_off, cp);
            if (bytes_read) *bytes_read = cp;
            return 0;
        }
        off = (uint16_t)(off + attr_len);
    }
    return -1;
}

/* --- ext4 --- */
int ext4_mount_vol(block_device_t *dev, ext4_vol_t *vol) {
    if (!dev || !dev->read || !vol) return -1;
    uint8_t sb[1024];
    if (dev->read(dev, 2, 1, sb) != 0) return -1;
    if (dev->read(dev, 3, 1, sb + 512) != 0) return -1;
    if (r16(sb + 56) != 0xEF53U) return -1;

    memset(vol, 0, sizeof(*vol));
    vol->dev = dev;
    vol->inodes_count = r32(sb + 0);
    uint32_t lo_blk = r32(sb + 4);
    uint32_t hi_blk = r32(sb + 336);
    vol->blocks_count = ((uint64_t)hi_blk << 32) | lo_blk;
    uint32_t log_bsz = r32(sb + 24);
    vol->block_size = 1024U << (log_bsz & 0x0FU);
    vol->feature_incompat = r32(sb + 96);
    vol->valid = 1;
    return 0;
}

uint64_t ext4_extent_lookup(const uint8_t *inode_block_buf, uint32_t logical_blk) {
    if (!inode_block_buf) return 0;
    const ext4_extent_hdr_t *hdr = (const ext4_extent_hdr_t *)inode_block_buf;
    if (hdr->eh_magic != EXT4_EXTENT_MAGIC || hdr->eh_depth != 0) return 0;
    const ext4_extent_t *exts = (const ext4_extent_t *)(inode_block_buf + sizeof(ext4_extent_hdr_t));
    for (uint16_t i = 0; i < hdr->eh_entries; i++) {
        uint32_t start = exts[i].ee_block;
        uint32_t len = exts[i].ee_len & 0x7FFFU;
        if (logical_blk >= start && logical_blk < start + len) {
            uint64_t pblk = ((uint64_t)exts[i].ee_start_hi << 32) | exts[i].ee_start_lo;
            return pblk + (logical_blk - start);
        }
    }
    return 0;
}

uint32_t ext4_crc32c(uint32_t crc, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    crc = ~crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ ((crc & 1U) ? 0x82F63B78U : 0U);
        }
    }
    return ~crc;
}

/* --- ISO9660 --- */
int iso9660_mount_vol(block_device_t *dev, iso9660_vol_t *vol) {
    if (!dev || !dev->read || !vol) return -1;
    uint8_t pvd[2048];
    /* Sector 16 in 2048-byte blocks = 512-byte LBA 64 */
    if (dev->read(dev, 64, 4, pvd) != 0) return -1;
    if (pvd[0] != 1 || memcmp(pvd + 1, "CD001", 5) != 0) return -1;

    memset(vol, 0, sizeof(*vol));
    vol->dev = dev;
    memcpy(vol->volume_id, pvd + 40, 32);
    vol->volume_id[32] = '\0';
    vol->logical_block_size = r16(pvd + 128);
    /* Root Directory Record at offset 156 */
    vol->root_extent_lba = r32(pvd + 156 + 2);
    vol->root_size = r32(pvd + 156 + 10);
    vol->valid = 1;
    return 0;
}

int iso9660_find_file(const iso9660_vol_t *vol, const char *name,
                      uint32_t *lba_out, uint32_t *size_out) {
    if (!vol || !vol->valid || !name) return -1;
    uint8_t dir[2048];
    uint64_t lba512 = (uint64_t)vol->root_extent_lba * 4ULL;
    if (vol->dev->read(vol->dev, lba512, 4, dir) != 0) return -1;
    size_t off = 0;
    size_t limit = vol->root_size < sizeof(dir) ? vol->root_size : sizeof(dir);
    while (off < limit) {
        uint8_t rec_len = dir[off];
        if (rec_len == 0) break;
        uint8_t id_len = dir[off + 32];
        if (off + 33 + id_len <= limit && id_len == strlen(name) &&
            memcmp(dir + off + 33, name, id_len) == 0) {
            if (lba_out) *lba_out = r32(dir + off + 2);
            if (size_out) *size_out = r32(dir + off + 10);
            return 0;
        }
        off += rec_len;
    }
    return -1;
}

/* --- UDF --- */
int udf_mount_vol(block_device_t *dev, udf_vol_t *vol) {
    if (!dev || !dev->read || !vol) return -1;
    uint8_t avdp[2048];
    /* Anchor Volume Descriptor Pointer at 2048-byte sector 256 = 512-byte LBA 1024 */
    if (dev->read(dev, 1024, 4, avdp) != 0) return -1;
    uint16_t tag_id = r16(avdp);
    if (tag_id != 2U) return -1;

    memset(vol, 0, sizeof(*vol));
    vol->dev = dev;
    vol->main_vds_len = r32(avdp + 16);
    vol->main_vds_lba = r32(avdp + 20);
    vol->valid = 1;
    return 0;
}

int udf_parse_file_entry(const uint8_t *sec, uint64_t *info_len_out,
                         uint32_t *alloc_lba_out, uint32_t *alloc_len_out) {
    if (!sec) return -1;
    uint16_t tag_id = r16(sec);
    if (tag_id != 261U) return -1; /* File Entry */
    if (info_len_out) *info_len_out = r64(sec + 56);
    uint32_t len_ea = r32(sec + 168);
    uint32_t len_ad = r32(sec + 172);
    size_t ad_off = 176U + len_ea;
    if (len_ad >= 8 && ad_off + 8 <= 2048) {
        if (alloc_len_out) *alloc_len_out = r32(sec + ad_off) & 0x3FFFFFFFU;
        if (alloc_lba_out) *alloc_lba_out = r32(sec + ad_off + 4);
    }
    return 0;
}
