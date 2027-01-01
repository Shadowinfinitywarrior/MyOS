#ifndef PMM_H
#define PMM_H

#include "../include/types.h"

void pmm_init(uint64_t mmap_addr, uint64_t mmap_count);
int pmm_reserve_range(uint64_t start, uint64_t end);
uint64_t pmm_alloc_page(void);
uint64_t pmm_alloc_contiguous(uint32_t pages);
void pmm_free_page(uint64_t phys);

/* Frame reference counting (COW fork): an allocation returns a frame with
 * refcount 1; sharing it (e.g. a copy-on-write fork) bumps the count. A frame
 * is only returned to the free list when the count drops to zero. */
void pmm_ref_page(uint64_t phys);
void pmm_unref_page(uint64_t phys);
uint16_t pmm_page_refcount(uint64_t phys);

uint64_t pmm_get_free_pages(void);
uint64_t pmm_get_total_pages(void);

/* OOM strategy hooks (C1). Registered by the process subsystem so the PMM
 * does not need to know about processes:
 *   reclaim: drop empty kernel caches (slabs, etc.)
 *   oom_kill: terminate one victim process; returns 1 if it killed one
 * Both run OUTSIDE the pmm lock on the allocation slow path. */
void pmm_set_reclaim_hook(uint32_t (*fn)(void));
void pmm_set_oom_hook(int (*fn)(void));
/* Swap-out hook (C10): page out up to N pages under memory pressure and
 * return how many were written. Runs on the allocation slow path after
 * cache reclaim, before the OOM kill. */
void pmm_set_swap_hook(uint32_t (*fn)(uint32_t));

#endif
