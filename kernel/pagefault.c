#include "pagefault.h"
#include "paging.h"
#include "pmm.h"
#include "process.h"
#include "heap.h"
#include "swap.h"
#include "shm.h"
#include "spinlock.h"
#include "../lib/printf.h"
#include "../lib/string.h"

#define PAGE_SIZE 4096

/* Page fault error code bits */
#define PF_PRESENT    (1 << 0)  /* Page present (protection violation) */
#define PF_WRITE      (1 << 1)  /* Write access */
#define PF_USER       (1 << 2)  /* User-mode access */
#define PF_RSVD       (1 << 3)  /* Reserved bit set */
#define PF_INSTR      (1 << 4)  /* Instruction fetch */

/* Memory protection flags (from mmap.h) */
#define PROT_READ   0x1
#define PROT_WRITE  0x2
#define PROT_EXEC   0x4
#define PROT_NONE   0x0

/* mmap flags */
#define MAP_SHARED    0x01
#define MAP_PRIVATE   0x02
#define MAP_FIXED     0x10
#define MAP_ANONYMOUS 0x20

/* User address space bounds */
#define USER_ADDR_MIN 0x40000000ULL
/* USER_STACK_TOP, USER_STACK_SIZE, USER_STACK_BOTTOM from process.h */
#define GUARD_PAGE_ADDR (USER_STACK_BOTTOM - PAGE_SIZE)

/* VMA tracking for demand paging and COW */
typedef struct vma_entry {
    uint64_t start;
    uint64_t end;
    uint32_t prot;
    uint32_t flags;
    int fd;
    uint64_t offset;
    process_t *owner;   /* VMAs are per-address-space */
    bool cow;
    struct vma_entry *next;
} vma_entry_t;

static vma_entry_t *vma_list = NULL;
static spinlock_t vma_list_lock = SPINLOCK_INIT;
static void vma_release_shm(process_t *proc, const vma_entry_t *v);

void pagefault_init(void) {
    vma_list = NULL;
    kprintf("[PAGEFAULT] Page fault handler initialized with COW support\n");
}

/* Add a VMA entry for tracking mappings */
void vma_add(process_t *proc, uint64_t start, uint64_t end, uint32_t prot, uint32_t flags, int fd, uint64_t offset) {
    vma_entry_t *vma = (vma_entry_t *)kmalloc(sizeof(vma_entry_t));
    if (!vma) {
        kprintf("[VMA] kmalloc failed for 0x%llx-0x%llx\n",
                (unsigned long long)start, (unsigned long long)end);
        return;
    }
    vma->start = start;
    vma->end = end;
    vma->prot = prot;
    vma->flags = flags;
    vma->fd = fd;
    vma->offset = offset;
    vma->owner = proc;
    vma->cow = (flags & MAP_PRIVATE) && (prot & PROT_WRITE);
    vma->next = NULL;

    uint64_t flags_irq = spin_lock_irqsave(&vma_list_lock);
    vma_entry_t **pp = &vma_list;
    while (*pp && ((*pp)->start < start || ((*pp)->start == start && (*pp)->owner != proc)))
        pp = &(*pp)->next;
    vma->next = *pp;
    *pp = vma;
    spin_unlock_irqrestore(&vma_list_lock, flags_irq);
}

/* Duplicate every VMA owned by `src` with owner `dst` (used by fork).
 * Shm-backed VMAs share the same segment, so each clone takes a reference. */
void vma_clone_process(process_t *src, process_t *dst) {
    uint64_t flags_irq = spin_lock_irqsave(&vma_list_lock);
    for (vma_entry_t *v = vma_list; v; v = v->next) {
        if (v->owner != src) continue;
        vma_entry_t *c = (vma_entry_t *)kmalloc(sizeof(vma_entry_t));
        if (!c) continue;
        *c = *v;
        c->owner = dst;
        c->next = NULL;
        vma_entry_t **pp = &vma_list;
        while (*pp) pp = &(*pp)->next;
        *pp = c;
        if (v->fd >= 0) {
            int shmid = get_shmid_from_fd(dst, v->fd);
            if (shmid >= 0) {
                shm_segment_t *segs = shm_get_segments();
                if (segs && shmid < SHM_MAX_SEGMENTS && segs[shmid].in_use)
                    segs[shmid].ref_count++;
            }
        }
    }
    spin_unlock_irqrestore(&vma_list_lock, flags_irq);
}

void vma_cleanup_process(process_t *proc) {
    uint64_t flags_irq = spin_lock_irqsave(&vma_list_lock);
    vma_entry_t **pp = &vma_list;
    while (*pp) {
        if ((*pp)->owner == proc) {
            vma_release_shm(proc, *pp);
            vma_entry_t *dead = *pp;
            *pp = dead->next;
            kfree(dead);
        } else {
            pp = &(*pp)->next;
        }
    }
    spin_unlock_irqrestore(&vma_list_lock, flags_irq);
}

/* Remove a VMA entry */
void vma_remove(process_t *proc, uint64_t start, uint64_t end) {
    uint64_t flags_irq = spin_lock_irqsave(&vma_list_lock);
    vma_entry_t **pp = &vma_list;
    while (*pp) {
        vma_entry_t *v = *pp;
        if (v->owner != proc || v->end <= start || v->start >= end) {
            pp = &(*pp)->next;
            continue;
        }
        if (v->start >= start && v->end <= end) {
            vma_release_shm(proc, v);
            *pp = v->next;
            kfree(v);
            continue;
        }
        if (v->start < start && v->end > end) {
            /* Middle overlap: split into head + tail */
            vma_entry_t *tail = (vma_entry_t *)kmalloc(sizeof(vma_entry_t));
            if (!tail) { pp = &(*pp)->next; continue; }
            *tail = *v;
            tail->start = end;
            tail->next = v->next;
            v->end = start;
            v->next = tail;
            pp = &tail->next;
            continue;
        }
        if (v->start < start) v->end = start;        /* trim head */
        else v->start = end;                          /* trim tail */
        pp = &(*pp)->next;
    }
    spin_unlock_irqrestore(&vma_list_lock, flags_irq);
}

/* Update VMA protection (for mprotect) */
void vma_update_prot(process_t *proc, uint64_t start, uint64_t end, uint32_t prot) {
    /* The old code only matched exact ranges: mprotect() over a subrange
     * silently did nothing, leaving stale PROT_WRITE|cow permissions that
     * COW faults then honored. Update every overlapping VMA. */
    uint64_t flags_irq = spin_lock_irqsave(&vma_list_lock);
    vma_entry_t *vma = vma_list;
    while (vma) {
        if (vma->owner == proc && vma->start < end && start < vma->end) {
            vma->prot = prot;
            vma->cow = (vma->flags & MAP_PRIVATE) && (prot & PROT_WRITE);
        }
        vma = vma->next;
    }
    spin_unlock_irqrestore(&vma_list_lock, flags_irq);
}

/* Find VMA containing address */
/* If v->fd is an shm descriptor, drop the segment reference acquired at
 * mmap time. The PTEs themselves are unmapped by the caller. */
static void vma_release_shm(process_t *proc, const vma_entry_t *v) {
    if (v->fd < 0) return;
    int shmid = get_shmid_from_fd(proc, v->fd);
    if (shmid >= 0) shm_release_ref(shmid);
}

static vma_entry_t *vma_find(uint64_t addr) {
    process_t *cur = process_get_current();
    uint64_t flags_irq = spin_lock_irqsave(&vma_list_lock);
    vma_entry_t *v = vma_list;
    while (v) {
        if (v->owner == cur && addr >= v->start && addr < v->end) {
            spin_unlock_irqrestore(&vma_list_lock, flags_irq);
            return v;
        }
        v = v->next;
    }
    spin_unlock_irqrestore(&vma_list_lock, flags_irq);
    return NULL;
}

/* Handle copy-on-write fault */
static int handle_cow_fault(vma_entry_t *vma, uint64_t fault_addr, uint64_t error_code) {
    if (!(error_code & PF_WRITE)) return -1;  /* Not a write fault */
    if (!vma->cow) return -1;                 /* Not a COW mapping */

    uint64_t page_addr = fault_addr & ~(PAGE_SIZE - 1);
    uint64_t phys = paging_get_physical(page_addr);
    if (!phys) return -1;

    /* Allocate new page */
    uint64_t new_phys = pmm_alloc_page();
    if (!new_phys) return -1;

    /* Copy content */
    memcpy((void *)(uintptr_t)new_phys, (void *)(uintptr_t)phys, PAGE_SIZE);

    /* Remap with write permission */
    uint64_t page_flags = PAGE_PRESENT | PAGE_USER | PAGE_WRITE;
    if (!(vma->prot & PROT_EXEC)) page_flags |= PAGE_NX;
    paging_map(page_addr, new_phys, page_flags);

    /* Free the old frame only if no shared segment owns it; shm frames
     * may be mapped into several processes and must not be released here. */
    if (!shm_owns_phys(phys)) pmm_free_page(phys);

    kprintf("[PAGEFAULT] COW: addr=0x%llx new_phys=0x%llx\n", (unsigned long long)fault_addr, (unsigned long long)new_phys);
    return 0;
}

/* Handle demand paging (lazy allocation) */
static int handle_demand_page(vma_entry_t *vma, uint64_t fault_addr, uint64_t error_code) {
    /* Reject accesses the VMA does not permit instead of silently handing
     * out a fresh writable page on every write fault (the old code ignored
     * error_code, so a write to a read-only mapping leaked frames forever). */
    if ((error_code & PF_WRITE) && !(vma->prot & PROT_WRITE)) return -1;
    if ((error_code & PF_INSTR) && !(vma->prot & PROT_EXEC)) return -1;
    if (!(error_code & (PF_WRITE | PF_INSTR)) && !(vma->prot & PROT_READ) &&
        !(vma->prot & PROT_WRITE)) return -1;
    uint64_t page_addr = fault_addr & ~(PAGE_SIZE - 1);
    uint64_t phys = pmm_alloc_page();
    if (!phys) return -1;

    memset((void *)(uintptr_t)phys, 0, PAGE_SIZE);

    uint64_t page_flags = PAGE_PRESENT | PAGE_USER;
    if (vma->prot & PROT_WRITE) page_flags |= PAGE_WRITE;
    if (!(vma->prot & PROT_EXEC)) page_flags |= PAGE_NX;

    paging_map(page_addr, phys, page_flags);
    return 0;
}

/* Handle stack growth (guard page) */
static int handle_stack_growth(uint64_t fault_addr, uint64_t error_code) {
    if (fault_addr < USER_STACK_BOTTOM) return -1;
    if (fault_addr >= USER_STACK_TOP) return -1;
    if (!(error_code & PF_WRITE)) return -1;  /* Stack growth only on write */

    /* Allocate the faulting page */
    uint64_t page_addr = fault_addr & ~(PAGE_SIZE - 1);
    uint64_t phys = pmm_alloc_page();
    if (!phys) return -1;

    memset((void *)(uintptr_t)phys, 0, PAGE_SIZE);
    paging_map(page_addr, phys, PAGE_PRESENT | PAGE_WRITE | PAGE_USER | PAGE_NX);

    kprintf("[PAGEFAULT] Stack growth: addr=0x%llx\n", (unsigned long long)fault_addr);
    return 0;
}

/* Page fault handler - called from ISR */
void pagefault_handler(registers_t *regs) {
    uint64_t fault_addr;
    __asm__ __volatile__("mov %%cr2, %0" : "=r"(fault_addr));
    uint64_t error_code = regs->err_code;

    /* Ignore kernel-mode faults for now (panic) */
    if (!(error_code & PF_USER)) {
        kprintf("[PAGEFAULT] KERNEL PAGE FAULT!\n");
        kprintf("[PAGEFAULT]   fault_addr=0x%llx\n", (unsigned long long)fault_addr);
        kprintf("[PAGEFAULT]   error_code=0x%llx\n", (unsigned long long)error_code);
        kprintf("[PAGEFAULT]   rip=0x%llx\n", (unsigned long long)regs->rip);
        kprintf("[PAGEFAULT]   cs=0x%llx\n", (unsigned long long)regs->cs);
        kprintf("[PAGEFAULT]   rflags=0x%llx\n", (unsigned long long)regs->rflags);
        kprintf("[PAGEFAULT]   rsp=0x%llx\n", (unsigned long long)regs->rsp);
        kprintf("[PAGEFAULT]   PF_PRESENT=%d PF_WRITE=%d PF_USER=%d PF_RSVD=%d PF_INSTR=%d\n",
                (error_code & PF_PRESENT) != 0,
                (error_code & PF_WRITE) != 0,
                (error_code & PF_USER) != 0,
                (error_code & PF_RSVD) != 0,
                (error_code & PF_INSTR) != 0);
        
        process_t *proc = process_get_current();
        if (proc) {
            kprintf("[PAGEFAULT]   current process: '%s' (pid=%d)\n", proc->name, proc->pid);
        }

        /* Persist crash dump & render on-screen panic dump (for laptops without COM1) */
        {
            extern void crash_dump_save(const char *msg, registers_t *regs);
            extern void fbcon_clear(void);
            extern void fbcon_set_color(uint32_t fg, uint32_t bg);
            extern void fbcon_write(const char *s);
            extern void fb_flush(void);
            crash_dump_save("KERNEL PAGE FAULT", regs);
            char scr[320];
            snprintf(scr, sizeof(scr),
                     "\n=== MYOS KERNEL PAGE FAULT ===\n"
                     "fault_addr : 0x%llx\n"
                     "error_code : 0x%llx\n"
                     "rip        : 0x%llx\n"
                     "process    : %s (pid=%d)\n"
                     "System halted.\n",
                     (unsigned long long)fault_addr,
                     (unsigned long long)error_code,
                     (unsigned long long)regs->rip,
                     proc ? proc->name : "kernel",
                     proc ? proc->pid : 0);
            fbcon_set_color(0x00FFFFFFu, 0x007F1D1Du);
            fbcon_clear();
            fbcon_write(scr);
            {
                extern size_t printk_tail(char *out, size_t max_bytes, int max_lines);
                static char tail_buf[2048];
                if (printk_tail(tail_buf, sizeof(tail_buf), 20) > 0) {
                    fbcon_write("\n--- Last 20 kernel log lines ---\n");
                    fbcon_write(tail_buf);
                }
            }
            fb_flush();
        }
        
        /* Try to disassemble the faulting instruction (only if plausible kernel text) */
        if (regs->rip >= 0x100000ULL && regs->rip < 0x40000000ULL) {
            kprintf("[PAGEFAULT] Faulting instruction bytes: ");
            uint8_t *insn = (uint8_t*)regs->rip;
            for (int i = 0; i < 16; i++) {
                kprintf("%02x ", insn[i]);
            }
            kprintf("\n");
        }
        
        for (;;) hlt();
    }

    /* Check if it's in user address space */
    if (fault_addr < USER_ADDR_MIN) {
        process_t *cur = process_get_current();
        kprintf("[PAGEFAULT] SIGSEGV below user space: pid=%d '%s' rip=0x%llx addr=0x%llx\n",
                cur ? cur->pid : -1, cur ? cur->name : "?",
                (unsigned long long)regs->rip, (unsigned long long)fault_addr);
        if (cur) {
            kprintf("[PAGEFAULT]   rax=0x%llx rbx=0x%llx rcx=0x%llx rdx=0x%llx rsi=0x%llx rdi=0x%llx\n",
                    (unsigned long long)regs->rax, (unsigned long long)regs->rbx,
                    (unsigned long long)regs->rcx, (unsigned long long)regs->rdx,
                    (unsigned long long)regs->rsi, (unsigned long long)regs->rdi);
            if (regs->rip >= USER_ADDR_MIN && regs->rip <= USER_STACK_TOP) {
                kprintf("[PAGEFAULT]   insn:");
                uint8_t *insn = (uint8_t *)(uintptr_t)regs->rip;
                /* SMAP: reading a user page from the kernel needs the
                 * stac/clac window, exactly like copy_from_user. */
                stac();
                for (int i = 0; i < 8; i++) kprintf(" %02x", insn[i]);
                clac();
                kprintf("\n");
            }
        }
        process_kill(process_get_current()->pid, 11);  /* SIGSEGV */
        return;
    }

    /* Swap page-in (C10): a not-present PTE carrying PAGE_SWAP is a page the
     * OOM path wrote to the swap device. Restore it before anything else
     * decides the fault is fatal. */
    {
        uint64_t swap_page = fault_addr & ~(PAGE_SIZE - 1);
        uint64_t swap_pte = paging_get_pte_raw(swap_page);
        if (swap_pte && (swap_pte & PAGE_SWAP) && swap_page_in(swap_page))
            return;
    }

    /* Copy-on-write (fork): a write to a shared PAGE_COW leaf copies the
     * frame and drops the COW marker, leaving the other mappings intact. */
    if (error_code & PF_WRITE) {
        uint64_t cow_page = fault_addr & ~(PAGE_SIZE - 1);
        uint64_t cow_phys = paging_get_physical(cow_page);
        if (cow_phys) {
            uint64_t cow_attrs = paging_get_attrs(cow_page);
            if (cow_attrs & PAGE_COW) {
                vma_entry_t *svma = vma_find(fault_addr);
                if (svma && (svma->flags & MAP_SHARED) && (svma->prot & PROT_WRITE)) {
                    uint64_t new_flags = (cow_attrs & ~PAGE_COW) | PAGE_WRITE;
                    paging_map(cow_page, cow_phys, new_flags);
                    return;
                }
                uint64_t np = pmm_alloc_page();
                if (!np) {
                    process_t *cur = process_get_current();
                    kprintf("[PAGEFAULT] COW copy out of memory for pid=%d '%s'\n",
                            cur ? cur->pid : -1, cur ? cur->name : "?");
                    process_kill(process_get_current()->pid, 11);
                    return;
                }
                memcpy((void *)(uintptr_t)np, (void *)(uintptr_t)cow_phys, PAGE_SIZE);
                uint64_t new_flags = (cow_attrs & ~PAGE_COW) | PAGE_WRITE;
                paging_map(cow_page, np, new_flags);
                pmm_unref_page(cow_phys);
                kprintf("[PAGEFAULT] COW fork copy: addr=0x%llx\n",
                        (unsigned long long)fault_addr);
                return;
            }
        }
    }

    /* Handle stack guard page / growth */
    if (fault_addr >= USER_STACK_BOTTOM && fault_addr < USER_STACK_TOP) {
        if (handle_stack_growth(fault_addr, error_code) == 0) return;
    }

    /* Check VMA list for this address */
    vma_entry_t *vma = vma_find(fault_addr);
    if (vma) {
        /* Try COW first */
        if (handle_cow_fault(vma, fault_addr, error_code) == 0) return;

        /* Try demand paging */
        if (handle_demand_page(vma, fault_addr, error_code) == 0) return;
    }

    /* Check for shared memory mappings */
    extern shm_segment_t *shm_get_segments(void);
    shm_segment_t *segments = shm_get_segments();
    for (int i = 0; i < SHM_MAX_SEGMENTS; i++) {
        if (segments[i].in_use) {
            uint64_t shm_virt_base = 0xC0000000ULL + (uint64_t)i * 0x100000;
            uint64_t shm_virt_end = shm_virt_base + segments[i].size;
            if (fault_addr >= shm_virt_base && fault_addr < shm_virt_end) {
                /* Only attach segments this process actually opened: the
                 * fixed 0xC0000000 window is global, so without an ownership
                 * check any process could map (RW) another's segment. */
                process_t *cur = process_get_current();
                bool owned = false;
                if (cur) {
                    for (int fd = 0; fd < MAX_OPEN_FILES; fd++) {
                        if (cur->fd_table[fd].in_use &&
                            get_shmid_from_fd(cur, fd) == i) { owned = true; break; }
                    }
                }
                if (!owned) return;
                /* Map the shared memory page */
                uint64_t page_offset = (fault_addr - shm_virt_base) & ~(PAGE_SIZE - 1);
                uint64_t phys = segments[i].phys_addr + page_offset;
                paging_map(fault_addr & ~(PAGE_SIZE - 1), phys, PAGE_PRESENT | PAGE_WRITE | PAGE_USER);
                return;
            }
        }
    }

    /* Unhandled fault - send SIGSEGV */
    {
        process_t *fc = process_get_current();
        kprintf("[PAGEFAULT] Unhandled fault at 0x%llx (error=0x%llx) pid=%d '%s' rip=0x%llx, killing process\n",
                (unsigned long long)fault_addr, (unsigned long long)error_code,
                fc ? fc->pid : -1, fc ? fc->name : "?",
                (unsigned long long)regs->rip);
    }
    process_kill(process_get_current()->pid, 11);  /* SIGSEGV */
}