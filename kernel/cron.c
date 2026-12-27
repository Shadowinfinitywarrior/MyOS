#include "cron.h"
#include "../include/errno.h"
#include "../include/spinlock.h"
#include "../lib/string.h"

static spinlock_t cron_lock = SPINLOCK_INIT;
static cron_job_t cron_jobs[CRON_MAX_JOBS];
static uint32_t g_cron_count = 0;

static void cron_trampoline(void *arg) {
    cron_job_t *job = (cron_job_t *)arg;
    if (!job || !job->used || !job->fn) return;
    job->run_count++;
    job->fn(job->arg);
    if (job->repeat && job->used) {
        schedule_delayed_work(&job->work, job->interval_ms);
    } else {
        job->used = 0;
    }
}

void cron_init(void) {
    uint64_t flags = spin_lock_irqsave(&cron_lock);
    memset(cron_jobs, 0, sizeof(cron_jobs));
    g_cron_count = 0;
    spin_unlock_irqrestore(&cron_lock, flags);
}

int cron_add_job(const char *name, uint32_t delay_ms, uint8_t repeat,
                 cron_fn_t fn, void *arg) {
    if (!name || !fn) return -EINVAL;
    uint64_t flags = spin_lock_irqsave(&cron_lock);
    for (int i = 0; i < (int)CRON_MAX_JOBS; i++) {
        if (!cron_jobs[i].used) {
            cron_job_t *j = &cron_jobs[i];
            memset(j, 0, sizeof(*j));
            j->used = 1;
            j->repeat = repeat ? 1 : 0;
            j->interval_ms = delay_ms;
            strncpy(j->name, name, sizeof(j->name) - 1);
            j->fn = fn;
            j->arg = arg;
            work_init(&j->work, cron_trampoline, j);
            g_cron_count++;
            spin_unlock_irqrestore(&cron_lock, flags);
            schedule_delayed_work(&j->work, delay_ms);
            return i;
        }
    }
    spin_unlock_irqrestore(&cron_lock, flags);
    return -ENOSPC;
}

uint32_t cron_job_count(void) {
    return g_cron_count;
}
