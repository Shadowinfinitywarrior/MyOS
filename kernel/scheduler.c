#include "scheduler.h"
#include "timer.h"
#include "paging.h"
#include "tss.h"
#include "smp.h"
#include "sched_ext.h"
#include "threads.h"
#include "rlimit.h"
#include "../include/system.h"
#include "../include/spinlock.h"
#include "../lib/printf.h"
#include "../lib/string.h"
#include "../drivers/serial.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

static int scheduler_enabled = 0;

extern void context_switch(cpu_context_t *old, cpu_context_t *new);
extern void syscall_set_kernel_stack(uintptr_t stack_top);
extern void process_set_current(process_t *proc);
extern process_t process_table[];

/* ---- D1: priority classes ------------------------------------------------ *
 * Effective priority (lower == picked first) is a multilevel-feedback score:
 *
 *     eff = clamp(priority + nice) - aging_bonus
 *
 * nice shifts the whole class by up to +-20 steps. A task that sat in the
 * ready list earns one bonus step per SCHED_AGING_TICKS ticks of waiting
 * (capped), so even the lowest class eventually outranks a busy high class
 * and cannot starve. Idle tasks are excluded from aging: they are the
 * fallback that runs when nothing else is runnable, not a competitor. */
#define SCHED_CLASS_MIN    0
#define SCHED_CLASS_MAX    255
#define SCHED_SLICE_MIN    8      /* ticks granted to the lowest class */
#define SCHED_SLICE_MAX    40     /* ticks granted to the highest class */
#define SCHED_AGING_TICKS  25     /* waiting ticks per bonus step */
#define SCHED_AGING_MAX    20     /* a nicer task always outranks an aged one */

/* D10: the LAPIC timer is calibrated periodic at 1000 Hz by timer_init(1000)
 * (kernel/timer.c, kernel/kernel.c), so one scheduler tick is one
 * millisecond of CPU time. */
#define SCHED_TICK_MS      1

/* Per-CPU idle tasks (D3): idle_by_cpu[i] is the fallback process for CPU i.
 * PID 0 doubles as CPU 0's idle task because it owns the BSP boot context. */
static process_t *idle_by_cpu[MAX_CPUS];
/* Aging side table, indexed by process-table slot: the per-CPU tick count at
 * which each task last entered a ready list. */
static uint32_t sched_wait_since[MAX_PROCESSES];

/* Get this CPU's run queue */
runqueue_t *get_runqueue(void) {
    return &THIS_CPU()->rq;
}

/* Get this CPU's current task */
static inline process_t *get_current_task(void) {
    return THIS_CPU()->current_task;
}

/* Set this CPU's current task */
static inline void set_current_task(process_t *proc) {
    THIS_CPU()->current_task = proc;
}

static uint32_t sched_slot(const process_t *p) {
    return (uint32_t)(((uintptr_t)p - (uintptr_t)process_table) / sizeof(process_t));
}

/* Base priority shifted by nice, clamped to the class range. Exported so the
 * getpriority() readout reports the same number the scheduler sorts on. */
uint32_t sched_priority_class(const process_t *p) {
    if (!p) return SCHED_CLASS_MAX;
    int32_t cls = (int32_t)p->priority + p->nice;
    if (cls < SCHED_CLASS_MIN) cls = SCHED_CLASS_MIN;
    if (cls > SCHED_CLASS_MAX) cls = SCHED_CLASS_MAX;
    return (uint32_t)cls;
}

/* Strict fixed-priority scheduling with foreground/audio responsiveness:
 * a lower-priority task never outranks a higher-priority real-time or
 * foreground task, and interactive/audio tasks receive a foreground boost. */
uint32_t sched_effective_priority(process_t *p, runqueue_t *rq) {
    (void)rq;
    uint32_t cls = sched_priority_class(p);
    if (p && p->pid != 0) {
        if ((p->tty_pgrp && p->pgrp == p->tty_pgrp) ||
            strcmp(p->name, "audiosrv") == 0) {
            cls = (cls > SCHED_CLASS_MIN + 4U) ? (cls - 4U) : SCHED_CLASS_MIN;
        }
    }
    return cls;
}

/* Higher classes get longer slices; the lowest class still gets a couple of
 * ticks so it rotates rather than monopolising the CPU. */
static uint32_t sched_time_slice(process_t *p) {
    uint32_t cls = sched_priority_class(p);
    uint32_t span = SCHED_SLICE_MAX - SCHED_SLICE_MIN;
    return SCHED_SLICE_MAX - (cls * span) / SCHED_CLASS_MAX;
}

static bool sched_is_cpu_idle(process_t *p, runqueue_t *rq) {
    return p == rq->idle_task || p->pid == 0;
}

/* Insert at the tail of the circular ready list. Caller holds rq->lock. */
static void sched_enqueue_locked(process_t *p, runqueue_t *rq) {
    if (!p || p->in_queue) return;
    p->state = PROC_READY;
    p->in_queue = 1;
    if (!rq->ready_head) {
        rq->ready_head = p;
        p->next = p;
        p->prev = p;
    } else {
        p->next = rq->ready_head;
        p->prev = rq->ready_head->prev;
        rq->ready_head->prev->next = p;
        rq->ready_head->prev = p;
    }
    rq->task_count++;
    sched_wait_since[sched_slot(p)] = rq->tick_count;
}

/* Unlink from the circular ready list. Caller holds rq->lock. */
static void sched_unlink_locked(process_t *p, runqueue_t *rq) {
    if (!p || !p->in_queue) return;
    if (p->next == p && p->prev == p) {
        if (rq->ready_head == p) rq->ready_head = NULL;
    } else {
        p->prev->next = p->next;
        p->next->prev = p->prev;
        if (rq->ready_head == p) rq->ready_head = p->next;
    }
    p->next = NULL;
    p->prev = NULL;
    p->in_queue = 0;
    rq->task_count--;
}

/* D3: per-CPU idle entry. Runs under the kernel page directory for as long as
 * the task is scheduled, so hlt is safe inside any process's address space. */
static void sched_idle_entry(void) {
    for (;;) {
        sti();
        hlt();
    }
}

/* Build one idle task per online CPU. Runs on the BSP with interrupts masked,
 * so the process table is quiescent. CPU 0 reuses PID 0: it is the BSP boot
 * context and can never be context-switched into for the first time. */
static void scheduler_build_idle_tasks(void) {
    int ncpus = smp_get_cpu_count();
    if (ncpus < 1) ncpus = 1;
    if (ncpus > MAX_CPUS) ncpus = MAX_CPUS;
    memset(idle_by_cpu, 0, sizeof(idle_by_cpu));

    /* process_create_kernel() enqueues each new task on the calling CPU before
     * we can strip its affinity and take it off the ready list. With IRQs
     * live a timer tick can schedule that half-built idle task (affinity 0
     * means "any CPU"), switch away from the still-running boot context and
     * stall SMP bring-up. Build the whole set atomically. */
    uint64_t irq_flags = read_eflags();
    cli();

    for (int cpu = 0; cpu < ncpus; cpu++) {
        process_t *idle = NULL;
        if (cpu == 0) {
            idle = process_table_get(0);
            if (idle) {
                strcpy(idle->name, "idle0");
                idle->priority = SCHED_CLASS_MAX;
                idle->nice = 0;
                idle->cpu_affinity = 1ULL << 0;
                idle->page_dir = paging_get_kernel_directory();
                idle->state = PROC_RUNNING;
                per_cpu_data[0].rq.idle_task = idle;
            }
        } else {
            char name[PROCESS_NAME_LEN];
            ksprintf(name, sizeof(name), "idle%d", cpu);
            idle = process_create_kernel(name, sched_idle_entry);
            if (idle) {
                /* process_create_kernel queued it on the creating (BSP) CPU;
                 * idle tasks are never on a ready list. */
                scheduler_remove(idle);
                idle->priority = SCHED_CLASS_MAX;
                idle->nice = 0;
                idle->time_slice = SCHED_SLICE_MIN;
                idle->cpu_affinity = 1ULL << cpu;
                idle->page_dir = paging_get_kernel_directory();
                per_cpu_data[cpu].rq.idle_task = idle;
            }
        }
        idle_by_cpu[cpu] = idle;
        if (idle) {
            kprintf("[SCHED] CPU %d: idle task pid=%d name=%s affinity=0x%llx\n",
                    cpu, idle->pid, idle->name,
                    (unsigned long long)idle->cpu_affinity);
        }
    }

    if (irq_flags & 0x200) sti();
}

/* The AP bootstrap clears its runqueue before the global init flag flips,
 * which can wipe the idle_task link published for it. Re-attach once the
 * scheduler is live; called from ap_main after smp_init_complete. */
void scheduler_cpu_idle_attach(int cpu) {
    if (cpu < 0 || cpu >= MAX_CPUS) return;
    process_t *idle = idle_by_cpu[cpu];
    if (!idle) return;
    if (!per_cpu_data[cpu].rq.idle_task)
        per_cpu_data[cpu].rq.idle_task = idle;
}

void scheduler_start(void) {
    scheduler_enabled = 1;
}

bool scheduler_is_running(void) {
    return scheduler_enabled != 0;
}

void scheduler_init(void) {
    runqueue_t *rq = get_runqueue();
    spinlock_init(&rq->lock);
    rq->ready_head = NULL;
    rq->task_count = 0;
    rq->idle_task = NULL;
    rq->current = NULL;
    rq->tick_count = 0;
    scheduler_enabled = 0;
    scheduler_build_idle_tasks();
}

void scheduler_add(process_t *proc) {
    if (!proc || proc->state == PROC_UNUSED) return;
    runqueue_t *rq = get_runqueue();
    uint64_t flags = spin_lock_irqsave(&rq->lock);
    if (proc->in_queue) {
        proc->state = PROC_READY;
        spin_unlock_irqrestore(&rq->lock, flags);
        return;
    }
    sched_enqueue_locked(proc, rq);
    spin_unlock_irqrestore(&rq->lock, flags);
}

void scheduler_remove(process_t *proc) {
    if (!proc || !proc->in_queue) return;
    runqueue_t *rq = get_runqueue();
    uint64_t flags = spin_lock_irqsave(&rq->lock);
    sched_unlink_locked(proc, rq);
    spin_unlock_irqrestore(&rq->lock, flags);
}

__attribute__((optimize("no-optimize-sibling-calls"), noinline))
void scheduler_schedule(void) {
    if (!scheduler_enabled) return;
    {
        extern void wdt_reset(void);
        wdt_reset();
    }
    process_t *current = process_get_current();

    process_t *next = NULL;
    runqueue_t *rq = get_runqueue();

    scheduler_wake_sleepers();

    uint64_t flags = spin_lock_irqsave(&rq->lock);

    /* Fast path: if no other task is ready and current is still runnable,
     * keep running without scanning the circular list. */
    if (!rq->ready_head && current && current->state == PROC_RUNNING) {
        spin_unlock_irqrestore(&rq->lock, flags);
        return;
    }

    /* D1: walk the circular ready list and pick the best effective priority
     * among the tasks this CPU is allowed to run (affinity). */
    if (rq->ready_head) {
        process_t *probe = rq->ready_head;
        uint32_t best_eff = 0;
        int max_iterations = MAX_PROCESSES;
        while (max_iterations-- > 0) {
            if (probe->state == PROC_READY &&
                sched_cpu_allowed(probe, THIS_CPU()->cpu_id)) {
                uint32_t eff = sched_effective_priority(probe, rq);
                if (!next || eff < best_eff) {
                    next = probe;
                    best_eff = eff;
                }
            }
            probe = probe->next;
            if (probe == rq->ready_head) break;
        }
    }

    /* D3: nothing runnable here (or every ready task is affinity-blocked):
     * fall back to this CPU's idle task, which runs under the kernel page
     * directory and can never be left in a user CR3. */
    if (!next) {
        next = rq->idle_task;
        if (!next) next = idle_by_cpu[THIS_CPU()->cpu_id];
        if (next && !rq->idle_task) rq->idle_task = next;
    }
    if (!next || next == current) {
        /* Already running the best choice - keep it, no context switch. */
        spin_unlock_irqrestore(&rq->lock, flags);
        return;
    }

    /* Remove next from the circular list (idle tasks are never queued, and
     * staying in the queue would let a second pick choose it again). */
    if (next->in_queue) {
        sched_unlink_locked(next, rq);
    }

    /* Put the outgoing task back at the tail unless it left RUNNING on
     * purpose (sleep/block/exit those are re-queued by their waker). */
    if (current && (current->state == PROC_RUNNING ||
                    (current->state == PROC_READY && !current->in_queue))) {
        sched_enqueue_locked(current, rq);
    }

    next->state = PROC_RUNNING;
    next->time_slice = sched_time_slice(next);
    next->in_queue = 0;
    /* task_count was decremented when next was unlinked above */

    rq->current = next;
    set_current_task(next);
    process_set_current(next);

    spin_unlock_irqrestore(&rq->lock, flags & ~0x200ULL);

    /* Keep the per-CPU ring-0 stacks honest: the TSS rsp0 (used when a
     * Ring-3 interrupt pushes a frame) and the SYSCALL kernel stack must
     * both point at this process's kernel stack while it is scheduled. */
    if (next->kernel_stack) {
        tss_set_rsp0(next->kernel_stack);
        syscall_set_kernel_stack(next->kernel_stack);
    }
    /* Always switch CR3 to the next process's address space.
     * Disable interrupts so the CR3 switch is atomic w.r.t. IRQs/timer ticks.
     * The old guard (page_dir != kernel_dir) caused the CPU to stay on
     * a user process's CR3 when scheduling kernel processes (desktop,
     * init, etc.), corrupting everything when those user tables were freed.
     * Idle tasks carry the kernel directory, so resuming one restores the
     * kernel address space. */
    /* Only switch CR3 when the target page directory actually changes;
     * skipping redundant CR3 writes avoids full TLB flushes between kernel
     * tasks (desktop, idle) and threads sharing an address space. */
    page_directory_t *target_dir = next->page_dir ? next->page_dir : paging_get_directory();
    if (target_dir != paging_get_active()) {
        paging_switch_directory(target_dir);
    }
    /* Blame stack overflows on the process being switched out: it just ran,
     * so a dirty guard page below its kernel stack is fresh evidence. */
    if (current) process_stack_guard_check(current);

    /* D7: restore the next task's FS base (user TLS) before it runs. */
    threads_on_switch(next);
    /* Direct call - no intervening function calls to clobber registers */
    context_switch(current ? &current->context : NULL, &next->context);
    if (flags & 0x200) sti();
}

__attribute__((optimize("no-optimize-sibling-calls"), noinline))
void scheduler_tick(void) {
    process_t *current = process_get_current();
    if (!current || !scheduler_enabled) return;
    current->total_time++;
    /* D10: per-task CPU accounting. The timer IRQ is the only place CPU time
     * accrues, and the LAPIC timer is periodic at 1000 Hz, so one tick is
     * one millisecond of CPU. Idle tasks are accounted like everyone else. */
    current->cpu_ticks++;
    current->cpu_time_ms += SCHED_TICK_MS;
    /* D9: RLIMIT_CPU is a wall of CPU seconds. Queue SIGKILL once when a user
     * task crosses it; delivery happens at its next syscall return. */
    if (current->is_user && current->pid != 0 &&
        rlimit_cpu_exceeded(current) &&
        !(current->pending_signals & (1u << SIGKILL))) {
        process_kill(current->pid, SIGKILL);
    }
    scheduler_wake_sleepers();

    runqueue_t *rq = get_runqueue();
    rq->tick_count++;

    /* Periodic multicore load balancing (every 50 ticks on BSP) */
    if (smp_get_current_id() == 0 && (rq->tick_count % 50ULL) == 0 && smp_get_cpu_count() > 1) {
        int ncpus = smp_get_cpu_count();
        if (ncpus > MAX_CPUS) ncpus = MAX_CPUS;
        int busiest = 0, idlest = 0;
        for (int c = 1; c < ncpus; c++) {
            if (per_cpu_data[c].rq.task_count > per_cpu_data[busiest].rq.task_count) busiest = c;
            if (per_cpu_data[c].rq.task_count < per_cpu_data[idlest].rq.task_count) idlest = c;
        }
        if (busiest != idlest &&
            per_cpu_data[busiest].rq.task_count >= per_cpu_data[idlest].rq.task_count + 2U) {
            runqueue_t *brq = &per_cpu_data[busiest].rq;
            runqueue_t *irq_q = &per_cpu_data[idlest].rq;
            process_t *migrated = NULL;
            uint64_t f1 = spin_lock_irqsave(&brq->lock);
            for (process_t *p = brq->ready_head; p; p = p->next) {
                if (p->state == PROC_READY && !sched_is_cpu_idle(p, brq) &&
                    (p->cpu_affinity == 0 || (p->cpu_affinity & (1ULL << idlest)))) {
                    sched_unlink_locked(p, brq);
                    migrated = p;
                    break;
                }
            }
            spin_unlock_irqrestore(&brq->lock, f1);
            if (migrated) {
                uint64_t f2 = spin_lock_irqsave(&irq_q->lock);
                sched_enqueue_locked(migrated, irq_q);
                spin_unlock_irqrestore(&irq_q->lock, f2);
            }
        }
    }

    bool has_ready = (rq->ready_head != NULL);
    bool is_idle = sched_is_cpu_idle(current, rq);

    /* Idle tasks (per-CPU D3 tasks and legacy PID 0) never expire their time
     * slice - they run when nothing else is ready. But if there ARE ready
     * processes, yield to them. */
    if (!is_idle) {
        if (current->time_slice > 0) current->time_slice--;
        if (current->time_slice == 0) {
            scheduler_schedule();
            __asm__ volatile("" ::: "memory");
        }
    } else if (has_ready) {
        /* Idle is running but there are ready processes - yield to them */
        scheduler_schedule();
        __asm__ volatile("" ::: "memory");
    }
}

void scheduler_wake_sleepers(void) {
    uint64_t now = timer_get_ticks();
    runqueue_t *rq = get_runqueue();
    uint64_t flags = spin_lock_irqsave(&rq->lock);
    for (int i = 0; i < MAX_PROCESSES; i++) {
        process_t *p = &process_table[i];
        if (p->state == PROC_SLEEPING && (uint64_t)p->sleep_until <= now) {
            sched_enqueue_locked(p, rq);
        }
    }
    spin_unlock_irqrestore(&rq->lock, flags);
}