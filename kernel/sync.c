/* Section D8: semaphores, condition variables, futex wait/wake.
 *
 * User-facing objects are identified by the *user pointer* the caller passes
 * in: the kernel keeps a small table keyed by that address, so a program can
 * share an object simply by sharing the handle (a global, an mmap'd word,
 * and so on). No kernel pointer is ever handed back to user space.
 *
 * Every object owns a wait queue, and sleeping follows the same shape as
 * kernel/mutex.c: set the caller PROC_BLOCKED, queue it, drop the table spin
 * lock (IRQs restored), call scheduler_schedule(), then re-take the lock and
 * re-validate the object - it may have been destroyed while we slept.
 *
 * A mutex handle is just a semaphore initialised with value 1:
 * sync_sys_sem_wait(m) acquires, sync_sys_sem_post(m) releases. cond_wait
 * uses that internally to drop and re-take the mutex around the park. */
#include "sync.h"
#include "process.h"
#include "scheduler.h"
#include "security.h"
#include "syscall.h"          /* EINVAL/ENOMEM/EFAULT/EAGAIN */
#include "../include/wait_queue.h"
#include "../include/spinlock.h"
#include "../lib/printf.h"

/* Object handles are user addresses. security.c only rejects the low
 * canonical half; this subsystem additionally keeps handles inside the
 * user range the ELF loader and mmap actually use, so a kernel address can
 * never alias a user object. */
#define SYNC_USER_MIN 0x40000000ULL
#define SYNC_USER_MAX 0xC0000000ULL

#define SYNC_MAX_SEMS  64
#define SYNC_MAX_CONDS 64
#define SYNC_FUTEX_POOL      64
#define SYNC_FUTEX_BUCKETS   64

typedef struct sync_obj {
    uint64_t key;              /* user address of the object */
    struct sync_obj *next;     /* futex bucket chain */
    wait_queue_t waiters;      /* tasks sleeping on this object */
    int64_t count;             /* semaphore value (0 = locked/empty) */
    uint32_t sleepers;         /* tasks parked on waiters right now */
    bool in_use;
} sync_obj_t;

static sync_obj_t sem_table[SYNC_MAX_SEMS];
static sync_obj_t cond_table[SYNC_MAX_CONDS];
static sync_obj_t futex_pool[SYNC_FUTEX_POOL];
static sync_obj_t *futex_buckets[SYNC_FUTEX_BUCKETS];

static spinlock_t sem_lock = SPINLOCK_INIT;
static spinlock_t cond_lock = SPINLOCK_INIT;
static spinlock_t futex_lock = SPINLOCK_INIT;

static bool sync_user_ptr(uint64_t addr) {
    return addr >= SYNC_USER_MIN && addr < SYNC_USER_MAX;
}

static sync_obj_t *sync_find(sync_obj_t *table, int max, uint64_t key) {
    for (int i = 0; i < max; i++) {
        if (table[i].in_use && table[i].key == key) return &table[i];
    }
    return NULL;
}

static sync_obj_t *sync_create(sync_obj_t *table, int max, uint64_t key) {
    for (int i = 0; i < max; i++) {
        if (table[i].in_use) continue;
        table[i].key = key;
        table[i].next = NULL;
        table[i].count = 0;
        table[i].sleepers = 0;
        wait_queue_init(&table[i].waiters);
        table[i].in_use = true;
        return &table[i];
    }
    return NULL;
}

/* Park the caller on obj->waiters and hand the CPU over. The caller must hold
 * `guard`; the lock is re-taken (with fresh IRQ flags) before returning, so
 * the caller's critical section stays atomic across the sleep. obj may be
 * freed by a destroy() while we are out, so the caller re-validates it. */
static void sync_park(sync_obj_t *obj, spinlock_t *guard, uint64_t *flags) {
    process_t *cur = process_get_current();
    if (!cur || cur->pid == 0) {
        /* Boot/idle task: it may never be descheduled, so busy-wait and let
         * the caller's loop re-test the predicate. */
        spin_unlock_irqrestore(guard, *flags);
        __asm__ volatile("pause");
        *flags = spin_lock_irqsave(guard);
        return;
    }

    cur->state = PROC_BLOCKED;
    wait_queue_add(&obj->waiters, cur);
    obj->sleepers++;
    spin_unlock_irqrestore(guard, *flags);
    scheduler_schedule();
    *flags = spin_lock_irqsave(guard);
    /* scheduler_schedule() returns either because somebody made us ready (our
     * state is already PROC_READY/PROC_RUNNING) or because nothing else was
     * runnable, in which case we are executing while still marked blocked.
     * Clear that: a parked-but-running task is never re-queued on the next
     * tick and simply disappears. */
    if (cur->state != PROC_RUNNING) cur->state = PROC_RUNNING;
    if (obj->sleepers) obj->sleepers--;
}

static process_t *sync_wake_one(sync_obj_t *obj) {
    process_t *task = wait_queue_wake_one(&obj->waiters);
    if (!task) return NULL;
    task->state = PROC_READY;
    scheduler_add(task);
    return task;
}

static void sync_wake_all(sync_obj_t *obj) {
    process_t *task;
    while ((task = wait_queue_wake_one(&obj->waiters)) != NULL) {
        task->state = PROC_READY;
        scheduler_add(task);
    }
}

/* ---- futex hash table (keyed by the page-aligned user address) ---- */

static uint32_t futex_hash(uint64_t key) {
    uint64_t page = key >> 12;
    uint32_t h = (uint32_t)(page ^ (page >> 6));
    return h & (SYNC_FUTEX_BUCKETS - 1);
}

static sync_obj_t *futex_lookup(uint64_t key) {
    for (sync_obj_t *o = futex_buckets[futex_hash(key)]; o; o = o->next) {
        if (o->key == key) return o;
    }
    return NULL;
}

static sync_obj_t *futex_get(uint64_t key) {
    sync_obj_t *o = futex_lookup(key);
    if (o) return o;

    for (int i = 0; i < SYNC_FUTEX_POOL; i++) {
        if (futex_pool[i].in_use) continue;
        o = &futex_pool[i];
        o->key = key;
        o->count = 0;
        o->sleepers = 0;
        wait_queue_init(&o->waiters);
        o->next = futex_buckets[futex_hash(key)];
        futex_buckets[futex_hash(key)] = o;
        o->in_use = true;
        return o;
    }
    return NULL;
}

static void futex_put(sync_obj_t *o) {
    if (!o) return;
    sync_obj_t **link = &futex_buckets[futex_hash(o->key)];
    while (*link && *link != o) link = &(*link)->next;
    if (*link) *link = o->next;
    o->next = NULL;
    o->in_use = false;
    o->sleepers = 0;
    wait_queue_init(&o->waiters);
}

void sync_init(void) {
    for (int i = 0; i < SYNC_MAX_SEMS; i++) {
        sem_table[i].in_use = false;
        wait_queue_init(&sem_table[i].waiters);
    }
    for (int i = 0; i < SYNC_MAX_CONDS; i++) {
        cond_table[i].in_use = false;
        wait_queue_init(&cond_table[i].waiters);
    }
    for (int i = 0; i < SYNC_FUTEX_POOL; i++) {
        futex_pool[i].in_use = false;
        wait_queue_init(&futex_pool[i].waiters);
    }
    for (int i = 0; i < SYNC_FUTEX_BUCKETS; i++) {
        futex_buckets[i] = NULL;
    }

    kprintf("[SYNC] init: %d semaphores, %d condvars, %d futex buckets, wait queues ready\n",
            SYNC_MAX_SEMS, SYNC_MAX_CONDS, SYNC_FUTEX_BUCKETS);
}

/* ---- semaphores (also the mutex handle used by cond_wait) ---- */

int32_t sync_sys_sem_init(uint64_t sem, uint64_t value, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6;
    if (!sync_user_ptr(sem)) return -EINVAL;

    uint64_t flags = spin_lock_irqsave(&sem_lock);
    sync_obj_t *obj = sync_find(sem_table, SYNC_MAX_SEMS, sem);
    if (!obj) {
        obj = sync_create(sem_table, SYNC_MAX_SEMS, sem);
        if (!obj) {
            spin_unlock_irqrestore(&sem_lock, flags);
            return -ENOMEM;
        }
    }

    int used = 0;
    for (int i = 0; i < SYNC_MAX_SEMS; i++) {
        if (sem_table[i].in_use) used++;
    }
    obj->count = (int64_t)value;
    spin_unlock_irqrestore(&sem_lock, flags);

    kprintf("[SYNC] semaphore init: handle=0x%llx value=%lld (%d/%d slots used)\n",
            (unsigned long long)sem, (long long)value, used, SYNC_MAX_SEMS);
    return 0;
}

int32_t sync_sys_sem_wait(uint64_t sem, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2;(void)a3;(void)a4;(void)a5;(void)a6;
    if (!sync_user_ptr(sem)) return -EINVAL;

    uint64_t flags = spin_lock_irqsave(&sem_lock);
    for (;;) {
        sync_obj_t *obj = sync_find(sem_table, SYNC_MAX_SEMS, sem);
        if (!obj) {
            /* Destroyed while we slept (or never created). */
            spin_unlock_irqrestore(&sem_lock, flags);
            return -EINVAL;
        }
        if (obj->count > 0) {
            obj->count--;
            spin_unlock_irqrestore(&sem_lock, flags);
            return 0;
        }
        sync_park(obj, &sem_lock, &flags);
    }
}

int32_t sync_sys_sem_post(uint64_t sem, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2;(void)a3;(void)a4;(void)a5;(void)a6;
    if (!sync_user_ptr(sem)) return -EINVAL;

    uint64_t flags = spin_lock_irqsave(&sem_lock);
    sync_obj_t *obj = sync_find(sem_table, SYNC_MAX_SEMS, sem);
    if (!obj) {
        spin_unlock_irqrestore(&sem_lock, flags);
        return -EINVAL;
    }
    obj->count++;
    sync_wake_one(obj);
    spin_unlock_irqrestore(&sem_lock, flags);
    return 0;
}

int32_t sync_sys_sem_destroy(uint64_t sem, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2;(void)a3;(void)a4;(void)a5;(void)a6;
    if (!sync_user_ptr(sem)) return -EINVAL;

    uint64_t flags = spin_lock_irqsave(&sem_lock);
    sync_obj_t *obj = sync_find(sem_table, SYNC_MAX_SEMS, sem);
    if (!obj) {
        spin_unlock_irqrestore(&sem_lock, flags);
        return -EINVAL;
    }
    sync_wake_all(obj);
    obj->in_use = false;
    obj->count = 0;
    spin_unlock_irqrestore(&sem_lock, flags);
    return 0;
}

/* ---- condition variables ---- */

int32_t sync_sys_cond_init(uint64_t cond, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2;(void)a3;(void)a4;(void)a5;(void)a6;
    if (!sync_user_ptr(cond)) return -EINVAL;

    uint64_t flags = spin_lock_irqsave(&cond_lock);
    sync_obj_t *obj = sync_find(cond_table, SYNC_MAX_CONDS, cond);
    if (!obj) {
        obj = sync_create(cond_table, SYNC_MAX_CONDS, cond);
        if (!obj) {
            spin_unlock_irqrestore(&cond_lock, flags);
            return -ENOMEM;
        }
    }
    spin_unlock_irqrestore(&cond_lock, flags);

    kprintf("[SYNC] condvar init: handle=0x%llx\n", (unsigned long long)cond);
    return 0;
}

int32_t sync_sys_cond_wait(uint64_t cond, uint64_t mutex, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6;
    if (!sync_user_ptr(cond) || !sync_user_ptr(mutex)) return -EINVAL;

    process_t *self = process_get_current();
    if (!self) return -EINVAL;
    if (self->pid == 0) return -EAGAIN;   /* the idle task may never sleep */

    /* Both tables are locked for the whole "park + release" step. Doing it as
     * one critical section closes the classic lost-wakeup window: a signal
     * that runs after we release the mutex still finds us on the queue. */
    uint64_t flags = spin_lock_irqsave(&sem_lock);
    uint64_t cflags = spin_lock_irqsave(&cond_lock);

    sync_obj_t *m = sync_find(sem_table, SYNC_MAX_SEMS, mutex);
    if (!m) {
        m = sync_create(sem_table, SYNC_MAX_SEMS, mutex);
        if (!m) {
            spin_unlock_irqrestore(&cond_lock, cflags);
            spin_unlock_irqrestore(&sem_lock, flags);
            return -ENOMEM;
        }
    }
    sync_obj_t *c = sync_find(cond_table, SYNC_MAX_CONDS, cond);
    if (!c) {
        c = sync_create(cond_table, SYNC_MAX_CONDS, cond);
        if (!c) {
            spin_unlock_irqrestore(&cond_lock, cflags);
            spin_unlock_irqrestore(&sem_lock, flags);
            return -ENOMEM;
        }
    }

    self->state = PROC_BLOCKED;
    wait_queue_add(&c->waiters, self);
    c->sleepers++;
    m->count = 1;              /* a mutex is a semaphore created with value 1 */
    sync_wake_one(m);

    spin_unlock_irqrestore(&cond_lock, cflags);
    spin_unlock_irqrestore(&sem_lock, flags);

    /* Hand the CPU over; a signal/broadcast wakes us back up. scheduler_schedule()
     * returns either because somebody made us ready (state already fixed up)
     * or because it found nothing else to run, in which case we are executing
     * with the PROC_BLOCKED we set above and must clear it before returning:
     * leaving it set would drop us off the ready list on the next tick. */
    scheduler_schedule();

    cflags = spin_lock_irqsave(&cond_lock);
    if (c->sleepers) c->sleepers--;
    spin_unlock_irqrestore(&cond_lock, cflags);

    if (self->state != PROC_RUNNING) self->state = PROC_RUNNING;

    /* Re-acquire the mutex before returning to the caller. */
    return sync_sys_sem_wait(mutex, 0, 0, 0, 0, 0);
}

int32_t sync_sys_cond_signal(uint64_t cond, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2;(void)a3;(void)a4;(void)a5;(void)a6;
    if (!sync_user_ptr(cond)) return -EINVAL;

    uint64_t flags = spin_lock_irqsave(&cond_lock);
    sync_obj_t *obj = sync_find(cond_table, SYNC_MAX_CONDS, cond);
    if (obj) sync_wake_one(obj);
    spin_unlock_irqrestore(&cond_lock, flags);
    return 0;
}

int32_t sync_sys_cond_broadcast(uint64_t cond, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a2;(void)a3;(void)a4;(void)a5;(void)a6;
    if (!sync_user_ptr(cond)) return -EINVAL;

    uint64_t flags = spin_lock_irqsave(&cond_lock);
    sync_obj_t *obj = sync_find(cond_table, SYNC_MAX_CONDS, cond);
    if (obj) sync_wake_all(obj);
    spin_unlock_irqrestore(&cond_lock, flags);
    return 0;
}

/* ---- futex ---- */

int32_t sync_sys_futex(uint64_t addr, uint64_t op, uint64_t val, uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a4;(void)a5;(void)a6;

    if (!sync_user_ptr(addr) || !is_user_range((const void *)(uintptr_t)addr, sizeof(uint32_t))) {
        return -EFAULT;
    }

    if (op == SYNC_FUTEX_WAKE) {
        uint64_t flags = spin_lock_irqsave(&futex_lock);
        sync_obj_t *obj = futex_lookup(addr & ~(uint64_t)(PAGE_SIZE - 1));
        int woken = 0;
        if (obj) {
            uint32_t want = (uint32_t)val;
            while (woken < (int)want && sync_wake_one(obj)) woken++;
            /* The pool slot is only reusable once everyone who parked on it
             * has actually resumed; a task woken above may still be on its
             * way back through sync_park. */
            if (woken == (int)want && obj->sleepers == 0 && !obj->waiters.head) {
                futex_put(obj);
            }
        }
        spin_unlock_irqrestore(&futex_lock, flags);
        return woken;
    }

    if (op != SYNC_FUTEX_WAIT) return -EINVAL;

    uint32_t current = 0;
    if (copy_from_user(&current, (const void *)(uintptr_t)addr, sizeof(current)) != 0) {
        return -EFAULT;
    }
    if (current != (uint32_t)val) return -EAGAIN;

    uint64_t key = addr & ~(uint64_t)(PAGE_SIZE - 1);
    uint64_t flags = spin_lock_irqsave(&futex_lock);
    sync_obj_t *obj = futex_get(key);
    if (!obj) {
        spin_unlock_irqrestore(&futex_lock, flags);
        return -ENOMEM;
    }
    /* Re-check under the bucket lock: the wake that matches our value may
     * already have happened between copy_from_user and here. */
    if (copy_from_user(&current, (const void *)(uintptr_t)addr, sizeof(current)) != 0) {
        spin_unlock_irqrestore(&futex_lock, flags);
        return -EFAULT;
    }
    if (current != (uint32_t)val) {
        spin_unlock_irqrestore(&futex_lock, flags);
        return -EAGAIN;
    }

    /* sync_park re-takes futex_lock before returning, so this is still one
     * critical section as far as the table is concerned. */
    sync_park(obj, &futex_lock, &flags);
    if (obj->sleepers == 0 && !obj->waiters.head) {
        futex_put(obj);
    }
    spin_unlock_irqrestore(&futex_lock, flags);
    return 0;
}