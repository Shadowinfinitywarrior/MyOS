#ifndef MYOS_CRON_H
#define MYOS_CRON_H

#include "../include/types.h"
#include "workqueue.h"

#define CRON_MAX_JOBS 16U

typedef void (*cron_fn_t)(void *arg);

typedef struct {
    uint8_t  used;
    uint8_t  repeat;
    uint32_t interval_ms;
    uint32_t run_count;
    char     name[32];
    cron_fn_t fn;
    void    *arg;
    work_struct_t work;
} cron_job_t;

void cron_init(void);
int  cron_add_job(const char *name, uint32_t delay_ms, uint8_t repeat,
                  cron_fn_t fn, void *arg);
uint32_t cron_job_count(void);

#endif
