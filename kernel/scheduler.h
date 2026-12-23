#ifndef SCHEDULER_H
#define SCHEDULER_H
#include "../include/system.h"

#include "process.h"

void scheduler_init(void);
void scheduler_start(void);
void scheduler_add(process_t *proc);
void scheduler_remove(process_t *proc);
void scheduler_schedule(void);
void scheduler_tick(void);      /* Called from timer IRQ */
void scheduler_wake_sleepers(void);
/* D3: (re)attach this CPU's idle task after the AP bootstrap cleared its
 * runqueue. Called from ap_main once the scheduler is live. */
void scheduler_cpu_idle_attach(int cpu);
/* D1: base priority shifted by nice, clamped to the class range. */
uint32_t sched_priority_class(const process_t *p);

#endif