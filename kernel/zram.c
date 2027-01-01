#include "zram.h"
#include "heap.h"
#include "../include/spinlock.h"
#include "../lib/string.h"

typedef struct {
    uint8_t  used;
    uint8_t  raw; /* 1 if incompressible and stored uncompressed */
    uint16_t len;
    uint8_t *data;
} zram_slot_t;

static spinlock_t zram_lock = SPINLOCK_INIT;
static zram_slot_t zram_slots[ZRAM_MAX_SLOTS];
static uint32_t g_used_slots = 0;
static uint64_t g_comp_bytes = 0;

void zram_init(void) {
    uint64_t flags = spin_lock_irqsave(&zram_lock);
    for (uint32_t i = 0; i < ZRAM_MAX_SLOTS; i++) {
        zram_slots[i].used = 0;
        zram_slots[i].raw = 0;
        zram_slots[i].len = 0;
        zram_slots[i].data = NULL;
    }
    g_used_slots = 0;
    g_comp_bytes = 0;
    spin_unlock_irqrestore(&zram_lock, flags);
}

/* PackBits-style byte-run compression for 4 KiB pages:
 *   header < 128 : literal run of (header + 1) bytes
 *   header >= 128: repeat next byte (257 - header) times (2..129) */
size_t zram_compress_page(const uint8_t *src, uint8_t *dst, size_t dst_cap) {
    if (!src || !dst || dst_cap < 2) return 0;
    size_t si = 0, di = 0;

    while (si < ZRAM_PAGE_SIZE) {
        size_t run = 1;
        while (si + run < ZRAM_PAGE_SIZE && run < 129 && src[si + run] == src[si]) {
            run++;
        }
        if (run >= 3) {
            if (di + 2 > dst_cap) return 0;
            dst[di++] = (uint8_t)(257U - run);
            dst[di++] = src[si];
            si += run;
        } else {
            size_t lit_start = si;
            size_t lit = 0;
            while (si < ZRAM_PAGE_SIZE && lit < 128) {
                size_t next_run = 1;
                while (si + next_run < ZRAM_PAGE_SIZE && next_run < 3 &&
                       src[si + next_run] == src[si]) {
                    next_run++;
                }
                if (next_run >= 3) break;
                si++;
                lit++;
            }
            if (di + 1 + lit > dst_cap) return 0;
            dst[di++] = (uint8_t)(lit - 1U);
            memcpy(dst + di, src + lit_start, lit);
            di += lit;
        }
    }
    return di;
}

int zram_decompress_page(const uint8_t *src, size_t src_len, uint8_t *dst) {
    if (!src || !dst) return -1;
    size_t si = 0, di = 0;
    while (si < src_len && di < ZRAM_PAGE_SIZE) {
        uint8_t hdr = src[si++];
        if (hdr < 128U) {
            size_t cnt = (size_t)hdr + 1U;
            if (si + cnt > src_len || di + cnt > ZRAM_PAGE_SIZE) return -1;
            memcpy(dst + di, src + si, cnt);
            si += cnt;
            di += cnt;
        } else {
            size_t cnt = 257U - (size_t)hdr;
            if (si >= src_len || di + cnt > ZRAM_PAGE_SIZE) return -1;
            memset(dst + di, src[si++], cnt);
            di += cnt;
        }
    }
    return (di == ZRAM_PAGE_SIZE && si == src_len) ? 0 : -1;
}

int zram_store_page(uint32_t slot, const uint8_t *page) {
    if (slot >= ZRAM_MAX_SLOTS || !page) return -1;
    uint8_t tmp[ZRAM_PAGE_SIZE];
    size_t clen = zram_compress_page(page, tmp, sizeof(tmp));
    uint8_t is_raw = 0;
    size_t store_len = clen;
    const uint8_t *src_buf = tmp;
    if (clen == 0 || clen >= ZRAM_PAGE_SIZE) {
        is_raw = 1;
        store_len = ZRAM_PAGE_SIZE;
        src_buf = page;
    }

    uint8_t *buf = (uint8_t *)kmalloc(store_len);
    if (!buf) return -1;
    memcpy(buf, src_buf, store_len);

    uint64_t flags = spin_lock_irqsave(&zram_lock);
    if (zram_slots[slot].used && zram_slots[slot].data) {
        g_comp_bytes -= zram_slots[slot].len;
        g_used_slots--;
        kfree(zram_slots[slot].data);
    }
    zram_slots[slot].used = 1;
    zram_slots[slot].raw = is_raw;
    zram_slots[slot].len = (uint16_t)store_len;
    zram_slots[slot].data = buf;
    g_used_slots++;
    g_comp_bytes += store_len;
    spin_unlock_irqrestore(&zram_lock, flags);
    return 0;
}

int zram_load_page(uint32_t slot, uint8_t *page) {
    if (slot >= ZRAM_MAX_SLOTS || !page) return -1;
    uint64_t flags = spin_lock_irqsave(&zram_lock);
    if (!zram_slots[slot].used || !zram_slots[slot].data) {
        spin_unlock_irqrestore(&zram_lock, flags);
        return -1;
    }
    int rc = 0;
    if (zram_slots[slot].raw) {
        memcpy(page, zram_slots[slot].data, ZRAM_PAGE_SIZE);
    } else {
        rc = zram_decompress_page(zram_slots[slot].data, zram_slots[slot].len, page);
    }
    spin_unlock_irqrestore(&zram_lock, flags);
    return rc;
}

void zram_free_page(uint32_t slot) {
    if (slot >= ZRAM_MAX_SLOTS) return;
    uint64_t flags = spin_lock_irqsave(&zram_lock);
    if (zram_slots[slot].used && zram_slots[slot].data) {
        g_comp_bytes -= zram_slots[slot].len;
        g_used_slots--;
        kfree(zram_slots[slot].data);
    }
    zram_slots[slot].used = 0;
    zram_slots[slot].raw = 0;
    zram_slots[slot].len = 0;
    zram_slots[slot].data = NULL;
    spin_unlock_irqrestore(&zram_lock, flags);
}

uint32_t zram_used_slots(void) { return g_used_slots; }
uint64_t zram_compressed_bytes(void) { return g_comp_bytes; }
