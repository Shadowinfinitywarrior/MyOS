#ifndef KERNEL_RLIMIT_H
#define KERNEL_RLIMIT_H
#include "../include/types.h"
#include "process.h"

/* getrlimit/setrlimit buffer: two 64-bit words (current, maximum). */
struct rlimit {
    uint64_t cur;
    uint64_t max;
};

void rlimit_init(void);

/* Seed the default limits into a fresh process control block. The kernel
 * cannot hook process creation from here, so process.c / the fork path must
 * call this once per new process (and rlimit_inherit() on fork). */
void rlimit_defaults(process_t *p);
void rlimit_inherit(process_t *dst, const process_t *src);

int32_t rl_sys_getrlimit(uint64_t which, uint64_t buf, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t rl_sys_setrlimit(uint64_t which, uint64_t buf, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);

/* Enforcement helpers: call these from the syscall paths that create the
 * resource. Each returns true when the action is allowed. A limit of 0 means
 * "no limit". */
bool rlimit_fd_allowed(process_t *p);
bool rlimit_task_allowed(process_t *p);
bool rlimit_memory_allowed(process_t *p, uint64_t extra_bytes);
bool rlimit_cpu_exceeded(process_t *p);

#endif