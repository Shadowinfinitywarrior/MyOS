#ifndef MYOS_ATOMIC_H
#define MYOS_ATOMIC_H

#include "types.h"

/* Compiler and hardware memory barriers for x86-64 SMP. */
#ifndef barrier
#define barrier()   __asm__ volatile("" ::: "memory")
#endif
#ifndef mb
#define mb()        __asm__ volatile("mfence" ::: "memory")
#endif
#ifndef rmb
#define rmb()       __asm__ volatile("lfence" ::: "memory")
#endif
#ifndef wmb
#define wmb()       __asm__ volatile("sfence" ::: "memory")
#endif
#ifndef cpu_relax
#define cpu_relax() __asm__ volatile("pause" ::: "memory")
#endif

typedef struct {
    volatile int32_t counter;
} atomic32_t;

typedef struct {
    volatile int64_t counter;
} atomic64_t;

#define ATOMIC32_INIT(val) { .counter = (val) }
#define ATOMIC64_INIT(val) { .counter = (val) }

static inline int32_t atomic32_read(const atomic32_t *v) {
    return __atomic_load_n(&v->counter, __ATOMIC_SEQ_CST);
}

static inline void atomic32_set(atomic32_t *v, int32_t val) {
    __atomic_store_n(&v->counter, val, __ATOMIC_SEQ_CST);
}

static inline int32_t atomic32_add_fetch(atomic32_t *v, int32_t val) {
    return __atomic_add_fetch(&v->counter, val, __ATOMIC_SEQ_CST);
}

static inline int32_t atomic32_sub_fetch(atomic32_t *v, int32_t val) {
    return __atomic_sub_fetch(&v->counter, val, __ATOMIC_SEQ_CST);
}

static inline int32_t atomic32_inc(atomic32_t *v) {
    return atomic32_add_fetch(v, 1);
}

static inline int32_t atomic32_dec(atomic32_t *v) {
    return atomic32_sub_fetch(v, 1);
}

static inline bool atomic32_dec_and_test(atomic32_t *v) {
    return atomic32_sub_fetch(v, 1) == 0;
}

static inline int32_t atomic32_cmpxchg(atomic32_t *v, int32_t expected, int32_t desired) {
    int32_t exp = expected;
    __atomic_compare_exchange_n(&v->counter, &exp, desired, false,
                                __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return exp;
}

static inline int64_t atomic64_read(const atomic64_t *v) {
    return __atomic_load_n(&v->counter, __ATOMIC_SEQ_CST);
}

static inline void atomic64_set(atomic64_t *v, int64_t val) {
    __atomic_store_n(&v->counter, val, __ATOMIC_SEQ_CST);
}

static inline int64_t atomic64_add_fetch(atomic64_t *v, int64_t val) {
    return __atomic_add_fetch(&v->counter, val, __ATOMIC_SEQ_CST);
}

static inline int64_t atomic64_sub_fetch(atomic64_t *v, int64_t val) {
    return __atomic_sub_fetch(&v->counter, val, __ATOMIC_SEQ_CST);
}

static inline int64_t atomic64_cmpxchg(atomic64_t *v, int64_t expected, int64_t desired) {
    int64_t exp = expected;
    __atomic_compare_exchange_n(&v->counter, &exp, desired, false,
                                __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return exp;
}

#endif
