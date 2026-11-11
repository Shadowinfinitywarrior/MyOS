#ifndef KERNEL_SERVICE_H
#define KERNEL_SERVICE_H

#include "types.h"

#define SERVICE_MAX_COUNT   16
#define SERVICE_NAME_MAX    32
#define SERVICE_DESC_MAX    64
#define SERVICE_DEPS_MAX    64

typedef enum {
    SERVICE_STATE_STOPPED = 0,
    SERVICE_STATE_RUNNING = 1,
    SERVICE_STATE_FAILED  = 2
} service_state_t;

typedef enum {
    RESTART_NEVER      = 0,
    RESTART_ON_FAILURE = 1,
    RESTART_ALWAYS     = 2
} service_restart_policy_t;

typedef struct service_entry {
    char name[SERVICE_NAME_MAX];
    char description[SERVICE_DESC_MAX];
    char category[16];                /* "system" or "desktop" */
    char dependencies[SERVICE_DEPS_MAX];
    service_state_t state;
    service_restart_policy_t restart_policy;
    uint32_t pid;
    uint32_t crash_count;
    uint32_t restart_count;
    uint64_t last_start_time;
    bool enabled;
} service_entry_t;

void service_init(void);
int  service_register(const char *name, const char *description, const char *category,
                      service_restart_policy_t restart_policy, const char *deps);
int  service_start(const char *name);
int  service_stop(const char *name);
int  service_restart(const char *name);
int  service_status(const char *name, char *out, size_t max_len);
int  service_list(char *out, size_t max_len);
void service_report_crash(const char *name);
void service_supervise(void);
int  service_count(void);
const service_entry_t *service_get(int index);

#endif /* KERNEL_SERVICE_H */
