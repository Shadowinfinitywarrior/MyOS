#ifndef EXTRA_FS_H
#define EXTRA_FS_H

#include "../include/types.h"
#include "../include/blkdev.h"

/* NTFS */
typedef struct ntfs_vol {
    block_device_t *dev;
    uint16_t bytes_per_sec;
    uint8_t  sec_per_clus;
    uint64_t mft_lcn;
    uint32_t mft_record_size;
    uint8_t  valid;
} ntfs_vol_t;

int ntfs_mount_vol(block_device_t *dev, ntfs_vol_t *vol);
int ntfs_apply_fixup(uint8_t *record, size_t rec_size);
int ntfs_read_resident_data(const uint8_t *mft_rec, size_t rec_size,
                            void *out, size_t max_len, size_t *bytes_read);

/* ext4 */
#define EXT4_EXTENT_MAGIC 0xF30AU

typedef struct ext4_extent_hdr {
    uint16_t eh_magic;
    uint16_t eh_entries;
    uint16_t eh_max;
    uint16_t eh_depth;
    uint32_t eh_generation;
} PACKED ext4_extent_hdr_t;

typedef struct ext4_extent {
    uint32_t ee_block;
    uint16_t ee_len;
    uint16_t ee_start_hi;
    uint32_t ee_start_lo;
} PACKED ext4_extent_t;

typedef struct ext4_vol {
    block_device_t *dev;
    uint32_t block_size;
    uint32_t inodes_count;
    uint64_t blocks_count;
    uint32_t feature_incompat;
    uint8_t  valid;
} ext4_vol_t;

int      ext4_mount_vol(block_device_t *dev, ext4_vol_t *vol);
uint64_t ext4_extent_lookup(const uint8_t *inode_block_buf, uint32_t logical_blk);
uint32_t ext4_crc32c(uint32_t crc, const void *buf, size_t len);

/* ISO9660 */
typedef struct iso9660_vol {
    block_device_t *dev;
    uint32_t root_extent_lba;
    uint32_t root_size;
    uint16_t logical_block_size;
    char     volume_id[33];
    uint8_t  valid;
} iso9660_vol_t;

int iso9660_mount_vol(block_device_t *dev, iso9660_vol_t *vol);
int iso9660_find_file(const iso9660_vol_t *vol, const char *name,
                      uint32_t *lba_out, uint32_t *size_out);

/* UDF */
typedef struct udf_vol {
    block_device_t *dev;
    uint32_t main_vds_lba;
    uint32_t main_vds_len;
    uint8_t  valid;
} udf_vol_t;

int udf_mount_vol(block_device_t *dev, udf_vol_t *vol);
int udf_parse_file_entry(const uint8_t *sec, uint64_t *info_len_out,
                         uint32_t *alloc_lba_out, uint32_t *alloc_len_out);

#endif
