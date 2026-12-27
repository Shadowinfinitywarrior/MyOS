#include "../include/rcu.h"
#include "../include/spinlock.h"

#ifndef MYOS_HOST_TEST
extern uint8_t smp_get_current_id(void);
extern int scheduler_is_running(void);
extern void scheduler_schedule(void);
#endif

typedef struct {
    atomic64_t active_epoch;
    uint32_t nesting;
    uint32_t pad;
} rcu_slot_t;

static atomic64_t g_rcu_epoch = ATOMIC64_INIT(1);
static rcu_slot_t rcu_slots[RCU_MAX_SLOTS];

static spinlock_t rcu_cb_lock = SPINLOCK_INIT;
static rcu_head_t *rcu_cb_head = NULL;
static rcu_head_t *rcu_cb_tail = NULL;

static inline uint32_t rcu_current_slot(void) {
#ifdef MYOS_HOST_TEST
    return 0;
#else
    return (uint32_t)smp_get_current_id() % RCU_MAX_SLOTS;
#endif
}

void rcu_init(void) {
    atomic64_set(&g_rcu_epoch, 1);
    for (uint32_t i = 0; i < RCU_MAX_SLOTS; i++) {
        atomic64_set(&rcu_slots[i].active_epoch, 0);
        rcu_slots[i].nesting = 0;
    }
    spinlock_init(&rcu_cb_lock);
    rcu_cb_head = NULL;
    rcu_cb_tail = NULL;
}

void rcu_read_lock_slot(uint32_t slot) {
    slot %= RCU_MAX_SLOTS;
    if (rcu_slots[slot].nesting++ == 0) {
        int64_t ep = atomic64_read(&g_rcu_epoch);
        atomic64_set(&rcu_slots[slot].active_epoch, ep);
        mb();
    }
}

void rcu_read_unlock_slot(uint32_t slot) {
    slot %= RCU_MAX_SLOTS;
    if (rcu_slots[slot].nesting > 0 && --rcu_slots[slot].nesting == 0) {
        mb();
        atomic64_set(&rcu_slots[slot].active_epoch, 0);
    }
}

void rcu_read_lock(void) {
    rcu_read_lock_slot(rcu_current_slot());
}

void rcu_read_unlock(void) {
    rcu_read_unlock_slot(rcu_current_slot());
}

void synchronize_rcu(void) {
    /* Advance the global epoch; any reader entering after this observes
     * epoch >= target and does not hold references to pre-existing objects. */
    int64_t target = atomic64_add_fetch(&g_rcu_epoch, 1);
    mb();

    for (uint32_t i = 0; i < RCU_MAX_SLOTS; i++) {
        for (;;) {
            int64_t ep = atomic64_read(&rcu_slots[i].active_epoch);
            if (ep == 0 || ep >= target) break;
#ifndef MYOS_HOST_TEST
            if (scheduler_is_running()) {
                uint64_t flags = 0;
                __asm__ volatile("pushfq; popq %0" : "=r"(flags));
                if (flags & (1ULL << 9)) {
                    scheduler_schedule();
                    continue;
                }
            }
#endif
            cpu_relax();
        }
    }
    rcu_process_callbacks();
}

void call_rcu(rcu_head_t *head, rcu_callback_t cb) {
    if (!head || !cb) return;
    head->func = cb;
    head->next = NULL;

    uint64_t flags = spin_lock_irqsave(&rcu_cb_lock);
    head->gp_epoch = atomic64_read(&g_rcu_epoch) + 1;
    if (rcu_cb_tail) {
        rcu_cb_tail->next = head;
        rcu_cb_tail = head;
    } else {
        rcu_cb_head = rcu_cb_tail = head;
    }
    spin_unlock_irqrestore(&rcu_cb_lock, flags);
}

uint32_t rcu_process_callbacks(void) {
    uint32_t ran = 0;
    int64_t cur_ep = atomic64_read(&g_rcu_epoch);

    for (;;) {
        uint64_t flags = spin_lock_irqsave(&rcu_cb_lock);
        rcu_head_t *prev = NULL;
        rcu_head_t *cur = rcu_cb_head;
        rcu_head_t *ready = NULL;
        while (cur) {
            if (cur_ep >= cur->gp_epoch) {
                /* Verify no pre-existing reader is still in an older epoch. */
                int blocked = 0;
                for (uint32_t i = 0; i < RCU_MAX_SLOTS; i++) {
                    int64_t rep = atomic64_read(&rcu_slots[i].active_epoch);
                    if (rep != 0 && rep < cur->gp_epoch) {
                        blocked = 1;
                        break;
                    }
                }
                if (!blocked) {
                    if (prev) prev->next = cur->next;
                    else rcu_cb_head = cur->next;
                    if (rcu_cb_tail == cur) rcu_cb_tail = prev;
                    cur->next = NULL;
                    ready = cur;
                    break;
                }
            }
            prev = cur;
            cur = cur->next;
        }
        spin_unlock_irqrestore(&rcu_cb_lock, flags);

        if (!ready) break;
        ready->func(ready);
        ran++;
    }
    return ran;
}
