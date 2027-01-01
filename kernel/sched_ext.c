/* Section D2/D10: nice + priority syscall bodies and per-task CPU accounting
 * readout. Declared in sched_ext.h; the syscall table routes SYS_NICE,
 * SYS_GETPRIORITY, SYS_SETPRIORITY and SYS_CPUTIME here.
 *
 * ABI summary (kept non-negative so an errno return is never ambiguous):
 *   nice(inc)          works on and returns the raw nice in [-20,19]
 *                      (higher nice = lower priority, POSIX semantics).
 *   getpriority()      returns the shifted priority P = nice + 20 in [0,40].
 *   setpriority(prio)  takes the SAME shifted P in [0,40] and sets nice = P-20,
 *                      so a get/set round-trips. The raw nice is clamped to
 *                      [-20,19]. Effective dynamic priority stays owned by the
 *                      multilevel scheduler (D1); this only moves nice.
 */
#include "sched_ext.h"
#include "process.h"
#include "syscall.h"
#include "../lib/printf.h"

/* nice() low/high bounds. */
#define NICE_MIN (-20)
#define NICE_MAX (19)
/* Syscall-facing priority scale: P = nice + 20; 0 = strongest, 40 = weakest. */
#define PRIO_SHIFT (20)

void sched_ext_init(void) {
    kprintf("[SCHED] nice/priority syscalls ready\n");
}

/* Resolve a (which, who) selector to a live process. Only PRIO_PROCESS (which
 * == 0) is supported; who == 0 means the current task, otherwise a pid.
 * Returns NULL when the selector does not name a live process. */
static process_t *sched_pick(uint64_t which, uint64_t who) {
    if (which != 0) return NULL;                 /* only PRIO_PROCESS here */
    if (who == 0) return process_get_current();
    int cap = process_table_capacity();
    for (int i = 0; i < cap; i++) {
        process_t *p = process_table_get(i);
        if (p && p->state != PROC_UNUSED && p->pid == (pid_t)who) return p;
    }
    return NULL;
}

int32_t sched_sys_nice(uint64_t inc, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2;(void)a3;(void)a4;(void)a5;(void)a6;
    process_t *cur = process_get_current();
    if (!cur) return -EINVAL;

    /* POSIX nice(inc) ADDS inc: positive makes the task nicer (lower priority),
     * negative (privileged) makes it more aggressive. inc==0 is a pure read. */
    int nn = cur->nice + (int)(int32_t)inc;
    if (nn < NICE_MIN) nn = NICE_MIN;
    if (nn > NICE_MAX) nn = NICE_MAX;
    cur->nice = nn;
    return nn;                                   /* new nice, may be negative */
}

int32_t sched_sys_getpriority(uint64_t which, uint64_t who, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6;
    process_t *p = sched_pick(which, who);
    if (!p) return (which != 0) ? -EINVAL : -ESRCH;
    return (int32_t)(p->nice + PRIO_SHIFT);      /* shifted priority, 0..40 */
}

int32_t sched_sys_setpriority(uint64_t which, uint64_t who, uint64_t prio, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4;(void)a5;(void)a6;
    if (which != 0) return -EINVAL;
    process_t *p = sched_pick(which, who);
    if (!p) return -ESRCH;
    if (!p->is_user) return -EPERM;              /* kernel threads off limits */

    /* Accept the shifted scale (0..40) so it mirrors getpriority's return;
     * an out-of-range value clamps rather than wrapping. */
    uint64_t v = prio;
    if (v > (uint64_t)(NICE_MAX - NICE_MIN)) v = (uint64_t)(NICE_MAX - NICE_MIN);
    int nn = (int)v - PRIO_SHIFT;                /* v 0..39 -> nice -20..19 */
    if (nn < NICE_MIN) nn = NICE_MIN;
    if (nn > NICE_MAX) nn = NICE_MAX;
    p->nice = nn;
    /* p->priority is derived from nice by the D1 multilevel scheduler; leave it
     * to that owner rather than racing its formula. */
    return 0;
}

int32_t sched_sys_cputime(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2;(void)a3;(void)a4;(void)a5;(void)a6;
    process_t *cur = process_get_current();
    if (!cur) return -EINVAL;

    if (a1 == 1) {
        kprintf("[CPU] pid=%u '%s' cpu=%llums ticks=%llu nice=%d prio=%u\n",
                (uint32_t)cur->pid, cur->name,
                cur->cpu_time_ms, cur->cpu_ticks,
                cur->nice, cur->priority);
    }
    return (int32_t)cur->cpu_time_ms;
}

bool sched_cpu_allowed(process_t *p, int cpu) {
    if (!p) return false;
    if (p->cpu_affinity == 0) return true;        /* 0 = all CPUs allowed */
    if (cpu < 0 || cpu >= 64) return false;       /* no such CPU bit */
    return ((p->cpu_affinity >> cpu) & 1u) != 0;
}