#ifndef PAGING_H
#define PAGING_H

#include "../include/types.h"

#define PAGE_SIZE 4096
#define PAGE_PRESENT 1
#define PAGE_WRITE 2
#define PAGE_USER 4
#define PAGE_WC 8       /* write-combining: PWT selects PAT entry 1 */
#define PAGE_NOCACHE 16 /* uncached: PCD selects PAT entry 2 */
#define PAGE_HUGE  0x80 /* map a 2 MiB leaf (PTE_PS at the PD level) */
#define PAGE_COW   0x200 /* copy-on-write marker in a leaf PTE (AVL bit) */
#define PAGE_SWAP  0x400 /* swapped-out marker: frame field holds the slot */
#define PAGE_EXEC  0x800 /* request flag: allow execution (else W^X sets NX) */
#define PAGE_NX (1ULL << 63)

/* A page-directory handle. This is NOT the page table itself: the tables are
 * reached through physical addresses, so all this needs to carry is the
 * physical PML4 frame plus an intrusive link used by the slot pool's
 * free/live lists. Every user of the type outside paging.c only ever holds a
 * pointer, so nothing depends on the old 8 KiB entries[] shadow. */
typedef struct page_directory {
    uint64_t pml4_phys;
    struct page_directory *next;
} page_directory_t;

void paging_init(void);
void paging_map(uint64_t virt, uint64_t phys, uint64_t flags);
void paging_map_in_dir(page_directory_t *dir, uint64_t virt, uint64_t phys, uint64_t flags);
/* Map [virt, virt+2MB) as a single 2 MiB leaf. Both addresses must be
 * 2 MiB aligned and the range must not already have 4 KiB page tables.
 * Returns 0 on success, -1 on invalid input or an existing 4 KiB mapping. */
int paging_map_large(uint64_t virt, uint64_t phys, uint64_t flags);
void paging_unmap(uint64_t virt);
uint64_t paging_get_physical(uint64_t virt);
uint64_t paging_get_physical_in_dir(page_directory_t *dir, uint64_t virt);
void *paging_map_mmio(uint64_t phys, size_t size);
uint64_t paging_virt_to_phys(const void *virt);
uint64_t paging_get_attrs(uint64_t virt);
/* Raw leaf PTE value (unmapped = 0). Unlike paging_get_attrs this returns the
 * entry even when not present, so callers (the swap fault path) can read the
 * swap-slot encoding the page-out path stored. */
uint64_t paging_get_pte_raw(uint64_t virt);
page_directory_t *paging_get_directory(void);
page_directory_t *paging_get_active(void);
page_directory_t *paging_get_kernel_directory(void);
page_directory_t *paging_clone_directory(page_directory_t *src);
/* Clone with copy-on-write: every present user PTE inside [cow_start, cow_end)
 * is shared reference-counted; writable entries lose their write bit in BOTH
 * directory trees, so the first write in either process takes a COW fault. */
page_directory_t *paging_clone_directory_cow(page_directory_t *src,
                                             uint64_t cow_start, uint64_t cow_end);
void paging_free_directory(page_directory_t *dir);
void paging_switch_directory(page_directory_t *dir);
void paging_dump_dirs(void);

#endif
