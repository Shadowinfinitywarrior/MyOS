#include "pmm.h"
#include "../include/types.h"
#include "../include/system.h"
#include "../lib/printf.h"

#define PAGE_SIZE 4096
#define MAX_PAGES 262144  /* 1 GiB */
#define MAX_REGIONS 16

extern char __kernel_end[];

static uint8_t bitmap[MAX_PAGES / 8];
static uint16_t frame_refcount[MAX_PAGES];
static uint64_t total_pages = 0;
static uint64_t free_pages = 0;
static uint64_t region_start[MAX_REGIONS];
static uint64_t region_pages[MAX_REGIONS];
static uint32_t region_count = 0;

static inline void bitmap_set(uint64_t idx) { bitmap[idx >> 3] |= 1u << (idx & 7); }
static inline void bitmap_clear(uint64_t idx) { bitmap[idx >> 3] &= ~(1u << (idx & 7)); }
static inline int bitmap_test(uint64_t idx) { return bitmap[idx >> 3] & (1u << (idx & 7)); }

void pmm_init(uint64_t mmap_addr, uint64_t mmap_count) {
    uint64_t kernel_end = (uint64_t)(uintptr_t)__kernel_end;
    region_count = 0;
    total_pages = 0;
    if (mmap_addr && mmap_count > 0) {
        typedef struct {
            uint64_t base;
            uint64_t length;
            uint32_t type;
            uint32_t acpi;
        } __attribute__((packed)) e820_entry_t;
        e820_entry_t *map = (e820_entry_t *)(uintptr_t)mmap_addr;
        for (uint64_t i = 0; i < mmap_count && region_count < MAX_REGIONS; i++) {
            uint32_t type = map[i].type;
            if (type != 1) continue;
            uint64_t base = map[i].base;
            uint64_t length = map[i].length;
            if (length == 0) continue;
            uint64_t region_start_addr = base;
            uint64_t region_end = base + length;
            if (region_end <= kernel_end) continue;
            if (region_start_addr < kernel_end) {
                /* Round up to next page boundary after kernel_end */
                region_start_addr = (kernel_end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
                if (region_start_addr <= kernel_end) region_start_addr += PAGE_SIZE;
            }
            if (region_start_addr >= region_end) continue;
            uint64_t usable_pages = (region_end - region_start_addr) / PAGE_SIZE;
            region_start[region_count] = region_start_addr;
            region_pages[region_count] = usable_pages;
            total_pages += usable_pages;
            region_count++;
        }
    }
    if (total_pages == 0) {
        /* Round up kernel_end to next page boundary */
        uint64_t region_start_addr = (kernel_end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
        if (region_start_addr <= kernel_end) region_start_addr += PAGE_SIZE;
        uint64_t region_end = 256 * 1024 * 1024;
        if (region_start_addr < region_end) {
            uint64_t usable_pages = (region_end - region_start_addr) / PAGE_SIZE;
            if (usable_pages > MAX_PAGES) usable_pages = MAX_PAGES;
            region_start[0] = region_start_addr;
            region_pages[0] = usable_pages;
            total_pages = usable_pages;
            region_count = 1;
        }
    }
    if (total_pages == 0) {
        return;
    }
    if (total_pages > MAX_PAGES) total_pages = MAX_PAGES;
    for (uint64_t i = 0; i < total_pages; i++) {
        bitmap_clear(i);
        frame_refcount[i] = 0;
    }
    free_pages = total_pages;
    kprintf("[PMM] init: %u region(s), total_pages=%llu, free_pages=%llu\n", region_count, (unsigned long long)total_pages, (unsigned long long)free_pages);
    for (uint32_t r = 0; r < region_count; r++) {
        kprintf("[PMM] region %u: start=0x%llx pages=%llu end=0x%llx\n", r, (unsigned long long)region_start[r], (unsigned long long)region_pages[r], (unsigned long long)(region_start[r] + region_pages[r]*PAGE_SIZE));
    }
    if (region_count == 1 && region_start[0] >= ((kernel_end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1)) && region_start[0] < 256*1024*1024) {
        kprintf("[PMM] using fallback region after __kernel_end\n");
    }
}

int pmm_reserve_range(uint64_t start, uint64_t end) {
    if (start >= end) return -1;
    uint64_t r_start = start & ~((uint64_t)PAGE_SIZE - 1);
    uint64_t r_end = (end + PAGE_SIZE - 1) & ~((uint64_t)PAGE_SIZE - 1);
    int reserved = 0;
    for (uint32_t r = 0; r < region_count; r++) {
        uint64_t rs = region_start[r];
        uint64_t re = rs + region_pages[r] * PAGE_SIZE;
        uint64_t lo = r_start > rs ? r_start : rs;
        uint64_t hi = r_end < re ? r_end : re;
        if (lo >= hi) continue;
        uint64_t offset = 0;
        for (uint32_t k = 0; k < r; k++) offset += region_pages[k];
        for (uint64_t page = lo; page < hi; page += PAGE_SIZE) {
            uint64_t idx = offset + (page - rs) / PAGE_SIZE;
            if (idx >= total_pages) continue;
            if (!bitmap_test(idx)) {
                bitmap_set(idx);
                free_pages--;
                frame_refcount[idx] = 1;
            }
            reserved++;
        }
    }
    return reserved;
}

#include "../include/spinlock.h"

static spinlock_t pmm_lock = SPINLOCK_INIT;

static uint32_t (*pmm_reclaim_hook)(void);
static int (*pmm_oom_hook)(void);
static uint32_t (*pmm_swap_hook)(uint32_t);

void pmm_set_reclaim_hook(uint32_t (*fn)(void)) { pmm_reclaim_hook = fn; }
void pmm_set_oom_hook(int (*fn)(void)) { pmm_oom_hook = fn; }
void pmm_set_swap_hook(uint32_t (*fn)(uint32_t)) { pmm_swap_hook = fn; }

/* Locked fast path: first-fit scan of the bitmap. */
static uint64_t pmm_alloc_page_locked(void) {
    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    uint64_t result = 0;
    for (uint64_t i = 0; i < total_pages; i++) {
        if (!bitmap_test(i)) {
            bitmap_set(i);
            free_pages--;
            frame_refcount[i] = 1;
            uint64_t offset = 0;
            for (uint32_t r = 0; r < region_count; r++) {
                uint64_t rp = region_pages[r];
                if (i < offset + rp) {
                    uint64_t page_in_region = i - offset;
                    result = region_start[r] + page_in_region * PAGE_SIZE;
                    break;
                }
                offset += rp;
            }
            break;
        }
    }
    spin_unlock_irqrestore(&pmm_lock, flags);
    return result;
}

uint64_t pmm_alloc_page(void) {
    uint64_t result = pmm_alloc_page_locked();
    if (result) return result;

    /* OOM slow path (C1): reclaim kernel caches, then terminate one victim,
     * retrying after each step. Runs with no PMM lock held so the hooks may
     * free pages and kill processes themselves. */
    if (pmm_reclaim_hook) {
        kprintf("[OOM] page alloc failed (free=%llu): reclaiming caches\n",
                (unsigned long long)free_pages);
        uint32_t reclaimed = pmm_reclaim_hook();
        kprintf("[OOM] reclaim returned %u page(s)\n", reclaimed);
        result = pmm_alloc_page_locked();
        if (result) return result;
    }
    if (pmm_swap_hook) {
        pmm_swap_hook(32);
        result = pmm_alloc_page_locked();
        if (result) return result;
    }
    if (pmm_oom_hook && pmm_oom_hook()) {
        result = pmm_alloc_page_locked();
        if (result) return result;
    }
    kprintf("[OOM] page alloc still failing after reclaim+kill (free=%llu)\n",
            (unsigned long long)free_pages);
    return 0;
}

uint64_t pmm_alloc_contiguous(uint32_t pages) {
    if (pages == 0) return 0;
    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    uint64_t result = 0;
    uint64_t offset = 0;
    for (uint32_t r = 0; r < region_count && result == 0; r++) {
        uint64_t rp = region_pages[r];
        uint64_t run = 0;
        for (uint64_t p = 0; p < rp; p++) {
            if (offset + p >= total_pages) break;
            if (bitmap_test(offset + p)) {
                run = 0;
                continue;
            }
            run++;
            if (run == pages) {
                uint64_t start_page = p - pages + 1;
                for (uint64_t k = 0; k < pages; k++) {
                    bitmap_set(offset + start_page + k);
                    frame_refcount[offset + start_page + k] = 1;
                }
                free_pages -= pages;
                result = region_start[r] + start_page * PAGE_SIZE;
                break;
            }
        }
        offset += rp;
    }
    spin_unlock_irqrestore(&pmm_lock, flags);
    return result;
}

void pmm_free_page(uint64_t phys) {
    if (phys == 0) return;
    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    for (uint32_t r = 0; r < region_count; r++) {
        uint64_t start = region_start[r];
        uint64_t end = start + region_pages[r] * PAGE_SIZE;
        if (phys >= start && phys < end && (phys % PAGE_SIZE) == 0) {
            uint64_t page_in_region = (phys - start) / PAGE_SIZE;
            uint64_t offset = 0;
            for (uint32_t k = 0; k < r; k++) offset += region_pages[k];
            uint64_t idx = offset + page_in_region;
            if (idx >= total_pages) break;
            if (!bitmap_test(idx)) break;
            /* Reference-counted release: a COW-shared frame stays allocated
             * until the last mapping drops it. */
            if (frame_refcount[idx] > 1) {
                frame_refcount[idx]--;
                break;
            }
            frame_refcount[idx] = 0;
            bitmap_clear(idx);
            free_pages++;
            break;
        }
    }
    spin_unlock_irqrestore(&pmm_lock, flags);
}

/* Index of a frame in the PMM bitmap/refcount tables, or (uint64_t)-1 when
 * the address is not a PMM-managed frame. */
static uint64_t pmm_frame_index(uint64_t phys) {
    if (phys == 0 || (phys % PAGE_SIZE) != 0) return (uint64_t)-1;
    uint64_t offset = 0;
    for (uint32_t r = 0; r < region_count; r++) {
        uint64_t start = region_start[r];
        uint64_t end = start + region_pages[r] * PAGE_SIZE;
        if (phys >= start && phys < end) return offset + (phys - start) / PAGE_SIZE;
        offset += region_pages[r];
    }
    return (uint64_t)-1;
}

void pmm_ref_page(uint64_t phys) {
    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    uint64_t idx = pmm_frame_index(phys);
    if (idx < total_pages && frame_refcount[idx] < 0xFFFF) frame_refcount[idx]++;
    spin_unlock_irqrestore(&pmm_lock, flags);
}

void pmm_unref_page(uint64_t phys) {
    pmm_free_page(phys);
}

uint16_t pmm_page_refcount(uint64_t phys) {
    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    uint64_t idx = pmm_frame_index(phys);
    uint16_t rc = (idx < total_pages) ? frame_refcount[idx] : 0;
    spin_unlock_irqrestore(&pmm_lock, flags);
    return rc;
}

uint64_t pmm_get_free_pages(void) { return free_pages; }
uint64_t pmm_get_total_pages(void) { return total_pages; }
