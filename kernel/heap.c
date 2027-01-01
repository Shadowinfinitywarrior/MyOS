#include "heap.h"
#include "paging.h"
#include "pmm.h"
#include "types.h"
#include "../include/system.h"
#include "../lib/printf.h"
#include <stdint.h>
#include <string.h>

#define HEAP_MAGIC 0x48454150
#define BLOCK_FREE 0x0
#define BLOCK_USED 0x1
#define PAGE_SIZE 4096

typedef struct block {
    uint32_t magic;
    uint32_t total_pages;
    uint32_t state;
    uint32_t tag;        /* allocation tag for leak tracking (C2) */
    uint32_t req_size;   /* requested byte count for debug redzone checks */
    uint32_t debug_magic;/* 0xDEADBEEF=used, 0xDEADF00D=free-poisoned */
    struct block *prev;
    struct block *next;
} PACKED block_t;

/* The kernel's boot page tables and the PMM start handing out pages right at
 * __kernel_end. The heap previously started there too, so its block headers
 * clobbered the PML4/PDPT (the crash showed "HEAP" magic in the PML4). Start
 * the heap at a fixed high identity-mapped address far above those pages. */
#ifdef MYOS_HOST_TEST
static uint8_t host_heap_arena[1024 * 1024] __attribute__((aligned(4096)));
#define HEAP_BASE ((uintptr_t)host_heap_arena)
#define HEAP_SIZE sizeof(host_heap_arena)
#define HEAP_GROW_SIZE (256UL * 1024)
#define HEAP_MAX_SIZE sizeof(host_heap_arena)
#else
#define HEAP_BASE 0x4000000UL  /* 64 MB */
#define HEAP_SIZE  (16UL * 1024 * 1024)  /* 16 MiB initial heap */
#define HEAP_GROW_SIZE (4UL * 1024 * 1024)
#define HEAP_MAX_SIZE  (256UL * 1024 * 1024)
#endif
#define HEAP_END   (HEAP_BASE + HEAP_SIZE)

#define HEAP_REDZONE_SIZE  64U
#define HEAP_REDZONE_BYTE  0xFD
#define HEAP_POISON_FREE   0xDD
#define HEAP_DBG_USED      0xDEADBEEFU
#define HEAP_DBG_FREE      0xDEADF00DU

static uint32_t g_heap_corruptions = 0;

#ifdef MYOS_DEBUG
extern void kernel_panic(const char *msg, const char *file, int line);

static void heap_report_corruption(const char *kind, const void *addr) {
    g_heap_corruptions++;
    kprintf("[HEAP-CORRUPT] %s at %p (total=%u)\n",
            kind, addr, g_heap_corruptions);
#ifndef MYOS_HOST_TEST
    kernel_panic("Heap memory corruption detected", __FILE__, __LINE__);
#endif
}

static void heap_stamp_redzones(block_t *blk, size_t size, size_t data_pages) {
    blk->req_size = (uint32_t)size;
    blk->debug_magic = HEAP_DBG_USED;
    uint8_t *payload = (uint8_t *)((uintptr_t)blk + PAGE_SIZE);
    memset(payload - HEAP_REDZONE_SIZE, HEAP_REDZONE_BYTE, HEAP_REDZONE_SIZE);
    size_t cap = data_pages * PAGE_SIZE;
    if (size < cap) {
        size_t tail = cap - size;
        if (tail > HEAP_REDZONE_SIZE) tail = HEAP_REDZONE_SIZE;
        memset(payload + size, HEAP_REDZONE_BYTE, tail);
    }
}

static uint32_t heap_verify_used_block(const block_t *blk) {
    const uint8_t *payload = (const uint8_t *)((uintptr_t)blk + PAGE_SIZE);
    if (blk->debug_magic != HEAP_DBG_USED) {
        heap_report_corruption("corrupted debug magic", payload);
        return 1;
    }
    const uint8_t *lrz = payload - HEAP_REDZONE_SIZE;
    for (size_t i = 0; i < HEAP_REDZONE_SIZE; i++) {
        if (lrz[i] != HEAP_REDZONE_BYTE) {
            heap_report_corruption("buffer underflow", payload);
            return 1;
        }
    }
    size_t cap = (size_t)(blk->total_pages - 1) * PAGE_SIZE;
    if (blk->req_size > cap) {
        heap_report_corruption("corrupted req_size", payload);
        return 1;
    }
    size_t tail = cap - blk->req_size;
    if (tail > HEAP_REDZONE_SIZE) tail = HEAP_REDZONE_SIZE;
    for (size_t i = 0; i < tail; i++) {
        if (payload[blk->req_size + i] != HEAP_REDZONE_BYTE) {
            heap_report_corruption("buffer overflow", payload);
            return 1;
        }
    }
    return 0;
}

static uint32_t heap_verify_free_block(const block_t *blk) {
    if (blk->debug_magic != HEAP_DBG_FREE) return 0;
    const uint8_t *payload = (const uint8_t *)((uintptr_t)blk + PAGE_SIZE);
    size_t cap = (size_t)(blk->total_pages - 1) * PAGE_SIZE;
    for (size_t i = 0; i < cap; i++) {
        if (payload[i] != HEAP_POISON_FREE) {
            heap_report_corruption("use-after-free write", payload + i);
            return 1;
        }
    }
    return 0;
}
#endif

static uintptr_t next_free_addr = 0;
static uintptr_t heap_end = HEAP_END;
static block_t *free_head = NULL;
#include "../include/spinlock.h"

static spinlock_t kernel_heap_lock = SPINLOCK_INIT;

static inline uint64_t heap_enter(void) {
    return spin_lock_irqsave(&kernel_heap_lock);
}

static inline void heap_exit(uint64_t flags) {
    spin_unlock_irqrestore(&kernel_heap_lock, flags);
}

static void heap_ensure_init(void) {
    if (next_free_addr == 0) {
        next_free_addr = HEAP_BASE;
    }
}

void heap_init(uint32_t start, uint32_t size) {
    (void)start; (void)size;
#ifdef MYOS_HOST_TEST
    free_head = NULL;
    g_heap_corruptions = 0;
#else
    /* The heap starts at VA==PA 0x4000000 inside the allocatable E820 region.
     * Claim those frames in the PMM now so the allocator can never hand them
     * out for page tables/DMA and then have them clobbered by heap writes
     * through the identity mapping (or vice versa). */
    int reserved = pmm_reserve_range(HEAP_BASE, HEAP_END);
    if (reserved <= 0) {
        kprintf("[HEAP] WARNING: failed to reserve heap frames in PMM (reserved=%d)\n", reserved);
    }
#endif
    next_free_addr = HEAP_BASE;
#ifndef MYOS_HOST_TEST
    {
        extern uint64_t aslr_kernel_heap_slide(void);
        next_free_addr += aslr_kernel_heap_slide();
    }
#endif
    heap_end = HEAP_END;
    kprintf("[HEAP] init base=0x%lx size=%lu (grows to %lu)\n",
            (unsigned long)HEAP_BASE, (unsigned long)HEAP_SIZE,
            (unsigned long)HEAP_MAX_SIZE);
    heap_ensure_init();
}

/* Grow the heap by one step: reserve fresh identity-mapped frames in the PMM
 * and link them in as a trailing free block. Returns false at the cap or when
 * the PMM has nothing left (the allocator then fails, and the OOM path runs).
 * Caller holds the heap lock. */
static bool heap_grow_locked(void) {
    if (heap_end - HEAP_BASE >= HEAP_MAX_SIZE) return false;
    uint64_t grow = HEAP_GROW_SIZE;
    if (heap_end + grow - HEAP_BASE > HEAP_MAX_SIZE) {
        grow = HEAP_BASE + HEAP_MAX_SIZE - heap_end;
    }
    int reserved = pmm_reserve_range(heap_end, heap_end + grow);
    if (reserved <= 0) return false;
    block_t *blk = (block_t *)heap_end;
    blk->magic = HEAP_MAGIC;
    blk->total_pages = (uint32_t)(grow / PAGE_SIZE);
    blk->state = BLOCK_FREE;
    blk->prev = blk->next = NULL;
    if (!free_head) {
        free_head = blk;
        blk->prev = blk->next = blk;
    } else {
        block_t *tail = free_head->prev;
        blk->next = free_head;
        blk->prev = tail;
        tail->next = blk;
        free_head->prev = blk;
    }
    heap_end += grow;
    kprintf("[HEAP] grew to %lu bytes (base=0x%lx)\n",
            (unsigned long)(heap_end - HEAP_BASE), (unsigned long)HEAP_BASE);
    return true;
}

void *kmalloc(size_t size) {
    return kmalloc_tagged(size, 0);
}

void *kmalloc_tagged(size_t size, uint32_t tag) {
    if (size == 0) return NULL;
    heap_ensure_init();
    if (size > (size_t)(-1) - PAGE_SIZE) return NULL;
    size_t data_pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    size_t need = data_pages + 1;
    if (need < 2) need = 2;
    if (need > 0xFFFF) return NULL;

    uint64_t if_bit = heap_enter();
    for (int attempt = 0; attempt < 2; attempt++) {
        block_t *blk = free_head;
        while (blk) {
            if (blk->magic != HEAP_MAGIC) { heap_exit(if_bit); return NULL; }
            if (blk->total_pages >= need) break;
            blk = blk->next;
        }

        if (blk) {
#ifdef MYOS_DEBUG
            heap_verify_free_block(blk);
#endif
            size_t leftover = blk->total_pages - need;
            if (leftover >= 2) {
                block_t *rest = (block_t *)((uintptr_t)blk + need * PAGE_SIZE);
                rest->magic = HEAP_MAGIC;
                rest->total_pages = (uint32_t)leftover;
                rest->state = BLOCK_FREE;
#ifdef MYOS_DEBUG
                rest->debug_magic = (blk->debug_magic == HEAP_DBG_FREE) ? HEAP_DBG_FREE : 0;
#endif
                rest->prev = blk->prev;
                rest->next = blk->next;
                if (rest->prev) rest->prev->next = rest;
                else free_head = rest;
                if (rest->next) rest->next->prev = rest;
                blk->total_pages = (uint32_t)need;
            } else {
                if (blk->prev) blk->prev->next = blk->next;
                else free_head = blk->next;
                if (blk->next) blk->next->prev = blk->prev;
            }
            blk->state = BLOCK_USED;
            blk->tag = tag;
            blk->prev = blk->next = NULL;
            heap_exit(if_bit);
            memset((void *)((uintptr_t)blk + PAGE_SIZE), 0, data_pages * PAGE_SIZE);
#ifdef MYOS_DEBUG
            heap_stamp_redzones(blk, size, data_pages);
#endif
            return (void *)((uintptr_t)blk + PAGE_SIZE);
        }

        /* No free block: bump-allocate, growing the heap when needed. */
        blk = (block_t *)next_free_addr;
        if ((uintptr_t)next_free_addr + need * PAGE_SIZE > heap_end) {
            if (!heap_grow_locked()) { heap_exit(if_bit); return NULL; }
            continue;   /* the grown region is now a free block: retry */
        }
        next_free_addr += need * PAGE_SIZE;
        heap_exit(if_bit);
        memset(blk, 0, need * PAGE_SIZE);
        blk->magic = HEAP_MAGIC;
        blk->total_pages = (uint32_t)need;
        blk->state = BLOCK_USED;
        blk->tag = tag;
        blk->prev = blk->next = NULL;
#ifdef MYOS_DEBUG
        heap_stamp_redzones(blk, size, data_pages);
#endif
        return (void *)((uintptr_t)blk + PAGE_SIZE);
    }
    heap_exit(if_bit);
    return NULL;
}

void *kzalloc(size_t size) {
    void *ptr = kmalloc(size);
    if (ptr) memset(ptr, 0, size);
    return ptr;
}

/* Walk the block chain that partitions [HEAP_BASE, next_free_addr) and total
 * the payload of used and free blocks. Used by the dbgcmd memory readout to
 * spot per-open leaks: a clean open/close cycle returns the same numbers. */
void heap_stats(size_t *used_bytes, size_t *free_bytes) {
    if (used_bytes) *used_bytes = 0;
    if (free_bytes) *free_bytes = 0;
    uint64_t if_bit = heap_enter();
    heap_ensure_init();
    block_t *blk = (block_t *)HEAP_BASE;
    while ((uintptr_t)blk < (uintptr_t)next_free_addr &&
           blk->magic == HEAP_MAGIC) {
        size_t data = (size_t)(blk->total_pages - 1) * PAGE_SIZE;
        if (blk->state == BLOCK_USED) {
            if (used_bytes) *used_bytes += data;
        } else {
            if (free_bytes) *free_bytes += data;
        }
        blk = (block_t *)((uintptr_t)blk + (size_t)blk->total_pages * PAGE_SIZE);
    }
    heap_exit(if_bit);
}

/* Leak report (C2): group the live (used) blocks by allocation tag and format
 * one line per tag. Tags identify the allocating subsystem, so a tag whose
 * used bytes keep growing across open/close cycles is a leak. Writes into
 * buf; returns the number of bytes written (truncated at buf_size). */
size_t heap_leak_report(char *buf, size_t buf_size) {
    if (!buf || buf_size == 0) return 0;
    size_t pos = 0;
    uint64_t if_bit = heap_enter();
    heap_ensure_init();

    /* Up to 32 distinct tags in one pass; tag 0 is "untagged legacy". */
    uint32_t tags[32];
    uint32_t counts[32];
    size_t bytes[32];
    int ntags = 0;
    for (int i = 0; i < 32; i++) { tags[i] = 0; counts[i] = 0; bytes[i] = 0; }
    size_t total_used = 0, total_blocks = 0;

    block_t *blk = (block_t *)HEAP_BASE;
    while ((uintptr_t)blk < (uintptr_t)heap_end && blk->magic == HEAP_MAGIC) {
        if (blk->state == BLOCK_USED) {
            size_t data = (size_t)(blk->total_pages - 1) * PAGE_SIZE;
            total_used += data;
            total_blocks++;
            int slot = -1;
            for (int i = 0; i < ntags; i++) if (tags[i] == blk->tag) { slot = i; break; }
            if (slot < 0 && ntags < 32) {
                slot = ntags++;
                tags[slot] = blk->tag;
            }
            if (slot >= 0) { counts[slot]++; bytes[slot] += data; }
        }
        blk = (block_t *)((uintptr_t)blk + (size_t)blk->total_pages * PAGE_SIZE);
    }
    heap_exit(if_bit);

    for (int i = 0; i < ntags && pos < buf_size; i++) {
        int n = ksprintf(buf + pos, buf_size - pos,
                         "tag=%u blocks=%u bytes=%u\n",
                         tags[i], counts[i], (unsigned)bytes[i]);
        if (n > 0) pos += (size_t)n;
    }
    if (pos < buf_size) {
        int n = ksprintf(buf + pos, buf_size - pos,
                         "total_blocks=%u total_bytes=%u\n",
                         (unsigned)total_blocks, (unsigned)total_used);
        if (n > 0) pos += (size_t)n;
    }
    return pos;
}

void kfree(void *ptr) {
    if (!ptr) return;
    block_t *blk = (block_t *)((uintptr_t)ptr - PAGE_SIZE);
    if ((uintptr_t)blk < HEAP_BASE || (uintptr_t)blk >= heap_end) {
        return;
    }
    uint64_t if_bit = heap_enter();
    if (blk->magic != HEAP_MAGIC) {
#ifdef MYOS_DEBUG
        heap_report_corruption("bad header magic", ptr);
#endif
        heap_exit(if_bit);
        return;
    }
    if (blk->state == BLOCK_FREE) {
#ifdef MYOS_DEBUG
        heap_report_corruption("double free", ptr);
#endif
        heap_exit(if_bit);
        return;
    }
#ifdef MYOS_DEBUG
    heap_verify_used_block(blk);
    memset((void *)((uintptr_t)blk + PAGE_SIZE), HEAP_POISON_FREE,
           (size_t)(blk->total_pages - 1) * PAGE_SIZE);
    blk->debug_magic = HEAP_DBG_FREE;
#endif
    blk->state = BLOCK_FREE;
    block_t *after = free_head, *before = NULL;
    while (after && (uintptr_t)after < (uintptr_t)blk) {
        before = after;
        after = after->next;
    }
    blk->prev = before;
    blk->next = after;
    if (before) before->next = blk;
    else free_head = blk;
    if (after) after->prev = blk;
    if (after && (uintptr_t)blk + blk->total_pages * PAGE_SIZE == (uintptr_t)after) {
        blk->total_pages += after->total_pages;
        blk->next = after->next;
        if (after->next) after->next->prev = blk;
#ifdef MYOS_DEBUG
        memset((void *)after, HEAP_POISON_FREE, PAGE_SIZE);
#endif
    }
    if (before && (uintptr_t)before + before->total_pages * PAGE_SIZE == (uintptr_t)blk) {
        before->total_pages += blk->total_pages;
        before->next = blk->next;
        if (blk->next) blk->next->prev = before;
#ifdef MYOS_DEBUG
        memset((void *)blk, HEAP_POISON_FREE, PAGE_SIZE);
#endif
    }
    heap_exit(if_bit);
}

uint32_t heap_check_corruption(void) {
    uint32_t found = 0;
#ifdef MYOS_DEBUG
    uint64_t if_bit = heap_enter();
    heap_ensure_init();
    block_t *blk = (block_t *)HEAP_BASE;
    while ((uintptr_t)blk < (uintptr_t)next_free_addr) {
        if (blk->magic != HEAP_MAGIC) {
            heap_report_corruption("walk bad magic", blk);
            found++;
            break;
        }
        if (blk->state == BLOCK_USED) {
            found += heap_verify_used_block(blk);
        } else {
            found += heap_verify_free_block(blk);
        }
        blk = (block_t *)((uintptr_t)blk + (size_t)blk->total_pages * PAGE_SIZE);
    }
    heap_exit(if_bit);
#endif
    return found;
}

uint32_t heap_get_corruption_count(void) {
    return g_heap_corruptions;
}
