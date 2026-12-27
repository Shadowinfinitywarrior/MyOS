#ifndef FAT32_H
#define FAT32_H

#include "../include/types.h"
#include "../include/blkdev.h"

#define FAT32_EOC 0x0FFFFFF8U

typedef struct fat32_vol {
    block_device_t *dev;
    uint16_t bytes_per_sec;
    uint8_t  sec_per_clus;
    uint16_t rsvd_secs;
    uint8_t  num_fats;
    uint32_t fat_size_secs;
    uint32_t root_clus;
    uint32_t first_data_sec;
    uint32_t total_clusters;
    uint8_t  valid;
} fat32_vol_t;

typedef struct exfat_vol {
    block_device_t *dev;
    uint32_t bytes_per_sec;
    uint32_t sec_per_clus;
    uint32_t fat_offset;
    uint32_t fat_len;
    uint32_t cluster_heap_off;
    uint32_t cluster_count;
    uint32_t root_clus;
    uint8_t  valid;
} exfat_vol_t;

int      fat32_mount_vol(block_device_t *dev, fat32_vol_t *vol);
uint32_t fat32_next_cluster(const fat32_vol_t *vol, uint32_t clus);
int      fat32_find_file(const fat32_vol_t *vol, const char *name83,
                         uint32_t *first_clus_out, uint32_t *size_out);
int      fat32_read_file(const fat32_vol_t *vol, const char *name83,
                         void *out_buf, size_t max_len, size_t *bytes_read);

int      exfat_mount_vol(block_device_t *dev, exfat_vol_t *vol);
uint32_t exfat_boot_checksum(const uint8_t *sectors_11, size_t len);
int      exfat_find_file(const exfat_vol_t *vol, const char *name,
                         uint32_t *first_clus_out, uint64_t *size_out);
int      exfat_read_file(const exfat_vol_t *vol, const char *name,
                         void *out_buf, size_t max_len, size_t *bytes_read);

#endif
