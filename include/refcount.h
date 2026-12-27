#ifndef MYOS_REFCOUNT_H
#define MYOS_REFCOUNT_H

#include "atomic.h"

/* Thread-safe reference counter built on atomic32_t. */
typedef struct {
    atomic32_t refs;
} refcount_t;

#define REFCOUNT_INIT(n) { .refs = ATOMIC32_INIT(n) }

static inline void refcount_init(refcount_t *r, int32_t initial) {
    atomic32_set(&r->refs, initial);
}

static inline int32_t refcount_read(const refcount_t *r) {
    return atomic32_read(&r->refs);
}

/* Increment only if currently > 0; returns true on success, false on zero. */
static inline bool refcount_inc_not_zero(refcount_t *r) {
    int32_t cur = atomic32_read(&r->refs);
    while (cur > 0) {
        int32_t prev = atomic32_cmpxchg(&r->refs, cur, cur + 1);
        if (prev == cur) {
            return true;
        }
        cur = prev;
    }
    return false;
}

static inline void refcount_inc(refcount_t *r) {
    atomic32_inc(&r->refs);
}

/* Decrement and return true iff the count reached 0 (caller must free).
 * Guards against underflow below 0. */
static inline bool refcount_dec_and_test(refcount_t *r) {
    int32_t cur = atomic32_read(&r->refs);
    while (cur > 0) {
        int32_t prev = atomic32_cmpxchg(&r->refs, cur, cur - 1);
        if (prev == cur) {
            return (cur - 1) == 0;
        }
        cur = prev;
    }
    return false;
}

#endif
