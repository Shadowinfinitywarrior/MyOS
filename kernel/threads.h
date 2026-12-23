#ifndef KERNEL_THREADS_H
#define KERNEL_THREADS_H
#include "../include/types.h"

/* D7/D11 kernel-half API (see kernel/threads.c).
 *
 * Integration notes for the scheduler owner:
 *  - threads_on_switch() must be called on every context switch, with `next`
 *    being the task being switched to. It restores that task's user FS base
 *    (IA32_FS_BASE) so per-thread TLS survives a switch, and lazily reclaims
 *    dead thread slots. Call it AFTER the runqueue spinlock is released and
 *    BEFORE context_switch() (it takes its own locks and frees memory).
 *  - syscall_table[SYS_SET_THREAD_AREA] (176) is not yet registered; wire it to
 *    thr_sys_set_tls (same ABI as SYS_SET_TLS) when syscall.c allows it.
 */
struct process;
void threads_init(void);
int32_t thr_sys_clone(uint64_t flags, uint64_t stack, uint64_t entry, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t thr_sys_set_tls(uint64_t base, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t thr_sys_setaffinity(uint64_t pid, uint64_t mask, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t thr_sys_getaffinity(uint64_t pid, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);

/* Context-switch hook: per-thread FS base + lazy thread-slot reaping. */
void threads_on_switch(struct process *next);

/* User TLS base recorded for a task (0 = none). Optional helper for the UI. */
uint64_t threads_tls_base(struct process *p);

#endif