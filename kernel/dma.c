#include "dma.h"
#include "pmm.h"
#include "paging.h"
#include "../lib/string.h"
#include "../lib/printf.h"

void *dma_alloc(size_t bytes, uint64_t *phys_out) {
    if (bytes == 0) return NULL;
    uint32_t pages = (uint32_t)((bytes + PAGE_SIZE - 1U) / PAGE_SIZE);
    uint64_t phys = pmm_alloc_contiguous(pages);
    if (!phys) return NULL;

    /* Enforce 32-bit DMA addressability (< 4 GiB) for legacy/32-bit PCI devices. */
    if (phys + (uint64_t)pages * PAGE_SIZE > 0x100000000ULL) {
        for (uint32_t i = 0; i < pages; i++) {
            pmm_free_page(phys + (uint64_t)i * PAGE_SIZE);
        }
        return NULL;
    }

    for (uint32_t i = 0; i < pages; i++) {
        uint64_t p = phys + (uint64_t)i * PAGE_SIZE;
        paging_map(p, p, PAGE_PRESENT | PAGE_WRITE | PAGE_NOCACHE);
    }
    void *virt = (void *)(uintptr_t)phys;
    memset(virt, 0, (size_t)pages * PAGE_SIZE);
    if (phys_out) *phys_out = phys;
    return virt;
}

void dma_free(void *virt, size_t bytes) {
    if (!virt || bytes == 0) return;
    uint64_t phys = (uint64_t)(uintptr_t)virt;
    uint32_t pages = (uint32_t)((bytes + PAGE_SIZE - 1U) / PAGE_SIZE);
    for (uint32_t i = 0; i < pages; i++) {
        pmm_free_page(phys + (uint64_t)i * PAGE_SIZE);
    }
}
