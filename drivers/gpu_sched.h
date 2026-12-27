#ifndef GPU_SCHED_H
#define GPU_SCHED_H

#include "../include/types.h"

#define GPU_MAX_BOS      64
#define GPU_MAX_JOBS     64
#define GPU_MAX_CONTEXTS 16

typedef enum {
    GPU_JOB_QUEUED = 0,
    GPU_JOB_RUNNING,
    GPU_JOB_DONE,
    GPU_JOB_FAILED
} gpu_job_state_t;

typedef struct gpu_bo {
    uint32_t handle;
    uint64_t size;
    uint64_t gpu_va;
    uint32_t refcount;
    uint8_t  used;
    uint8_t  pinned;
} gpu_bo_t;

typedef struct gpu_job {
    uint32_t        fence_id;
    uint32_t        ctx_id;
    uint32_t        bo_handle;
    uint8_t         priority;
    gpu_job_state_t state;
    int             status;
    uint64_t        submit_tick;
    uint64_t        timeout_ticks;
    uint8_t         used;
} gpu_job_t;

typedef void (*gpu_desktop_recover_cb_t)(uint32_t reset_count);

void     gpu_sched_init(uint64_t aperture_base, uint64_t aperture_size);
uint32_t gpu_bo_alloc(uint64_t size);
int      gpu_bo_free(uint32_t handle);
const gpu_bo_t *gpu_bo_get(uint32_t handle);

uint32_t gpu_sched_submit(uint32_t ctx_id, uint32_t bo_handle, uint8_t priority,
                          uint64_t now_tick, uint64_t timeout_ticks);
int      gpu_sched_complete(uint32_t fence_id, int status);
int      gpu_sched_watchdog(uint64_t now_tick);
void     gpu_sched_set_recovery_cb(gpu_desktop_recover_cb_t cb);
uint32_t gpu_sched_reset_count(void);
int      gpu_sched_ctx_is_guilty(uint32_t ctx_id);
const gpu_job_t *gpu_sched_get_job(uint32_t fence_id);

#endif
