#ifndef KERNEL_SYNC_H
#define KERNEL_SYNC_H
#include "../include/types.h"
void sync_init(void);
int32_t sync_sys_sem_init(uint64_t sem, uint64_t value, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sync_sys_sem_wait(uint64_t sem, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sync_sys_sem_post(uint64_t sem, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sync_sys_sem_destroy(uint64_t sem, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sync_sys_cond_init(uint64_t cond, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sync_sys_cond_wait(uint64_t cond, uint64_t mutex, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sync_sys_cond_signal(uint64_t cond, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sync_sys_cond_broadcast(uint64_t cond, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
int32_t sync_sys_futex(uint64_t addr, uint64_t op, uint64_t val, uint64_t a4, uint64_t a5, uint64_t a6);

/* futex ops */
#define SYNC_FUTEX_WAIT 0
#define SYNC_FUTEX_WAKE 1

#endif