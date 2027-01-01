#ifndef KERNEL_SCHED_EXT_H
#define KERNEL_SCHED_EXT_H
#include "../include/types.h"
#include "process.h"
void sched_ext_init(void);

/* D11 affinity gate (see kernel/sched_ext.c). p->cpu_affinity is a bitmask of
 * allowable CPUs; 0 means "all CPUs". Returns true when cpu is allowed. The
 * scheduler owner calls this before dispatching a task to a particular CPU. */
bool sched_cpu_allowed(process_t *p, int cpu);

int32_t sched_sys_nice(uint64_t inc, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sched_sys_getpriority(uint64_t which, uint64_t who, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sched_sys_setpriority(uint64_t which, uint64_t who, uint64_t prio, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sched_sys_cputime(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
#endif