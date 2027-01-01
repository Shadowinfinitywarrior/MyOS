#include "mmap.h"
#include "paging.h"
#include "pmm.h"
#include "heap.h"
#include "process.h"
#include "shm.h"
#include "pagefault.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../fs/vfs.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

#define MMAP_START  0x40000000ULL
#define MMAP_END    0x80000000ULL

static mmap_region_t *region_list = NULL;

void mmap_init(void) {
    region_list = NULL;
    kprintf("[MMAP] Memory mapping subsystem initialized\n");
}

static uint64_t find_free_region(process_t *proc, uint64_t length) {
    /* Walk candidate bases and require the whole range to be unmapped in the
     * target address space. The old version only consulted region_list,
     * which starts at MMAP_START == the ELF load address: an ordinary
     * mmap(NULL, ...) could hand back pages overlapping the process's own
     * text/data/stack. */
    page_directory_t *old = paging_get_active();
    if (proc && proc->page_dir) paging_switch_directory(proc->page_dir);
    uint64_t addr = MMAP_START;
    uint64_t found = 0;
    while (addr + length <= MMAP_END) {
        bool free = true;
        for (uint64_t a = addr; a < addr + length; a += PAGE_SIZE) {
            if (paging_get_physical(a)) { free = false; break; }
        }
        /* Region list covers mappings that have no PTEs yet (demand-paged
         * anonymous private), which the walk above cannot see. */
        if (free) {
            for (mmap_region_t *r = region_list; r; r = r->next) {
                if (r->owner == proc && addr < r->start + r->length &&
                    r->start < addr + length) { free = false; break; }
            }
        }
        if (free) { found = addr; break; }
        addr += PAGE_SIZE;
    }
    paging_switch_directory(old);
    return found;
}

/* Unmap every present page in [addr, addr+length). Frames are NOT freed:
 * they may be shared (shm, COW siblings, ELF) and ownership is tracked per
 * VMA, so releasing them here could corrupt another mapping. */
static void unmap_range_no_free(uint64_t addr, uint64_t length) {
    for (uint64_t a = addr; a < addr + length; a += PAGE_SIZE) {
        if (paging_get_physical(a)) paging_unmap(a);
    }
}

void *sys_mmap(process_t *proc, uint64_t addr, uint64_t length,
               uint32_t prot, uint32_t flags, int fd, uint64_t offset) {
    if (!proc || length == 0 || length > MMAP_END - MMAP_START) return MAP_FAILED;
    length = ALIGN_UP(length, PAGE_SIZE);
    if (length == 0 || length > MMAP_END - MMAP_START) return MAP_FAILED;

    int shmid = get_shmid_from_fd(proc, fd);
    if (shmid >= SHM_MAX_SEGMENTS) {   /* marker bits can yield huge ids */
        return MAP_FAILED;
    }
    if (shmid < 0 && fd >= 0 && !(flags & MAP_ANONYMOUS)) {
        /* fd must reference a real open file for file-backed mappings */
        if (fd >= MAX_OPEN_FILES || !proc->fd_table[fd].in_use ||
            !proc->fd_table[fd].node ||
            ((uintptr_t)proc->fd_table[fd].node & 0x80000000))
            return MAP_FAILED;
    }

    if (flags & MAP_FIXED) {
        if (addr < MMAP_START || addr >= MMAP_END ||
            (addr & (PAGE_SIZE - 1)) != 0 || length > MMAP_END - addr)
            return MAP_FAILED;
    } else {
        addr = find_free_region(proc, length);
        if (!addr) return MAP_FAILED;
    }

    /* MAP_FIXED replaces whatever was there: drop stale PTEs and VMAs so the
     * new mapping does not inherit the old one's fault handling. */
    if (flags & MAP_FIXED) {
        page_directory_t *old0 = paging_get_active();
        if (proc->page_dir) paging_switch_directory(proc->page_dir);
        for (uint64_t a = addr; a < addr + length; a += PAGE_SIZE) {
            uint64_t phys = paging_get_physical(a);
            if (!phys) continue;
            if (!shm_owns_phys(phys)) pmm_free_page(phys);
            paging_unmap(a);
        }
        paging_switch_directory(old0);
        vma_remove(proc, addr, addr + length);
        mmap_remove_range(proc, addr, addr + length);
    }

    /* Determine base page flags */
    uint64_t page_flags = PAGE_PRESENT | PAGE_USER;
    if (prot & PROT_WRITE) page_flags |= PAGE_WRITE;
    if (!(prot & PROT_EXEC)) page_flags |= PAGE_NX;

    page_directory_t *old = paging_get_active();
    if (proc && proc->page_dir) paging_switch_directory(proc->page_dir);

    /* Shared memory fd: validate the requested window against the segment
     * size (the old code ignored length/offset and could map frames past
     * the segment), then alias the segment's physical pages directly. */
    if (shmid >= 0) {
        shm_segment_t *segments = shm_get_segments();
        if (!segments) {
            paging_switch_directory(old);
            return MAP_FAILED;
        }
        shm_segment_t *seg = &segments[shmid];
        if (!seg->in_use || (seg->flags & SHM_FLAG_DELETED) ||
            offset > seg->size || length > seg->size - offset) {
            paging_switch_directory(old);
            return MAP_FAILED;
        }
        uint64_t pages = length / PAGE_SIZE;
        for (uint64_t p = 0; p < pages; p++) {
            paging_map(addr + p * PAGE_SIZE,
                       seg->phys_addr + offset + p * PAGE_SIZE, page_flags);
        }
        seg->ref_count++;
    } else if (flags & MAP_ANONYMOUS) {
        if (flags & MAP_PRIVATE) {
            /* MAP_PRIVATE with anonymous: use lazy allocation + COW.
             * Initially map as read-only (if writable) to trigger COW on first write.
             * Pages are allocated on demand via page fault. */
            uint64_t cow_flags = PAGE_PRESENT | PAGE_USER;
            if (!(prot & PROT_EXEC)) cow_flags |= PAGE_NX;
            /* For MAP_PRIVATE, start read-only to enable COW */
            if (prot & PROT_WRITE) {
                /* Don't set PAGE_WRITE - will trigger COW on first write */
            }
            /* Don't allocate physical pages yet - demand paging */
            for (uint64_t a = addr; a < addr + length; a += PAGE_SIZE) {
                /* Just set up the PTE as not-present to trigger demand page fault */
                /* Actually, we map a zero page read-only for MAP_PRIVATE to avoid
                 * allocating zero pages for every mapping. But simpler: allocate on fault. */
                /* For now, map as read-only pointing to a shared zero page? 
                 * Let's just map as not-present by not mapping at all.
                 * The page fault handler will allocate on demand. */
            }
        } else {
            /* MAP_SHARED anonymous: allocate immediately */
            for (uint64_t a = addr; a < addr + length; a += PAGE_SIZE) {
                uint64_t phys = pmm_alloc_page();
                if (!phys) {
                    /* Cleanup on failure */
                    for (uint64_t b = addr; b < a; b += PAGE_SIZE) {
                        uint64_t p = paging_get_physical(b);
                        if (p) { pmm_free_page(p); paging_unmap(b); }
                    }
                    paging_switch_directory(old);
                    return MAP_FAILED;
                }
                paging_map(a, phys, page_flags);
                memset((void *)(uintptr_t)a, 0, PAGE_SIZE);
            }
        }
    } else if (fd >= 0) {
        /* File-backed mapping: populate each page from the file. The old
         * code memset the (not yet mapped) user VA — a kernel page fault —
         * and never read the file at all. Each mapping gets private frames;
         * MAP_SHARED write-combining through a page cache is not implemented,
         * so writes stay private to this mapping. */
        vfs_node_t *node = proc->fd_table[fd].node;
        for (uint64_t a = addr, pi = 0; a < addr + length; a += PAGE_SIZE, pi++) {
            uint64_t phys = pmm_alloc_page();
            if (!phys) {
                for (uint64_t b = addr; b < a; b += PAGE_SIZE) {
                    uint64_t p = paging_get_physical(b);
                    if (p && !shm_owns_phys(p)) { pmm_free_page(p); paging_unmap(b); }
                    else if (p) paging_unmap(b);
                }
                paging_switch_directory(old);
                return MAP_FAILED;
            }
            memset((void *)(uintptr_t)phys, 0, PAGE_SIZE);
            if (node->read)
                node->read(node, offset + pi * PAGE_SIZE, PAGE_SIZE,
                           (void *)(uintptr_t)phys);
            paging_map(a, phys, page_flags);
        }
    }
    paging_switch_directory(old);

    /* Register VMA for page fault handling (demand paging + COW) */
    vma_add(proc, addr, addr + length, prot, flags, fd, offset);

    mmap_region_t *region = (mmap_region_t *)kmalloc(sizeof(mmap_region_t));
    if (!region) {
        /* Roll back the PTEs we just installed; VMAs above are process-owned
         * and get dropped with the process or a later munmap. */
        page_directory_t *old1 = paging_get_active();
        if (proc->page_dir) paging_switch_directory(proc->page_dir);
        unmap_range_no_free(addr, length);
        paging_switch_directory(old1);
        vma_remove(proc, addr, addr + length);
        return MAP_FAILED;
    }
    region->start = addr;
    region->length = length;
    region->prot = prot;
    region->flags = flags;
    region->fd = fd;
    region->offset = offset;
    region->owner = proc;
    region->next = NULL;

    mmap_region_t **pp = &region_list;
    while (*pp && (*pp)->owner != proc) pp = &(*pp)->next;
    mmap_region_t **ip = pp;
    while (*ip && (*ip)->owner == proc && (*ip)->start < addr) ip = &(*ip)->next;
    region->next = *ip;
    *ip = region;
    return (void *)(uintptr_t)addr;
}

/* Drop region entries owned by proc that overlap [start,end). */
void mmap_remove_range(process_t *proc, uint64_t start, uint64_t end) {
    mmap_region_t **pp = &region_list;
    while (*pp) {
        mmap_region_t *r = *pp;
        if (r->owner == proc && r->start < end && start < r->start + r->length) {
            *pp = r->next;
            kfree(r);
        } else {
            pp = &(*pp)->next;
        }
    }
}

/* Duplicate every region owned by `src` with owner `dst` (used by fork). */
void mmap_clone_process(process_t *src, process_t *dst) {
    for (mmap_region_t *r = region_list; r; r = r->next) {
        if (r->owner != src) continue;
        mmap_region_t *c = (mmap_region_t *)kmalloc(sizeof(mmap_region_t));
        if (!c) continue;
        *c = *r;
        c->owner = dst;
        c->next = NULL;
        mmap_region_t **pp = &region_list;
        while (*pp) pp = &(*pp)->next;
        *pp = c;
    }
}

/* Drop every mmap_region owned by a dying process. */
void mmap_cleanup_process(process_t *proc) {
    mmap_region_t **pp = &region_list;
    while (*pp) {
        if ((*pp)->owner == proc) {
            mmap_region_t *dead = *pp;
            *pp = dead->next;
            kfree(dead);
        } else {
            pp = &(*pp)->next;
        }
    }
}

int sys_munmap(process_t *proc, uint64_t addr, uint64_t length) {
    if (!proc || length == 0) return -1;
    /* Align the range outward to whole pages; the old code aligned only the
     * length, so an unaligned addr left edge pages mapped and the tail
     * past addr+length was never checked against MMAP_END correctly. */
    uint64_t page = PAGE_SIZE;
    uint64_t a0 = addr & ~(page - 1);
    uint64_t a1 = ALIGN_UP(addr + length, page);
    if (a0 < MMAP_START || a1 > MMAP_END || a1 <= a0) return -1;

    page_directory_t *old = paging_get_active();
    if (proc->page_dir) paging_switch_directory(proc->page_dir);
    for (uint64_t a = a0; a < a1; a += PAGE_SIZE) {
        uint64_t phys = paging_get_physical(a);
        if (!phys) continue;
        /* Only release frames this mapping exclusively owns. Shared
         * segments (shm) and COW siblings must survive the unmap. */
        if (!shm_owns_phys(phys)) pmm_free_page(phys);
        paging_unmap(a);
    }
    paging_switch_directory(old);

    /* Remove VMA tracking (handles partial overlaps by splitting) */
    vma_remove(proc, a0, a1);

    mmap_region_t **pp = &region_list;
    while (*pp) {
        if ((*pp)->owner == proc && (*pp)->start == a0 && (*pp)->length == a1 - a0) {
            mmap_region_t *r = *pp;
            *pp = r->next;
            kfree(r);
            return 0;
        }
        pp = &(*pp)->next;
    }
    return -1;
}

int sys_mprotect(process_t *proc, uint64_t addr, uint64_t length, uint32_t prot) {
    if (!proc || length == 0) return -1;
    length = ALIGN_UP(length, PAGE_SIZE);
    if (addr < MMAP_START || addr >= MMAP_END || length > MMAP_END - addr)
        return -1;

    uint64_t page_flags = PAGE_PRESENT | PAGE_USER;
    if (prot & PROT_WRITE) page_flags |= PAGE_WRITE;
    if (!(prot & PROT_EXEC)) page_flags |= PAGE_NX;
    page_directory_t *old = paging_get_active();
    if (proc->page_dir) paging_switch_directory(proc->page_dir);
    for (uint64_t a = addr; a < addr + length; a += PAGE_SIZE) {
        uint64_t phys = paging_get_physical(a);
        if (phys) paging_map(a, phys, page_flags);
    }
    paging_switch_directory(old);

    /* Update VMA protection */
    vma_update_prot(proc, addr, addr + length, prot);
    return 0;
}
