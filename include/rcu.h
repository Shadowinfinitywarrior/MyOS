#ifndef MYOS_RCU_H
#define MYOS_RCU_H

#include "types.h"
#include "atomic.h"

#define RCU_MAX_SLOTS 64U

typedef struct rcu_head {
    struct rcu_head *next;
    void (*func)(struct rcu_head *head);
    int64_t gp_epoch;
} rcu_head_t;

typedef void (*rcu_callback_t)(rcu_head_t *head);

#define rcu_assign_pointer(p, v) \
    do { \
        wmb(); \
        __atomic_store_n(&(p), (v), __ATOMIC_RELEASE); \
    } while (0)

#define rcu_dereference(p) \
    __atomic_load_n(&(p), __ATOMIC_ACQUIRE)

void rcu_init(void);
void rcu_read_lock_slot(uint32_t slot);
void rcu_read_unlock_slot(uint32_t slot);
void rcu_read_lock(void);
void rcu_read_unlock(void);
void synchronize_rcu(void);
void call_rcu(rcu_head_t *head, rcu_callback_t cb);
uint32_t rcu_process_callbacks(void);

#endif
