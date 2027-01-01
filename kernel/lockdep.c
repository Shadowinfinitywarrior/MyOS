#include "../include/lockdep.h"
#include "../lib/printf.h"

#define LOCKDEP_MAX_CPUS   16U
#define LOCKDEP_MAX_DEPTH  16U
#define LOCKDEP_MAX_EDGES  128U

typedef struct {
    const void *prev;
    const void *next;
} lockdep_edge_t;

static volatile uint32_t ld_guard = 0;
static const void *held_stack[LOCKDEP_MAX_CPUS][LOCKDEP_MAX_DEPTH];
static uint32_t held_depth[LOCKDEP_MAX_CPUS];
static lockdep_edge_t edges[LOCKDEP_MAX_EDGES];
static uint32_t edge_count = 0;
static uint32_t g_lockdep_violations = 0;
static uint32_t g_test_cpu = 0;

#ifndef MYOS_HOST_TEST
extern uint8_t smp_get_current_id(void);
extern void kernel_panic(const char *msg, const char *file, int line);
#endif

static inline void ld_lock(void) {
    while (1) {
        uint32_t old;
        __asm__ volatile("lock xchgl %0, %1" : "=r"(old), "+m"(ld_guard) : "0"(1) : "memory");
        if (old == 0) break;
        __asm__ volatile("pause");
    }
}

static inline void ld_unlock(void) {
    __asm__ volatile("" ::: "memory");
    ld_guard = 0;
}

uint32_t lockdep_cpu_id(void) {
#ifdef MYOS_HOST_TEST
    return g_test_cpu;
#else
    uint32_t id = (uint32_t)smp_get_current_id();
    return (id < LOCKDEP_MAX_CPUS) ? id : 0;
#endif
}

void lockdep_set_test_cpu(uint32_t cpu) {
    g_test_cpu = (cpu < LOCKDEP_MAX_CPUS) ? cpu : 0;
}

void lockdep_reset(void) {
    ld_lock();
    for (uint32_t c = 0; c < LOCKDEP_MAX_CPUS; c++) {
        held_depth[c] = 0;
        for (uint32_t d = 0; d < LOCKDEP_MAX_DEPTH; d++) {
            held_stack[c][d] = NULL;
        }
    }
    edge_count = 0;
    g_lockdep_violations = 0;
    g_test_cpu = 0;
    ld_unlock();
}

void lockdep_report(const char *kind, const void *lock) {
    g_lockdep_violations++;
    kprintf("[LOCKDEP] %s (lock=%p, cpu=%u, total=%u)\n",
            kind, lock, lockdep_cpu_id(), g_lockdep_violations);
#ifndef MYOS_HOST_TEST
    kernel_panic("Deadlock or lock misuse detected", __FILE__, __LINE__);
#endif
}

/* BFS reachability from `src` to `dst` in the recorded lock-order graph. */
static int lockdep_path_exists(const void *src, const void *dst) {
    const void *queue[LOCKDEP_MAX_EDGES];
    uint32_t qhead = 0, qtail = 0;
    queue[qtail++] = src;

    while (qhead < qtail) {
        const void *cur = queue[qhead++];
        if (cur == dst) return 1;
        for (uint32_t i = 0; i < edge_count; i++) {
            if (edges[i].prev != cur) continue;
            const void *nxt = edges[i].next;
            if (nxt == dst) return 1;
            int seen = 0;
            for (uint32_t k = 0; k < qtail; k++) {
                if (queue[k] == nxt) { seen = 1; break; }
            }
            if (!seen && qtail < LOCKDEP_MAX_EDGES) {
                queue[qtail++] = nxt;
            }
        }
    }
    return 0;
}

void lockdep_on_acquire(const void *lock, const char *file, int line) {
    (void)file;
    (void)line;
    uint32_t cpu = lockdep_cpu_id();
    ld_lock();
    uint32_t depth = held_depth[cpu];
    for (uint32_t i = 0; i < depth; i++) {
        const void *prev = held_stack[cpu][i];
        if (prev == lock) {
            ld_unlock();
            lockdep_report("recursive lock acquisition", lock);
            return;
        }
        /* If lock ->* prev already exists, acquiring prev -> lock creates a cycle. */
        if (lockdep_path_exists(lock, prev)) {
            ld_unlock();
            lockdep_report("lock-order inversion (AB-BA)", lock);
            return;
        }
        int exists = 0;
        for (uint32_t e = 0; e < edge_count; e++) {
            if (edges[e].prev == prev && edges[e].next == lock) {
                exists = 1;
                break;
            }
        }
        if (!exists && edge_count < LOCKDEP_MAX_EDGES) {
            edges[edge_count].prev = prev;
            edges[edge_count].next = lock;
            edge_count++;
        }
    }
    ld_unlock();
}

void lockdep_on_acquired(const void *lock) {
    uint32_t cpu = lockdep_cpu_id();
    ld_lock();
    uint32_t depth = held_depth[cpu];
    if (depth < LOCKDEP_MAX_DEPTH) {
        held_stack[cpu][depth] = lock;
        held_depth[cpu] = depth + 1;
    }
    ld_unlock();
}

void lockdep_on_release(const void *lock) {
    uint32_t cpu = lockdep_cpu_id();
    ld_lock();
    uint32_t depth = held_depth[cpu];
    for (uint32_t i = depth; i > 0; i--) {
        if (held_stack[cpu][i - 1] == lock) {
            for (uint32_t j = i - 1; j + 1 < depth; j++) {
                held_stack[cpu][j] = held_stack[cpu][j + 1];
            }
            held_depth[cpu] = depth - 1;
            ld_unlock();
            return;
        }
    }
    ld_unlock();
}

uint32_t lockdep_get_violation_count(void) {
    return g_lockdep_violations;
}
