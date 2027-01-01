#ifndef SNAPSHOT_H
#define SNAPSHOT_H

#include "../include/types.h"
#include "../include/blkdev.h"

#define SNAPSHOT_MAX       8
#define SNAPSHOT_MAX_DELTAS 64
#define SNAPSHOT_BLK_SIZE  512U

typedef struct snap_delta {
    uint8_t  used;
    uint64_t lba;
    uint8_t  data[SNAPSHOT_BLK_SIZE];
} snap_delta_t;

typedef struct cow_snapshot {
    uint8_t         used;
    uint8_t         read_only;
    char            name[24];
    block_device_t *base;
    int             parent_id;
    uint32_t        delta_count;
    snap_delta_t    deltas[SNAPSHOT_MAX_DELTAS];
} cow_snapshot_t;

void snapshot_init(void);
int  snapshot_create(const char *name, block_device_t *base, int parent_id, int read_only);
int  snapshot_read(int snap_id, uint64_t lba, void *buf);
int  snapshot_write(int snap_id, uint64_t lba, const void *buf);
int  snapshot_rollback(int snap_id);
int  snapshot_delete(int snap_id);
const cow_snapshot_t *snapshot_get(int snap_id);

#endif
