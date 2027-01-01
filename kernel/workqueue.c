#include "workqueue.h"
#include "../lib/printf.h"

#ifndef MYOS_HOST_TEST
#include "process.h"
#include "scheduler.h"
#include "timer.h"
#else
extern uint32_t timer_get_ms(void);
#endif

#define WQ_POOL_MAX 4

static workqueue_t wq_pool[WQ_POOL_MAX];
static workqueue_t *g_system_wq = NULL;
static work_struct_t g_boot_probe_work;

static void wq_boot_probe_fn(void *arg) {
    (void)arg;
    kprintf("[WQ] system_wq kworker active\n");
}

static void wq_worker_loop(uint32_t idx) {
#ifndef MYOS_HOST_TEST
    workqueue_t *wq = &wq_pool[idx];
    for (;;) {
        uint32_t ran = workqueue_run_pending(wq, (uint64_t)timer_get_ms());
        if (ran > 0) continue;

        uint64_t flags = spin_lock_irqsave(&wq->lock);
        int has_ready = (wq->head != NULL);
        int has_delayed = (wq->delayed_head != NULL);
        if (!has_ready && !has_delayed) {
            process_t *curr = process_get_current();
            if (curr && curr->pid != 0) {
                curr->state = PROC_BLOCKED;
                wait_queue_add(&wq->waiters, curr);
                spin_unlock_irqrestore(&wq->lock, flags);
                scheduler_schedule();
                continue;
            }
        }
        spin_unlock_irqrestore(&wq->lock, flags);
        if (has_delayed) {
            timer_sleep(10);
        } else {
            scheduler_schedule();
        }
    }
#else
    (void)idx;
#endif
}

static void wq_entry_0(void) { wq_worker_loop(0); }
static void wq_entry_1(void) { wq_worker_loop(1); }
static void wq_entry_2(void) { wq_worker_loop(2); }
static void wq_entry_3(void) { wq_worker_loop(3); }

static void (* const wq_entries[WQ_POOL_MAX])(void) = {
    wq_entry_0, wq_entry_1, wq_entry_2, wq_entry_3
};

void workqueue_init(void) {
    for (uint32_t i = 0; i < WQ_POOL_MAX; i++) {
        wq_pool[i].name = NULL;
        spinlock_init(&wq_pool[i].lock);
        wq_pool[i].head = NULL;
        wq_pool[i].tail = NULL;
        wq_pool[i].delayed_head = NULL;
        wait_queue_init(&wq_pool[i].waiters);
        wq_pool[i].executed_count = 0;
        wq_pool[i].active = 0;
    }
    g_system_wq = workqueue_create("kworker/0");
    if (g_system_wq) {
        work_init(&g_boot_probe_work, wq_boot_probe_fn, NULL);
        schedule_work(&g_boot_probe_work);
    }
}

workqueue_t *workqueue_get_system(void) {
    return g_system_wq;
}

workqueue_t *workqueue_create(const char *name) {
    for (uint32_t i = 0; i < WQ_POOL_MAX; i++) {
        if (!wq_pool[i].active) {
            wq_pool[i].name = name ? name : "kworker";
            spinlock_init(&wq_pool[i].lock);
            wq_pool[i].head = NULL;
            wq_pool[i].tail = NULL;
            wq_pool[i].delayed_head = NULL;
            wait_queue_init(&wq_pool[i].waiters);
            wq_pool[i].executed_count = 0;
            wq_pool[i].active = 1;
#ifndef MYOS_HOST_TEST
            process_create_kernel(wq_pool[i].name, wq_entries[i]);
#else
            (void)wq_entries;
#endif
            return &wq_pool[i];
        }
    }
    return NULL;
}

void work_init(work_struct_t *w, work_fn_t fn, void *arg) {
    if (!w) return;
    w->fn = fn;
    w->arg = arg;
    w->pending = 0;
    w->delayed = 0;
    w->due_ms = 0;
    w->next = NULL;
}

static void wq_wake_worker_locked(workqueue_t *wq) {
#ifndef MYOS_HOST_TEST
    process_t *p = wait_queue_wake_one(&wq->waiters);
    if (p) {
        p->state = PROC_READY;
        scheduler_add(p);
    }
#else
    (void)wq;
#endif
}

int queue_work(workqueue_t *wq, work_struct_t *w) {
    if (!wq) wq = g_system_wq;
    if (!wq || !w || !w->fn) return -1;

    uint64_t flags = spin_lock_irqsave(&wq->lock);
    if (w->pending) {
        spin_unlock_irqrestore(&wq->lock, flags);
        return 0; /* already queued */
    }
    w->pending = 1;
    w->delayed = 0;
    w->due_ms = 0;
    w->next = NULL;
    if (wq->tail) {
        wq->tail->next = w;
        wq->tail = w;
    } else {
        wq->head = wq->tail = w;
    }
    wq_wake_worker_locked(wq);
    spin_unlock_irqrestore(&wq->lock, flags);
    return 1;
}

int queue_delayed_work(workqueue_t *wq, work_struct_t *w, uint64_t delay_ms) {
    if (!wq) wq = g_system_wq;
    if (!wq || !w || !w->fn) return -1;
    if (delay_ms == 0) return queue_work(wq, w);

    uint64_t flags = spin_lock_irqsave(&wq->lock);
    if (w->pending) {
        spin_unlock_irqrestore(&wq->lock, flags);
        return 0;
    }
    w->pending = 1;
    w->delayed = 1;
    w->due_ms = (uint64_t)timer_get_ms() + delay_ms;
    w->next = wq->delayed_head;
    wq->delayed_head = w;
    wq_wake_worker_locked(wq);
    spin_unlock_irqrestore(&wq->lock, flags);
    return 1;
}

int schedule_work(work_struct_t *w) {
    return queue_work(g_system_wq, w);
}

int schedule_delayed_work(work_struct_t *w, uint64_t delay_ms) {
    return queue_delayed_work(g_system_wq, w, delay_ms);
}

uint32_t workqueue_run_pending(workqueue_t *wq, uint64_t now_ms) {
    if (!wq) return 0;
    uint32_t ran = 0;

    for (;;) {
        uint64_t flags = spin_lock_irqsave(&wq->lock);

        /* Promote any delayed work whose deadline has passed. */
        work_struct_t *prev = NULL;
        work_struct_t *cur = wq->delayed_head;
        while (cur) {
            work_struct_t *nxt = cur->next;
            if (now_ms >= cur->due_ms) {
                if (prev) prev->next = nxt;
                else wq->delayed_head = nxt;
                cur->delayed = 0;
                cur->next = NULL;
                if (wq->tail) {
                    wq->tail->next = cur;
                    wq->tail = cur;
                } else {
                    wq->head = wq->tail = cur;
                }
            } else {
                prev = cur;
            }
            cur = nxt;
        }

        work_struct_t *item = wq->head;
        if (!item) {
            spin_unlock_irqrestore(&wq->lock, flags);
            break;
        }
        wq->head = item->next;
        if (!wq->head) wq->tail = NULL;
        item->next = NULL;
        item->pending = 0;
        work_fn_t fn = item->fn;
        void *arg = item->arg;
        spin_unlock_irqrestore(&wq->lock, flags);

        fn(arg);
        wq->executed_count++;
        ran++;
    }
    return ran;
}

void flush_workqueue(workqueue_t *wq) {
    if (!wq) wq = g_system_wq;
    if (!wq) return;
#ifndef MYOS_HOST_TEST
    for (;;) {
        uint64_t flags = spin_lock_irqsave(&wq->lock);
        int empty = (wq->head == NULL && wq->delayed_head == NULL);
        spin_unlock_irqrestore(&wq->lock, flags);
        if (empty) break;
        timer_sleep(5);
    }
#else
    workqueue_run_pending(wq, (uint64_t)timer_get_ms());
#endif
}
