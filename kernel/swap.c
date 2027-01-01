#include "swap.h"
#include "../include/blkdev.h"
#include "gpt.h"
#include "pmm.h"
#include "paging.h"
#include "process.h"
#include "../include/spinlock.h"
#include "../drivers/virtio_blk.h"
#include "../lib/printf.h"
#include "../lib/string.h"

/* swap.c - demand-swap device (C10).
 *
 * Backing store: a GPT partition of Linux-swap type on the first virtio-blk
 * disk (build/data.img partition 1). Slot 0 holds a header; slots 1..N each
 * hold one 4 KiB page, written at partition_first_lba + slot * 8 sectors.
 *
 * Page-out runs from the PMM OOM slow path (after cache reclaim, before the
 * victim kill): anonymous, writable, unshared user pages of the lowest
 * priority processes are written out and their PTEs are left in a "swapped"
 * encoding (present=0, PAGE_SWAP set, slot number in the frame field). The
 * next touch takes a page fault, which reads the slot back in.
 */

#define SWAP_SECTORS_PER_PAGE 8
#define SWAP_BATCH 32          /* pages per page-out attempt */
#define SWAP_MAGIC 0x53574150UL  /* "SWAP" */

typedef struct {
    uint64_t magic;
    uint64_t slot_count;
    uint64_t used_slots;
    uint8_t  pad[512 - 24];
} PACKED swap_header_t;

static bool swap_ready = false;
static uint64_t part_first_lba;
static uint64_t part_slots;
static uint64_t next_slot;          /* bump allocator */
static spinlock_t swap_lock = SPINLOCK_INIT;

static const uint8_t swap_type_guid[16] = {
    0x6d, 0xfd, 0x57, 0x06, 0xab, 0xa4, 0xc4, 0x43,
    0x84, 0xe5, 0x09, 0x33, 0xc8, 0x4b, 0x4f, 0x4f
};

static inline void invlpg_va(uint64_t va) {
    __asm__ __volatile__("invlpg (%0)" :: "r"(va) : "memory");
}

static int swap_disk_read(uint64_t lba, uint32_t count, void *buf) {
    block_device_t *d = blkdev_get("vda");
    if (!d) return -1;
    return blkdev_read(d, lba, count, buf) == 0 ? 0 : -1;
}

static int swap_disk_write(uint64_t lba, uint32_t count, const void *buf) {
    block_device_t *d = blkdev_get("vda");
    if (!d) return -1;
    return blkdev_write(d, lba, count, buf) == 0 ? 0 : -1;
}

/* Scan the GPT on the virtio disk for the Linux-swap partition. */
static bool swap_find_partition(void) {
    uint8_t sec[512];
    if (swap_disk_read(GPT_HEADER_LBA, 1, sec) != 0) return false;
    gpt_header_t *hdr = (gpt_header_t *)sec;
    if (hdr->signature != GPT_SIGNATURE) return false;
    if (hdr->partition_entry_lba == 0 || hdr->partition_entry_size == 0) return false;

    uint32_t entries_per_sec = 512 / hdr->partition_entry_size;
    for (uint32_t i = 0; i < hdr->num_partitions; i++) {
        uint64_t ent_lba = hdr->partition_entry_lba + i / entries_per_sec;
        if (swap_disk_read(ent_lba, 1, sec) != 0) return false;
        gpt_entry_t *e = (gpt_entry_t *)(sec + (i % entries_per_sec) * hdr->partition_entry_size);
        if (e->first_lba == 0) continue;
        if (memcmp(e->type_guid, swap_type_guid, 16) != 0) continue;
        part_first_lba = e->first_lba;
        part_slots = (e->last_lba - e->first_lba + 1) / SWAP_SECTORS_PER_PAGE;
        return part_slots >= 2;
    }
    return false;
}

bool swap_init(void) {
    if (swap_ready) return true;
    if (!swap_find_partition()) {
        kprintf("[SWAP] no swap partition found on virtio-blk\n");
        return false;
    }
    swap_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    if (swap_disk_read(part_first_lba, 1, &hdr) != 0) return false;
    if (hdr.magic != SWAP_MAGIC) {
        /* Fresh partition: install the header. */
        memset(&hdr, 0, sizeof(hdr));
        hdr.magic = SWAP_MAGIC;
        hdr.slot_count = part_slots - 1;
        if (swap_disk_write(part_first_lba, 1, &hdr) != 0) return false;
        kprintf("[SWAP] initialized: %llu slots at LBA %llu\n",
                (unsigned long long)hdr.slot_count,
                (unsigned long long)part_first_lba);
    } else {
        kprintf("[SWAP] found existing swap: %llu slots (%llu used)\n",
                (unsigned long long)hdr.slot_count,
                (unsigned long long)hdr.used_slots);
    }
    spinlock_init(&swap_lock);
    next_slot = 1;
    swap_ready = true;
    return true;
}

bool swap_available(void) { return swap_ready; }

/* Write one page out; returns the slot or 0 when the device is full/failed.
 * The device caps a single request at one sector (size_max=512), so a page
 * moves one sector at a time. */
static uint64_t swap_slot_out(uint64_t phys) {
    uint64_t slot = 0;
    uint64_t flags = spin_lock_irqsave(&swap_lock);
    if (swap_ready && next_slot < part_slots) {
        slot = next_slot;
        uint64_t lba = part_first_lba + slot * SWAP_SECTORS_PER_PAGE;
        const uint8_t *src = (const uint8_t *)(uintptr_t)phys;
        bool ok = true;
        for (uint32_t s = 0; s < SWAP_SECTORS_PER_PAGE; s++) {
            if (swap_disk_write(lba + s, 1, src + (uint64_t)s * 512) != 0) {
                next_slot = slot;   /* slot unusable; keep the bump pointer */
                ok = false;
                break;
            }
        }
        if (ok) { next_slot++; } else { slot = 0; }
    }
    spin_unlock_irqrestore(&swap_lock, flags);
    return slot;
}

static bool swap_slot_in(uint64_t slot, uint64_t phys) {
    if (!swap_ready || slot == 0 || slot >= part_slots) return false;
    uint64_t lba = part_first_lba + slot * SWAP_SECTORS_PER_PAGE;
    uint8_t *dst = (uint8_t *)(uintptr_t)phys;
    for (uint32_t s = 0; s < SWAP_SECTORS_PER_PAGE; s++) {
        if (swap_disk_read(lba + s, 1, dst + (uint64_t)s * 512) != 0)
            return false;
    }
    return true;
}

/* Page-in path (called from the page-fault handler): a swapped PTE is
 * present=0 with PAGE_SWAP set and the slot in the frame field. Restore the
 * saved attributes from the PTE's low bits and map the page back. */
bool swap_page_in(uint64_t fault_addr) {
    if (!swap_ready) return false;
    uint64_t page = fault_addr & ~(PAGE_SIZE - 1);
    uint64_t pte = paging_get_pte_raw(page);
    if (!pte || (pte & PAGE_SWAP) == 0) return false;

    uint64_t slot = (pte >> 12) & 0xFFFFFULL;
    uint64_t flags = pte & 0xFFFULL;
    flags &= ~PAGE_SWAP;
    uint64_t frame = pmm_alloc_page();
    if (!frame) return false;
    if (!swap_slot_in(slot, frame)) {
        pmm_free_page(frame);
        return false;
    }
    paging_map(page, frame, flags | PAGE_PRESENT);
    kprintf("[SWAP] page-in: addr=0x%llx slot=%llu\n",
            (unsigned long long)page, (unsigned long long)slot);
    return true;
}

/* Page-out batch (C1 slow path hook): swap up to want pages from the
 * lowest-priority user processes. Anonymous, writable, present pages that are
 * not COW-shared are eligible. Returns the number of pages written. */
uint32_t swap_out_batch(uint32_t want) {
    if (!swap_ready || want == 0) return 0;
    uint32_t done = 0;
    int dbg_users = 0, dbg_pdes = 0, dbg_ptes = 0, dbg_present = 0;

    int cap = process_table_capacity();
    for (int i = 1; i < cap && done < want; i++) {
        process_t *p = process_table_get(i);
        if (!p || !p->is_user) continue;
        dbg_users++;
        /* PID 1 (init) is never a victim: the kernel copies syscall results
         * into its stack (copy_to_user has no fault fixup), so its pages must
         * stay resident. */
        if (p->pid <= 1) continue;
        if (p->state == PROC_UNUSED || p->state == PROC_DEAD ||
            p->state == PROC_ZOMBIE) continue;
        /* The current process is included: the failing allocation is a
         * demand-page fault inside it, and its cold anonymous pages are the
         * best swap candidates. The faulting page itself is not present, so
         * it never appears in the walk. */

        /* Walk the user page tables through physical pointers: no CR3
         * switch needed, and page contents come from the identity map. */
        uint64_t pml4_phys = p->page_dir ? p->page_dir->pml4_phys : 0;
        if (!pml4_phys) continue;
        uint64_t *pml4 = (uint64_t *)(uintptr_t)pml4_phys;
        for (int i4 = 0; i4 < 512 && done < want; i4++) {
            if (!(pml4[i4] & 1)) continue;
            uint64_t *pdpt = (uint64_t *)(uintptr_t)(pml4[i4] & ~0xFFFULL);
            for (int i3 = 0; i3 < 512 && done < want; i3++) {
                if (!(pdpt[i3] & 1)) continue;
                uint64_t *pd = (uint64_t *)(uintptr_t)(pdpt[i3] & ~0xFFFULL);
                for (int i2 = 0; i2 < 512 && done < want; i2++) {
                    if (!(pd[i2] & 1) || (pd[i2] & 0x80)) continue;
                    uint64_t *pt = (uint64_t *)(uintptr_t)(pd[i2] & ~0xFFFULL);
                    dbg_pdes++;
                    for (int i1 = 0; i1 < 512 && done < want; i1++) {
                        uint64_t pte = pt[i1];
                        dbg_ptes++;
                        if (pte & 1) dbg_present++;
                        if (!(pte & 1) || (pte & PAGE_COW) || !(pte & PAGE_USER))
                            continue;
                        if (!(pte & 2)) continue;          /* must be writable */
                        /* Second-chance: the hardware sets the accessed bit
                         * (0x20) on any use, so a set bit marks a hot page
                         * (live stack, syscall argument buffers...). Give it
                         * another lap and swap only untouched pages. */
                        if (pte & 0x20) {
                            pt[i1] = pte & ~0x20ULL;
                            continue;
                        }
                        uint64_t frame = pte & ~(0xFFFULL | (1ULL << 63));
                        if (pmm_page_refcount(frame) > 1) continue;
                        uint64_t slot = swap_slot_out(frame);
                        if (!slot) return done;
                        /* Leave the attributes in place but clear present and
                         * store the slot in the frame field: page-in reads the
                         * slot back from the low bits and reuses the attrs. */
                        pt[i1] = (slot << 12) | (pte & 0xFFFULL & ~1ULL) | PAGE_SWAP;
                        pmm_unref_page(frame);
                        uint64_t va = ((uint64_t)i4 << 39) | ((uint64_t)i3 << 30) |
                                      ((uint64_t)i2 << 21) | ((uint64_t)i1 << 12);
                        invlpg_va(va);
                        done++;
                    }
                }
            }
        }
    }
    kprintf("[SWAP] batch: users=%d pdes=%d ptes=%d present=%d swapped=%u\n",
              dbg_users, dbg_pdes, dbg_ptes, dbg_present, done);
    if (done) kprintf("[SWAP] swapped out %u pages (slot=%llu/%llu)\n",
                      done, (unsigned long long)next_slot,
                      (unsigned long long)part_slots);
    return done;
}

uint64_t swap_slot_count(void) { return swap_ready ? part_slots - 1 : 0; }