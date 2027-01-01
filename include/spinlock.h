#ifndef SPINLOCK_H
#define SPINLOCK_H

#include "types.h"
#include "system.h"
#ifdef MYOS_DEBUG
#include "lockdep.h"
#endif

typedef struct {
    volatile uint32_t lock;
    uint32_t cpu;          /* owner CPU ID (debug) */
    uint32_t depth;        /* recursion depth (debug) */
} spinlock_t;

#define SPINLOCK_INIT { .lock = 0, .cpu = 0xFFFFFFFF, .depth = 0 }

static inline void spinlock_init(spinlock_t *s) {
    s->lock = 0;
    s->cpu = 0xFFFFFFFF;
    s->depth = 0;
}

static inline void spin_lock(spinlock_t *s) {
#ifdef MYOS_DEBUG
    uint32_t cpu = lockdep_cpu_id();
    if (s->lock && s->cpu == cpu) {
        lockdep_report("spinlock self-deadlock", s);
#ifdef MYOS_HOST_TEST
        return;
#endif
    }
    lockdep_on_acquire(s, __FILE__, __LINE__);
    uint32_t spins = 0;
#endif
    while (1) {
        uint32_t old;
        __asm__ volatile(
            "lock xchgl %0, %1"
            : "=r"(old), "+m"(s->lock)
            : "0"(1)
            : "memory"
        );
        if (old == 0) break;

        while (s->lock) {
            __asm__ volatile("pause");
#ifdef MYOS_DEBUG
            if (++spins == 10000000U) {
                lockdep_report("spinlock contention timeout", s);
#ifdef MYOS_HOST_TEST
                return;
#endif
            }
#endif
        }
    }
#ifdef MYOS_DEBUG
    s->cpu = cpu;
    s->depth = 1;
    lockdep_on_acquired(s);
#endif
}

static inline void spin_unlock(spinlock_t *s) {
#ifdef MYOS_DEBUG
    if (!s->lock) {
        lockdep_report("spinlock double-unlock", s);
#ifdef MYOS_HOST_TEST
        return;
#endif
    } else if (s->cpu != lockdep_cpu_id()) {
        lockdep_report("spinlock unlock by non-owner CPU", s);
    }
    lockdep_on_release(s);
    s->cpu = 0xFFFFFFFF;
    s->depth = 0;
#endif
    __asm__ volatile("" ::: "memory");
    s->lock = 0;
}

static inline uint64_t spin_lock_irqsave(spinlock_t *s) {
    uint64_t flags = 0;
#ifndef MYOS_HOST_TEST
    __asm__ volatile(
        "pushfq\n\t"
        "popq %0\n\t"
        "cli"
        : "=r"(flags)
        :
        : "memory"
    );
#endif
    spin_lock(s);
    return flags;
}

static inline void spin_unlock_irqrestore(spinlock_t *s, uint64_t flags) {
    spin_unlock(s);
#ifndef MYOS_HOST_TEST
    if (flags & (1ULL << 9)) {
        __asm__ volatile("sti");
    }
#else
    (void)flags;
#endif
}

#endif
