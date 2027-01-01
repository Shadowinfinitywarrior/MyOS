#ifndef LVM_H
#define LVM_H

#include "../include/types.h"
#include "../include/blkdev.h"

#define LVM_MAX_PVS     8
#define LVM_MAX_VGS     4
#define LVM_MAX_LVS     16
#define LVM_MAX_EXTENTS 64

typedef struct lvm_pv {
    uint8_t         used;
    char            name[16];
    block_device_t *dev;
    uint32_t        pe_count;
    uint32_t        pe_free;
    uint32_t        vg_id;
} lvm_pv_t;

typedef struct lvm_lv_extent {
    uint32_t pv_id;
    uint32_t pv_pe_start;
    uint32_t pe_count;
} lvm_lv_extent_t;

typedef struct lvm_lv {
    uint8_t         used;
    char            name[16];
    uint32_t        vg_id;
    uint32_t        total_pes;
    uint32_t        ext_count;
    lvm_lv_extent_t extents[LVM_MAX_EXTENTS];
} lvm_lv_t;

typedef struct lvm_vg {
    uint8_t  used;
    char     name[16];
    uint32_t pe_sectors;
} lvm_vg_t;

void lvm_init(void);
int  lvm_pv_create(const char *name, block_device_t *dev, uint32_t pe_sectors);
int  lvm_vg_create(const char *name, uint32_t pe_sectors, int pv_id);
int  lvm_lv_create(int vg_id, const char *name, uint32_t pe_count);
int  lvm_lv_resize(int lv_id, uint32_t new_pe_count);
int  lvm_lv_read(int lv_id, uint64_t lba, uint32_t count, void *buf);
int  lvm_lv_write(int lv_id, uint64_t lba, uint32_t count, const void *buf);
const lvm_lv_t *lvm_get_lv(int lv_id);

#endif
