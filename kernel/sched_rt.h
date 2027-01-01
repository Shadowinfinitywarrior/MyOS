#ifndef KERNEL_SCHED_RT_H
#define KERNEL_SCHED_RT_H

#include "../include/types.h"
#include "process.h"

/* Real-time scheduling policies */
#define SCHED_OTHER    0
#define SCHED_FIFO     1
#define SCHED_RR       2
#define SCHED_DEADLINE 6

/* RT priority range */
#define RT_PRIORITY_MIN   1
#define RT_PRIORITY_MAX   99

/* Deadline scheduler parameters */
typedef struct {
    uint64_t deadline;    /* Absolute deadline (ticks) */
    uint64_t period;      /* Period in ticks */
    uint64_t budget;      /* Execution budget in ticks */
} sched_param_t;

/* Timer identifiers */
typedef struct {
    int timer_id;
    pid_t owner_pid;
    uint64_t interval_ticks;
    uint64_t next_fire;
    bool active;
} timer_t;

/* Function declarations */
void sched_rt_init(void);

/* Policy control */
int32_t sched_rt_setscheduler(uint64_t policy, uint64_t param, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sched_rt_getscheduler(uint64_t policy_ptr, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);

/* Process-level RT priority */
int32_t sched_rt_set_priority(uint64_t priority, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sched_rt_get_priority(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);

/* Deadline scheduling */
int32_t sched_deadline_init(uint64_t deadline_ns, uint64_t period_ns, uint64_t budget_ns, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sched_deadline_check(uint64_t result_ptr, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);

/* Timer management */
int32_t timer_create_wrapper(uint64_t timer_ptr, uint64_t interval_ns, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t timer_settime_wrapper(uint64_t timer_id, uint64_t interval_ns, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t timer_gettime_wrapper(uint64_t timer_id, uint64_t time_ptr, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t timer_delete_wrapper(uint64_t timer_id, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);

/* Scheduler modifications */
bool sched_rt_is_runnable(process_t *p);
bool sched_rt_should_preempt(process_t *current, process_t *next);
bool sched_rt_priority_inherit(process_t *mutex_owner, process_t *requester);

/* RT scheduler helper */
uint32_t sched_rt_time_slice(process_t *p);
uint32_t sched_rt_effective_priority(process_t *p);

#endif