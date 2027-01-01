#ifndef BCACHE_H
#define BCACHE_H

#include "../include/types.h"
#include "../include/blkdev.h"

/*
 * Sector-granularity block cache (Checklist E3).
 *
 * Sits between the filesystems and the block-device layer: every 512-byte
 * sector read or written by a filesystem goes through bcache_read/write.
 * Clean blocks are served from memory; dirty blocks are written back lazily
 * when the dirty ratio crosses the high-water mark, on an explicit
 * bcache_sync() (fsync/sync/umount), or on device invalidation.
 */

#define BCACHE_BLOCK_SIZE 512
#define BCACHE_BLOCKS      768

typedef struct bcache_stats {
    uint32_t hits;
    uint32_t misses;
    uint32_t writebacks;
    uint32_t dirty;
    uint32_t used;
} bcache_stats_t;

void bcache_init(void);
bool bcache_active(void);

/* Read/write whole sectors (count * 512 bytes). lba is device-relative. */
int bcache_read(block_device_t *dev, uint64_t lba, uint32_t count, void *buf);
int bcache_write(block_device_t *dev, uint64_t lba, uint32_t count, const void *buf);

/* Write back all dirty blocks of `dev` (NULL = every device), then flush
 * the backend. Returns 0 on success. */
int bcache_sync(block_device_t *dev);

/* Sync + drop every cached block of `dev` (used before unmount). */
int bcache_invalidate(block_device_t *dev);

void bcache_get_stats(bcache_stats_t *out);

#endif