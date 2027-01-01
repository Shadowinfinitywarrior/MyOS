#ifndef LOCKDEP_H
#define LOCKDEP_H

#include "types.h"

void lockdep_reset(void);
uint32_t lockdep_cpu_id(void);
void lockdep_set_test_cpu(uint32_t cpu);
void lockdep_on_acquire(const void *lock, const char *file, int line);
void lockdep_on_acquired(const void *lock);
void lockdep_on_release(const void *lock);
void lockdep_report(const char *kind, const void *lock);
uint32_t lockdep_get_violation_count(void);

#endif
