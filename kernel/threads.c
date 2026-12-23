/* Section D7/D11-kernel: clone()-based threads, TLS, CPU affinity.
 *
 * D7  - SYS_CLONE creates a thread inside the CALLER's address space: the new
 *       task shares the caller's page directory (same CR3), its VMA/mmap
 *       bookkeeping and its fd table, but gets its own kernel stack and starts
 *       in ring 3 at the caller-supplied entry with the caller-supplied stack.
 * D11 - per-thread user FS base (set_tls / set_thread_area) restored on every
 *       context switch via threads_on_switch(), plus CPU affinity get/set.
 *
 * Thread slots are process_table entries like any other, but they carry two
 * deliberate differences from fork()ed children:
 *   - ppid is 0, so process_wait() can never reap a thread (reaping would run
 *     process_destroy() on it, which frees the SHARED address space and kills
 *     the whole thread group). Joining a thread is therefore out of scope for
 *     this milestone; the parent observes a thread through shared memory or
 *     signals instead.
 *   - dead threads are reclaimed by thread_reap_sweep() (run from
 *     threads_on_switch() and from the clone slot scan), which releases the
 *     kernel stack, VMA list and mmap list without touching page_dir.
 */
#include "threads.h"
#include "process.h"
#include "scheduler.h"
#include "pmm.h"
#include "pagefault.h"
#include "mmap.h"
#include "smp.h"
#include "rlimit.h"
#include "../include/errno.h"
#include "../include/spinlock.h"
#include "../lib/string.h"
#include "../lib/printf.h"

/* IA32_FS_BASE: the user-mode (ring-3) FS base used for TLS. The kernel keeps
 * its own per-CPU data in GS (see syscall64.c), so FS is free for userspace. */
#define MSR_FS_BASE       0xC0000100

/* Kernel stack geometry, mirroring process.c's stack_alloc_with_guard():
 * one poison guard page below a 16-page contiguous run, top-8 for ABI. */
#define KERNEL_STACK_PAGES (KERNEL_STACK_SIZE / PAGE_SIZE)
#define STACK_GUARD_WORD   0xA5A5A5A5A5A5A5A5UL

/* Thread ids live in their own half of the pid space. process.c hands out
 * pids from its private counter (next_pid++) and that counter can reach any
 * value, so deriving thread tids from "table max + 1" would eventually collide
 * with a pid a later fork() allocates for a live thread. */
#define THREAD_TID_BASE   0x40000000
#define THREAD_TID_LIMIT  0x7FFFFFFF

static inline void threads_wrmsr(uint32_t msr, uint64_t val) {
    uint32_t lo = (uint32_t)val;
    uint32_t hi = (uint32_t)(val >> 32);
    __asm__ __volatile__("wrmsr" : : "c"(msr), "a"(lo), "d"(hi));
}

/* Ring-3 resume path shared with fork(): pops a full registers_t frame from
 * the task's kernel stack and iretq's back to user mode. */
extern void fork_child_iret(void);

/* ---------------------------------------------------------------- reaper -- */

static spinlock_t thread_reap_lock = SPINLOCK_INIT;

/* A thread that called exit() is a ZOMBIE for the short window between
 * scheduler_remove() and the context switch that actually leaves it. Never
 * reclaim its kernel stack while some CPU still runs it. */
static bool thread_is_running_anywhere(process_t *t) {
    for (int i = 0; i < MAX_CPUS; i++)
        if (per_cpu_data[i].current_task == t) return true;
    return process_get_current() == t;
}

/* Release a dead thread's slot. Everything a thread owns privately (kernel
 * stack, VMAs, mmap regions) is freed here; page_dir is deliberately NOT
 * touched: it belongs to the whole thread group and is still in use. */
static void thread_release_slot(process_t *t) {
    scheduler_remove(t);
    if (t->kernel_stack_base) {
        for (int i = 0; i < KERNEL_STACK_PAGES + 1; i++) {
            uint64_t page = t->kernel_stack_base - PAGE_SIZE + (uint64_t)i * PAGE_SIZE;
            if (page) pmm_free_page(page);
        }
    }
    /* Drop this task's reference to the shared address space. The last member
     * of the thread group frees the page directory and every user frame. */
    if (t->mm) {
        address_space_release(t->mm);
        t->mm = NULL;
    }
    t->page_dir = NULL;
    vma_cleanup_process(t);
    mmap_cleanup_process(t);

    t->pid = 0;
    t->ppid = 0;
    t->tid = 0;
    t->tgid = 0;
    t->is_thread = false;
    t->tls_base = 0;
    t->kernel_stack = 0;
    t->kernel_stack_base = 0;
    t->in_queue = 0;
    t->next = NULL;
    t->prev = NULL;
    t->state = PROC_UNUSED;
}

/* Scan the table for dead threads and reclaim them. Guarded by cli() plus a
 * spinlock so two CPUs can never race on the same slot. */
static void thread_reap_sweep(void) {
    uint64_t flags = spin_lock_irqsave(&thread_reap_lock);
    int cap = process_table_capacity();
    for (int i = 0; i < cap; i++) {
        process_t *p = process_table_get(i);
        if (!p || p->state != PROC_ZOMBIE || !p->is_thread) continue;
        if (thread_is_running_anywhere(p)) continue;
        thread_release_slot(p);
    }
    spin_unlock_irqrestore(&thread_reap_lock, flags);
}

/* The sweep walks 256 slots, so the per-switch hook only runs it every
 * THREAD_REAP_INTERVAL switches (and thr_sys_clone reaps on demand). */
#define THREAD_REAP_INTERVAL 64
static uint32_t reap_countdown = 0;

/* Monotonic thread-tid source (threads are bounded by MAX_PROCESSES anyway). */
static pid_t thread_next_tid = THREAD_TID_BASE;

/* --------------------------------------------------------------- clone --- */

static bool thread_alloc_kstack(process_t *t) {
    uint64_t base = pmm_alloc_contiguous(KERNEL_STACK_PAGES + 1);
    if (!base) return false;
    uint64_t *guard = (uint64_t *)(uintptr_t)base;
    for (int i = 0; i < PAGE_SIZE / 8; i++) guard[i] = STACK_GUARD_WORD;
    memset((void *)(uintptr_t)(base + PAGE_SIZE), 0, KERNEL_STACK_SIZE);
    t->kernel_stack_base = base + PAGE_SIZE;
    t->kernel_stack = t->kernel_stack_base + KERNEL_STACK_SIZE;
    t->kernel_stack -= 8;          /* ABI alignment: RSP % 16 == 8 at entry */
    t->stack_guard_reported = false;
    kprintf("[THREADS] tid %u kstack floor=0x%lx\n",
            (unsigned)t->pid, (unsigned long)t->kernel_stack_base);
    return true;
}

int32_t thr_sys_clone(uint64_t flags, uint64_t stack, uint64_t entry, uint64_t a4, uint64_t a5, uint64_t a6) {
    /* flags is accepted and reserved: every clone() call creates a thread in
     * the caller's address space regardless of flag bits. a5/a6 are reserved;
     * a4 is the ring-3 argument (rdi at the new thread's entry). */
    (void)flags; (void)a5; (void)a6;
    uint64_t arg = a4;

    process_t *parent = process_get_current();
    if (!parent || !parent->is_user) {
        kprintf("[THREADS] clone: requires a ring-3 caller\n");
        return -EINVAL;
    }
    if (entry == 0 || stack == 0 || (stack & 0xF) != 0) {
        kprintf("[THREADS] clone: bad entry/stack\n");
        return -EINVAL;
    }
    /* D9: RLIMIT_TASKS caps the live members of a thread group. */
    if (!rlimit_task_allowed(parent)) {
        kprintf("[THREADS] clone: RLIMIT_TASKS reached for '%s'\n", parent->name);
        return -EAGAIN;
    }

    /* Creating a thread switches no page directory, but it does edit the
     * process table, so hold interrupts across the build (same discipline as
     * process_create_user_with_args). */
    uint64_t eflags = read_eflags();
    cli();

    thread_reap_sweep();

    process_t *t = NULL;
    int cap = process_table_capacity();
    for (int i = 0; i < cap; i++) {
        process_t *p = process_table_get(i);
        if (p && p->state == PROC_UNUSED) { t = p; break; }
    }
    if (!t) {
        if (eflags & 0x200) sti();
        kprintf("[THREADS] clone: no free process slots\n");
        return -EAGAIN;
    }

    memset(t, 0, sizeof(*t));
    if (thread_next_tid >= THREAD_TID_LIMIT) thread_next_tid = THREAD_TID_BASE;
    t->pid = thread_next_tid++;
    t->tid = t->pid;
    t->tgid = parent->tgid ? parent->tgid : parent->pid;
    t->ppid = 0;                  /* threads are never reapable children */
    t->is_thread = true;
    t->is_user = 1;
    t->state = PROC_CREATED;
    strncpy(t->name, parent->name, PROCESS_NAME_LEN - 1);
    t->priority = parent->priority;
    t->time_slice = parent->time_slice;
    t->nice = parent->nice;
    t->cpu_affinity = parent->cpu_affinity;

    /* The thread runs in the caller's address space: same page directory, no
     * clone. It also inherits the heap bounds, which are per address space. */
    t->page_dir = parent->page_dir;
    if (!parent->mm && parent->page_dir)
        parent->mm = address_space_create(parent->page_dir);
    t->mm = parent->mm;
    if (t->mm) address_space_retain(t->mm);
    t->heap_start = parent->heap_start;
    t->heap_end = parent->heap_end;

    if (!thread_alloc_kstack(t)) {
        t->state = PROC_UNUSED;
        if (eflags & 0x200) sti();
        kprintf("[THREADS] clone: failed to allocate kernel stack\n");
        return -ENOMEM;
    }

    /* First ring-3 entry. usermode_enter_trampoline hard-codes rdi = user RIP
     * and rsi = user RSP, which leaves no register for the caller's argument,
     * so the thread instead resumes through fork_child_iret (the kernel's
     * ring-3 resume path, same one fork() uses) with a synthetic trap frame:
     * rip = entry, rsp = stack, rdi = arg, every other GPR zero. */
    registers_t *frame = (registers_t *)(t->kernel_stack - sizeof(registers_t));
    memset(frame, 0, sizeof(*frame));
    frame->rdi = arg;
    frame->rip = entry;
    frame->rsp = stack;
    frame->cs = 0x23;              /* user code */
    frame->ss = 0x1B;              /* user data */
    frame->rflags = 0x202;

    t->context.rsp = (uint64_t)frame;
    t->context.rbp = (uint64_t)frame;
    t->context.rip = (uint64_t)fork_child_iret;
    t->context.rflags = 0x202;
    memset(t->context.fpu, 0, sizeof(t->context.fpu));

    /* Shallow fd-table share: both tasks point at the same open files. A
     * close() of a shared fd by one thread while the other is using it is not
     * tracked yet (documented milestone limitation). */
    for (int i = 0; i < MAX_OPEN_FILES; i++)
        t->fd_table[i] = parent->fd_table[i];

    /* VMAs and mmap regions are per-process lists, so the thread gets its own
     * copies: munmap/mprotect by one task must never edit the other's
     * entries. The underlying pages stay shared because page_dir is shared. */
    vma_clone_process(parent, t);
    mmap_clone_process(parent, t);

    t->vtty = parent->vtty;
    t->tls_base = parent->tls_base;
    for (int i = 0; i < RLIMIT_NLIMITS; i++)
        t->rlimits[i] = parent->rlimits[i];
    t->signal_mask = parent->signal_mask;
    for (int i = 0; i < NSIGNALS; i++)
        t->sig_actions[i] = parent->sig_actions[i];

    t->state = PROC_READY;
    scheduler_add(t);

    if (eflags & 0x200) sti();
    kprintf("[THREADS] clone: '%s' tgid %d -> tid %d (entry=0x%llx stack=0x%llx)\n",
            parent->name, parent->tgid ? parent->tgid : parent->pid,
            t->pid, (unsigned long long)entry, (unsigned long long)stack);
    return (int32_t)t->pid;
}

/* ----------------------------------------------------------------- TLS --- */

int32_t thr_sys_set_tls(uint64_t base, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *cur = process_get_current();
    if (!cur) return -EINVAL;
    cur->tls_base = base;
    /* Immediate effect for the calling thread; other threads pick the base up
     * on their next context switch (threads_on_switch). */
    threads_wrmsr(MSR_FS_BASE, base);
    return 0;
}

void threads_on_switch(process_t *next) {
    if (reap_countdown == 0) {
        thread_reap_sweep();
        reap_countdown = THREAD_REAP_INTERVAL;
    } else {
        reap_countdown--;
    }

    if (next && next->is_thread && next->tls_base) {
        threads_wrmsr(MSR_FS_BASE, next->tls_base);
    } else {
        /* Switching away from a thread that had a base: never leave its FS
         * base installed on a task that does not expect it. */
        threads_wrmsr(MSR_FS_BASE, 0);
    }
}

uint64_t threads_tls_base(process_t *p) {
    return p ? p->tls_base : 0;
}

/* ------------------------------------------------------------ affinity --- */

/* affinity targets: pid 0 or negative selects the caller, matching the usual
 * sched_setaffinity() convention. */
static process_t *affinity_target(uint64_t pid) {
    if (pid == 0 || pid > 0x7FFFFFFF) return process_get_current();
    return process_get_by_pid((pid_t)pid);
}

int32_t thr_sys_setaffinity(uint64_t pid, uint64_t mask, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *p = affinity_target(pid);
    if (!p) return -ESRCH;
    /* 0 = no restriction (all CPUs); the scheduler honours the bitmask via its
     * own CPU-allowance check. */
    p->cpu_affinity = mask;
    return 0;
}

int32_t thr_sys_getaffinity(uint64_t pid, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    process_t *p = affinity_target(pid);
    if (!p) return -ESRCH;
    return (int32_t)p->cpu_affinity;
}

/* ----------------------------------------------------------------- boot --- */

void threads_init(void) {
    kprintf("[THREADS] thread subsystem initialized (clone/TLS/affinity)\n");
}