#include "gpu_sched.h"
#include "../include/errno.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "driver.h"
#endif

static gpu_bo_t  g_bos[GPU_MAX_BOS];
static gpu_job_t g_jobs[GPU_MAX_JOBS];
static uint8_t   g_guilty_ctx[GPU_MAX_CONTEXTS];
static uint64_t  g_aperture_base = 0xD0000000ULL;
static uint64_t  g_aperture_end  = 0xE0000000ULL;
static uint64_t  g_next_va       = 0xD0000000ULL;
static uint32_t  g_next_handle   = 1;
static uint32_t  g_next_fence    = 1;
static uint32_t  g_reset_count   = 0;
static gpu_desktop_recover_cb_t g_recover_cb = NULL;

void gpu_sched_init(uint64_t aperture_base, uint64_t aperture_size) {
    memset(g_bos, 0, sizeof(g_bos));
    memset(g_jobs, 0, sizeof(g_jobs));
    memset(g_guilty_ctx, 0, sizeof(g_guilty_ctx));
    g_aperture_base = aperture_base ? aperture_base : 0xD0000000ULL;
    g_aperture_end = g_aperture_base + (aperture_size ? aperture_size : 0x10000000ULL);
    g_next_va = g_aperture_base;
    g_next_handle = 1;
    g_next_fence = 1;
    g_reset_count = 0;
    g_recover_cb = NULL;
#ifndef MYOS_HOST_TEST
    driver_register("gpu_sched", "graphics", "ready",
                    "GPU Memory Manager, Command Scheduler & Hang Recovery");
#endif
}

uint32_t gpu_bo_alloc(uint64_t size) {
    if (size == 0) return 0;
    uint64_t aligned = ALIGN_UP(size, 4096ULL);
    if (g_next_va + aligned > g_aperture_end) return 0;
    for (int i = 0; i < GPU_MAX_BOS; i++) {
        if (!g_bos[i].used) {
            g_bos[i].used = 1;
            g_bos[i].handle = g_next_handle++;
            g_bos[i].size = aligned;
            g_bos[i].gpu_va = g_next_va;
            g_bos[i].refcount = 1;
            g_bos[i].pinned = 0;
            g_next_va += aligned;
            return g_bos[i].handle;
        }
    }
    return 0;
}

int gpu_bo_free(uint32_t handle) {
    for (int i = 0; i < GPU_MAX_BOS; i++) {
        if (g_bos[i].used && g_bos[i].handle == handle) {
            if (g_bos[i].refcount > 1) {
                g_bos[i].refcount--;
                return 0;
            }
            memset(&g_bos[i], 0, sizeof(gpu_bo_t));
            return 0;
        }
    }
    return -ENOENT;
}

const gpu_bo_t *gpu_bo_get(uint32_t handle) {
    for (int i = 0; i < GPU_MAX_BOS; i++) {
        if (g_bos[i].used && g_bos[i].handle == handle) return &g_bos[i];
    }
    return NULL;
}

uint32_t gpu_sched_submit(uint32_t ctx_id, uint32_t bo_handle, uint8_t priority,
                          uint64_t now_tick, uint64_t timeout_ticks) {
    if (!gpu_bo_get(bo_handle)) return 0;
    if (ctx_id < GPU_MAX_CONTEXTS && g_guilty_ctx[ctx_id]) return 0;

    for (int i = 0; i < GPU_MAX_JOBS; i++) {
        if (!g_jobs[i].used) {
            g_jobs[i].used = 1;
            g_jobs[i].fence_id = g_next_fence++;
            g_jobs[i].ctx_id = ctx_id;
            g_jobs[i].bo_handle = bo_handle;
            g_jobs[i].priority = priority;
            g_jobs[i].state = GPU_JOB_RUNNING;
            g_jobs[i].status = 0;
            g_jobs[i].submit_tick = now_tick;
            g_jobs[i].timeout_ticks = timeout_ticks ? timeout_ticks : 100ULL;
            return g_jobs[i].fence_id;
        }
    }
    return 0;
}

int gpu_sched_complete(uint32_t fence_id, int status) {
    for (int i = 0; i < GPU_MAX_JOBS; i++) {
        if (g_jobs[i].used && g_jobs[i].fence_id == fence_id) {
            g_jobs[i].state = (status == 0) ? GPU_JOB_DONE : GPU_JOB_FAILED;
            g_jobs[i].status = status;
            return 0;
        }
    }
    return -ENOENT;
}

int gpu_sched_watchdog(uint64_t now_tick) {
    int hung = 0;
    for (int i = 0; i < GPU_MAX_JOBS; i++) {
        if (!g_jobs[i].used || g_jobs[i].state != GPU_JOB_RUNNING) continue;
        if (now_tick - g_jobs[i].submit_tick >= g_jobs[i].timeout_ticks) {
            g_jobs[i].state = GPU_JOB_FAILED;
            g_jobs[i].status = -EIO;
            if (g_jobs[i].ctx_id < GPU_MAX_CONTEXTS) {
                g_guilty_ctx[g_jobs[i].ctx_id] = 1;
            }
            hung++;
        }
    }
    if (hung > 0) {
        g_reset_count++;
        if (g_recover_cb) g_recover_cb(g_reset_count);
    }
    return hung;
}

void gpu_sched_set_recovery_cb(gpu_desktop_recover_cb_t cb) {
    g_recover_cb = cb;
}

uint32_t gpu_sched_reset_count(void) {
    return g_reset_count;
}

int gpu_sched_ctx_is_guilty(uint32_t ctx_id) {
    if (ctx_id >= GPU_MAX_CONTEXTS) return 0;
    return g_guilty_ctx[ctx_id];
}

const gpu_job_t *gpu_sched_get_job(uint32_t fence_id) {
    for (int i = 0; i < GPU_MAX_JOBS; i++) {
        if (g_jobs[i].used && g_jobs[i].fence_id == fence_id) return &g_jobs[i];
    }
    return NULL;
}
