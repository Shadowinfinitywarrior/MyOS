#ifndef WORKQUEUE_H
#define WORKQUEUE_H

#include "../include/types.h"
#include "../include/spinlock.h"
#include "../include/wait_queue.h"

typedef void (*work_fn_t)(void *arg);

typedef struct work_struct {
    work_fn_t fn;
    void *arg;
    volatile uint8_t pending;
    uint8_t delayed;
    uint64_t due_ms;
    struct work_struct *next;
} work_struct_t;

typedef struct workqueue {
    const char *name;
    spinlock_t lock;
    work_struct_t *head;
    work_struct_t *tail;
    work_struct_t *delayed_head;
    wait_queue_t waiters;
    volatile uint64_t executed_count;
    uint8_t active;
} workqueue_t;

void workqueue_init(void);
workqueue_t *workqueue_get_system(void);
workqueue_t *workqueue_create(const char *name);

void work_init(work_struct_t *w, work_fn_t fn, void *arg);
int queue_work(workqueue_t *wq, work_struct_t *w);
int queue_delayed_work(workqueue_t *wq, work_struct_t *w, uint64_t delay_ms);
int schedule_work(work_struct_t *w);
int schedule_delayed_work(work_struct_t *w, uint64_t delay_ms);

/* Runs all ready work items and any delayed items whose due_ms <= now_ms.
 * Returns the number of items executed. */
uint32_t workqueue_run_pending(workqueue_t *wq, uint64_t now_ms);
void flush_workqueue(workqueue_t *wq);

#endif
