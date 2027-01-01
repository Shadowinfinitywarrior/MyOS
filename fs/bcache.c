#include "bcache.h"
#include "vfs.h"
#include "../kernel/heap.h"
#include "../include/spinlock.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

typedef struct bcache_block {
    block_device_t *dev;
    uint64_t lba;
    uint8_t data[BCACHE_BLOCK_SIZE];
    struct bcache_block *hnext;      /* hash chain */
    struct bcache_block *lprev;      /* LRU: lprev is more recent */
    struct bcache_block *lnext;
    volatile int busy;
    bool valid;                      /* data[] holds sector contents */
    bool dirty;
} bcache_block_t;

#define BCACHE_HASH_SIZE 512
#define BCACHE_HASH(dev, lba) ((((uint64_t)(uintptr_t)(dev)) * 0x9E3779B97F4A7C15ULL) \
                               ^ ((lba) * 0xFF51AFD7ED558CCDULL)) % BCACHE_HASH_SIZE

static bcache_block_t *pool = NULL;
static bcache_block_t *hash_tab[BCACHE_HASH_SIZE];
static bcache_block_t lru_head;      /* sentinel: lru_head.lnext = MRU */
static spinlock_t bcache_lock = SPINLOCK_INIT;
static bool active = false;
static uint32_t stat_hits, stat_misses, stat_writebacks;
static uint32_t dirty_count;

static uint32_t hash_fn(block_device_t *dev, uint64_t lba) {
    return (uint32_t)BCACHE_HASH(dev, lba);
}

static void bcache_release(bcache_block_t *b);

static void lru_unlink(bcache_block_t *b) {
    b->lprev->lnext = b->lnext;
    b->lnext->lprev = b->lprev;
}

static void lru_push_front(bcache_block_t *b) {
    b->lprev = &lru_head;
    b->lnext = lru_head.lnext;
    lru_head.lnext->lprev = b;
    lru_head.lnext = b;
}

static bcache_block_t *hash_find(block_device_t *dev, uint64_t lba) {
    for (bcache_block_t *b = hash_tab[hash_fn(dev, lba)]; b; b = b->hnext) {
        if (b->dev == dev && b->lba == lba && b->valid) return b;
    }
    return NULL;
}

static void hash_insert(bcache_block_t *b) {
    uint32_t h = hash_fn(b->dev, b->lba);
    b->hnext = hash_tab[h];
    hash_tab[h] = b;
}

static void hash_remove(bcache_block_t *b) {
    bcache_block_t **pp = &hash_tab[hash_fn(b->dev, b->lba)];
    while (*pp) {
        if (*pp == b) { *pp = b->hnext; b->hnext = NULL; return; }
        pp = &(*pp)->hnext;
    }
}

/* Write one block back. Caller must NOT hold bcache_lock. */
static int writeback_block(bcache_block_t *b) {
    return blkdev_write(b->dev, b->lba, 1, b->data);
}

/* Allocate a free block, evicting (and writing back) the LRU victim when the
 * pool is exhausted. Returns a busy, invalid block already unlinked from the
 * hash. Caller must NOT hold bcache_lock. */
static bcache_block_t *acquire_block(block_device_t *dev, uint64_t lba) {
    for (int guard = 0; guard < BCACHE_BLOCKS * 2; guard++) {
        uint64_t flags = spin_lock_irqsave(&bcache_lock);
        bcache_block_t *victim = lru_head.lprev;
        while (victim != &lru_head && victim->busy) {
            victim = victim->lprev;
        }
        if (victim != &lru_head) {
            bool was_dirty = victim->valid && victim->dirty;
            if (victim->valid) hash_remove(victim);
            victim->dev = dev;
            victim->lba = lba;
            victim->busy++;
            victim->valid = false;
            if (was_dirty && dirty_count) dirty_count--;
            victim->dirty = false;
            lru_unlink(victim);
            lru_push_front(victim);
            spin_unlock_irqrestore(&bcache_lock, flags);
            if (was_dirty) {
                if (writeback_block(victim) != 0) {
                    bcache_release(victim);
                    return NULL;
                }
                stat_writebacks++;
            }
            return victim;
        }
        spin_unlock_irqrestore(&bcache_lock, flags);
        /* Pool full: write back every dirty block, then retry. */
        if (bcache_sync(NULL) != 0) return NULL;
    }
    return NULL;
}

static void bcache_release(bcache_block_t *b);

/* Look up or fetch one sector. Returns a busy block; release with
 * bcache_release(). */
static bcache_block_t *bcache_fetch(block_device_t *dev, uint64_t lba, bool need_data) {
    for (;;) {
        uint64_t flags = spin_lock_irqsave(&bcache_lock);
        bcache_block_t *b = hash_find(dev, lba);
        if (b) {
            if (b->busy) {
                spin_unlock_irqrestore(&bcache_lock, flags);
                continue;               /* another CPU owns it: spin */
            }
            b->busy++;
            lru_unlink(b);
            lru_push_front(b);
            stat_hits++;
            spin_unlock_irqrestore(&bcache_lock, flags);
            return b;
        }
        stat_misses++;
        spin_unlock_irqrestore(&bcache_lock, flags);

        b = acquire_block(dev, lba);
        if (!b) return NULL;
        if (need_data) {
            if (blkdev_read(dev, lba, 1, b->data) != 0) {
                uint64_t f = spin_lock_irqsave(&bcache_lock);
                b->busy--;
                b->valid = false;
                spin_unlock_irqrestore(&bcache_lock, f);
                return NULL;
            }
        }
        uint64_t f = spin_lock_irqsave(&bcache_lock);
        b->valid = true;
        hash_insert(b);
        spin_unlock_irqrestore(&bcache_lock, f);
        return b;
    }
}

static void bcache_release(bcache_block_t *b) {
    uint64_t flags = spin_lock_irqsave(&bcache_lock);
    b->busy--;
    spin_unlock_irqrestore(&bcache_lock, flags);
}

void bcache_init(void) {
    spinlock_init(&bcache_lock);
    pool = (bcache_block_t *)kmalloc((size_t)BCACHE_BLOCKS * sizeof(bcache_block_t));
    if (!pool) {
        kprintf("[BCACHE] pool allocation failed (%u blocks): pass-through mode\n",
                BCACHE_BLOCKS);
        active = false;
        return;
    }
    memset(pool, 0, (size_t)BCACHE_BLOCKS * sizeof(bcache_block_t));
    memset(hash_tab, 0, sizeof(hash_tab));
    lru_head.lprev = &lru_head;
    lru_head.lnext = &lru_head;
    for (int i = 0; i < BCACHE_BLOCKS; i++) {
        pool[i].valid = false;
        pool[i].dirty = false;
        pool[i].busy = 0;
        lru_push_front(&pool[i]);       /* pool[0] ends up MRU; fine */
    }
    stat_hits = stat_misses = stat_writebacks = dirty_count = 0;
    active = true;
    kprintf("[BCACHE] %d-sector cache online (%u KiB)\n",
            BCACHE_BLOCKS, (unsigned)(BCACHE_BLOCKS * BCACHE_BLOCK_SIZE / 1024));
}

bool bcache_active(void) { return active; }

int bcache_read(block_device_t *dev, uint64_t lba, uint32_t count, void *buf) {
    if (!dev || !buf) return -1;
    if (!active) return blkdev_read(dev, lba, count, buf);
    uint8_t *out = (uint8_t *)buf;
    for (uint32_t i = 0; i < count; i++) {
        bcache_block_t *b = bcache_fetch(dev, lba + i, true);
        if (!b) return -1;
        memcpy(out + (uint64_t)i * BCACHE_BLOCK_SIZE, b->data, BCACHE_BLOCK_SIZE);
        bcache_release(b);
    }
    return 0;
}

int bcache_write(block_device_t *dev, uint64_t lba, uint32_t count, const void *buf) {
    if (!dev || !buf) return -1;
    if (dev->read_only) return -1;
    if (!active) return blkdev_write(dev, lba, count, buf);
    const uint8_t *in = (const uint8_t *)buf;
    for (uint32_t i = 0; i < count; i++) {
        bcache_block_t *b = bcache_fetch(dev, lba + i, false);
        if (!b) return -1;
        memcpy(b->data, in + (uint64_t)i * BCACHE_BLOCK_SIZE, BCACHE_BLOCK_SIZE);
        uint64_t flags = spin_lock_irqsave(&bcache_lock);
        if (!b->dirty) dirty_count++;
        b->dirty = true;
        bool over_high_water = dirty_count > (uint32_t)BCACHE_BLOCKS / 2;
        spin_unlock_irqrestore(&bcache_lock, flags);
        bcache_release(b);
        if (over_high_water) bcache_sync(dev);
    }
    return 0;
}

int bcache_sync(block_device_t *dev) {
    if (!active) { if (dev) blkdev_flush(dev); return 0; }
    int rc = 0;
    uint64_t flags = spin_lock_irqsave(&bcache_lock);
    if (dirty_count == 0) {
        spin_unlock_irqrestore(&bcache_lock, flags);
        if (dev) blkdev_flush(dev);
        return 0;
    }
    spin_unlock_irqrestore(&bcache_lock, flags);

    for (int i = 0; i < BCACHE_BLOCKS; i++) {
        bcache_block_t *b = &pool[i];
        uint64_t f = spin_lock_irqsave(&bcache_lock);
        bool want = b->valid && b->dirty && !b->busy && (!dev || b->dev == dev);
        if (want) {
            b->busy++;              /* pin across the write */
            b->dirty = false;
            dirty_count--;
        }
        spin_unlock_irqrestore(&bcache_lock, f);
        if (want) {
            if (writeback_block(b) != 0) rc = -1;
            stat_writebacks++;
            bcache_release(b);
        }
    }
    if (rc == 0 && dev) blkdev_flush(dev);
    return rc;
}

int bcache_invalidate(block_device_t *dev) {
    if (!active || !dev) return -1;
    bcache_sync(dev);
    uint64_t flags = spin_lock_irqsave(&bcache_lock);
    for (int i = 0; i < BCACHE_BLOCKS; i++) {
        bcache_block_t *b = &pool[i];
        if (!b->valid || b->dev != dev) continue;
        if (b->busy) continue;
        hash_remove(b);
        b->valid = false;
        b->dirty = false;
    }
    spin_unlock_irqrestore(&bcache_lock, flags);
    return 0;
}

void bcache_get_stats(bcache_stats_t *out) {
    if (!out) return;
    uint64_t flags = spin_lock_irqsave(&bcache_lock);
    out->hits = stat_hits;
    out->misses = stat_misses;
    out->writebacks = stat_writebacks;
    out->dirty = dirty_count;
    out->used = 0;
    for (int i = 0; i < BCACHE_BLOCKS; i++) if (pool[i].valid) out->used++;
    spin_unlock_irqrestore(&bcache_lock, flags);
}