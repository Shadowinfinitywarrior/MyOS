#ifndef _SHIM_STDATOMIC_H
#define _SHIM_STDATOMIC_H
#include <stdint.h>
typedef _Atomic int atomic_int;
typedef _Atomic uint32_t atomic_uint_least32_t;
typedef _Atomic uint64_t atomic_uint_least64_t;
#define atomic_load(p)         __atomic_load_n((p), __ATOMIC_SEQ_CST)
#define atomic_store(p, v)     __atomic_store_n((p), (v), __ATOMIC_SEQ_CST)
#define atomic_exchange(p, v)  __atomic_exchange_n((p), (v), __ATOMIC_SEQ_CST)
#define atomic_fetch_add(p, v) __atomic_fetch_add((p), (v), __ATOMIC_SEQ_CST)
#define atomic_fetch_sub(p, v) __atomic_fetch_sub((p), (v), __ATOMIC_SEQ_CST)
#define atomic_fetch_and(p, v) __atomic_fetch_and((p), (v), __ATOMIC_SEQ_CST)
#define atomic_fetch_or(p, v)  __atomic_fetch_or((p), (v), __ATOMIC_SEQ_CST)
#define atomic_fetch_xor(p, v) __atomic_fetch_xor((p), (v), __ATOMIC_SEQ_CST)
#define atomic_compare_exchange_strong(p, exp, des) \
    __atomic_compare_exchange_n((p), (exp), (des), 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)
#endif
