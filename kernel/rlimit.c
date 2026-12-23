/* Section D9: resource limits (memory, files, CPU, tasks).
 *
 * One 64-bit value per resource lives in process_t::rlimits[] (indexed by
 * RLIMIT_*). A value of 0 means "unlimited" everywhere in this file, so a
 * subsystem that only wants to enforce some of the four limits can leave the
 * others at 0.
 *
 * Memory accounting is deliberately coarse: the ELF loader and mmap keep their
 * VMA lists private to their own translation units, so the user half of the
 * address space is measured by walking the process's page directory in 2 MiB
 * steps and counting the windows that are mapped. That over-counts a mapping
 * that only touches part of a window, which errs on the safe side for a limit
 * check and is far cheaper than touching every 4 KiB PTE.
 */
#include "rlimit.h"
#include "process.h"
#include "paging.h"
#include "security.h"
#include "syscall.h"          /* EINVAL/EFAULT */
#include "../lib/printf.h"

/* User address-space bounds the VMA scan walks (pagefault.h keeps the same
 * numbers; they are re-declared here so this file stays standalone). */
#define RLIMIT_SCAN_MIN 0x40000000ULL
#define RLIMIT_SCAN_MAX 0xC0000000ULL
#define RLIMIT_SCAN_STEP (2ULL * 1024 * 1024)

/* Defaults seeded into every process. FILES matches the kernel's fd table
 * size so getrlimit reports a number that is actually achievable; CPU is left
 * unlimited until the scheduler's cpu_time_ms accounting is wired up. */
#define RLIMIT_CPU_DEFAULT     0
#define RLIMIT_FILES_DEFAULT   ((uint64_t)MAX_OPEN_FILES)
#define RLIMIT_MEMORY_DEFAULT  (512ULL * 1024 * 1024)
#define RLIMIT_TASKS_DEFAULT   64

void rlimit_defaults(process_t *p) {
    if (!p) return;
    p->rlimits[RLIMIT_CPU]    = RLIMIT_CPU_DEFAULT;
    p->rlimits[RLIMIT_FILES]  = RLIMIT_FILES_DEFAULT;
    p->rlimits[RLIMIT_MEMORY] = RLIMIT_MEMORY_DEFAULT;
    p->rlimits[RLIMIT_TASKS]  = RLIMIT_TASKS_DEFAULT;
}

void rlimit_inherit(process_t *dst, const process_t *src) {
    if (!dst || !src) return;
    for (int i = 0; i < RLIMIT_NLIMITS; i++) {
        dst->rlimits[i] = src->rlimits[i];
    }
}

/* Bytes of user address space this process currently has mapped, plus its
 * heap. Returns 0 for kernel tasks (no address space of their own). */
static uint64_t rlimit_used_bytes(process_t *p) {
    if (!p) return 0;

    uint64_t bytes = 0;
    if (p->heap_end > p->heap_start) {
        bytes += p->heap_end - p->heap_start;
    }

    if (!p->page_dir) return bytes;

    for (uint64_t va = RLIMIT_SCAN_MIN; va < RLIMIT_SCAN_MAX; va += RLIMIT_SCAN_STEP) {
        if (paging_get_physical_in_dir(p->page_dir, va) != 0) {
            bytes += RLIMIT_SCAN_STEP;
        }
    }
    return bytes;
}

static int rlimit_open_fds(process_t *p) {
    int open = 0;
    for (int i = 0; i < MAX_OPEN_FILES; i++) {
        if (p->fd_table[i].in_use) open++;
    }
    return open;
}

/* Live members of p's thread group (p itself included). */
static int rlimit_thread_group_count(process_t *p) {
    int cap = process_table_capacity();
    pid_t group = (p->tgid != 0) ? p->tgid : p->pid;
    int live = 0;

    for (int i = 0; i < cap; i++) {
        process_t *q = process_table_get(i);
        if (!q) continue;
        if (q->state == PROC_UNUSED || q->state == PROC_DEAD ||
            q->state == PROC_ZOMBIE) continue;
        pid_t q_group = (q->tgid != 0) ? q->tgid : q->pid;
        if (q_group == group) live++;
    }
    return live;
}

void rlimit_init(void) {
    /* PID 1 (and any other process already alive at PHASE2) gets defaults
     * immediately. Processes created later rely on rlimit_defaults() being
     * called from the creation path. A slot whose FILES limit is already
     * non-zero was seeded (or explicitly set) before this phase ran and is
     * left alone. */
    int cap = process_table_capacity();
    int seeded = 0;
    for (int i = 0; i < cap; i++) {
        process_t *p = process_table_get(i);
        if (!p) continue;
        if (p->state == PROC_UNUSED) continue;
        if (p->rlimits[RLIMIT_FILES] != 0) continue;   /* already seeded */
        rlimit_defaults(p);
        seeded++;
    }

    kprintf("[RLIMIT] init: seeded %d live process(es) with cpu=%d files=%d memory=%dMiB tasks=%d\n",
            seeded,
            (int)RLIMIT_CPU_DEFAULT,
            (int)RLIMIT_FILES_DEFAULT,
            (int)(RLIMIT_MEMORY_DEFAULT / (1024 * 1024)),
            (int)RLIMIT_TASKS_DEFAULT);
}

int32_t rl_sys_getrlimit(uint64_t which, uint64_t buf, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6;
    if (which >= (uint64_t)RLIMIT_NLIMITS) return -EINVAL;

    process_t *p = process_get_current();
    if (!p) return -EINVAL;
    if (buf == 0) return -EFAULT;
    if (!is_user_range((const void *)(uintptr_t)buf, sizeof(struct rlimit))) return -EFAULT;

    /* The kernel keeps a single value per resource, so cur and max report the
     * same number: there is no soft/hard split to preserve (cur > max
     * clamping is out of scope). */
    struct rlimit out;
    out.cur = p->rlimits[which];
    out.max = p->rlimits[which];

    if (copy_to_user((void *)(uintptr_t)buf, &out, sizeof(out)) != 0) return -EFAULT;
    return 0;
}

int32_t rl_sys_setrlimit(uint64_t which, uint64_t buf, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6;
    if (which >= (uint64_t)RLIMIT_NLIMITS) return -EINVAL;

    process_t *p = process_get_current();
    if (!p) return -EINVAL;
    if (buf == 0) return -EFAULT;
    if (!is_user_range((const void *)(uintptr_t)buf, sizeof(struct rlimit))) return -EFAULT;

    struct rlimit in;
    if (copy_from_user(&in, (const void *)(uintptr_t)buf, sizeof(in)) != 0) return -EFAULT;

    /* No cur/max split exists in the kernel, so the effective value is the
     * caller's current limit; max is accepted but only reported back. */
    uint64_t value = (in.cur != 0) ? in.cur : in.max;
    p->rlimits[which] = value;
    return 0;
}

bool rlimit_fd_allowed(process_t *p) {
    if (!p) return false;
    uint64_t limit = p->rlimits[RLIMIT_FILES];
    if (limit == 0) return true;              /* unlimited */
    return (uint64_t)rlimit_open_fds(p) < limit;
}

bool rlimit_task_allowed(process_t *p) {
    if (!p) return false;
    uint64_t limit = p->rlimits[RLIMIT_TASKS];
    if (limit == 0) return true;              /* unlimited */
    return (uint64_t)rlimit_thread_group_count(p) < limit;
}

bool rlimit_memory_allowed(process_t *p, uint64_t extra_bytes) {
    if (!p) return false;
    uint64_t limit = p->rlimits[RLIMIT_MEMORY];
    if (limit == 0) return true;              /* unlimited */

    uint64_t used = rlimit_used_bytes(p);
    if (used > limit) return false;           /* already over: deny growth */
    if (extra_bytes > limit - used) return false;
    return true;
}

bool rlimit_cpu_exceeded(process_t *p) {
    if (!p) return false;
    uint64_t limit = p->rlimits[RLIMIT_CPU];
    if (limit == 0) return false;             /* unlimited / not enforced */

    /* cpu_time_ms is maintained by the scheduler tick; it is 0 until that
     * accounting is wired up, which simply reports "no CPU used yet". */
    uint64_t seconds = p->cpu_time_ms / 1000;
    return seconds >= limit;
}