#ifndef MYOS_AUDIT_H
#define MYOS_AUDIT_H

#include "../include/types.h"

#define AUDIT_RING_SIZE 128U

enum {
    AUDIT_AUTH_OK     = 1,
    AUDIT_AUTH_FAIL   = 2,
    AUDIT_ELEVATE     = 3,
    AUDIT_PERM_DENY   = 4,
    AUDIT_KEYRING     = 5,
    AUDIT_SANDBOX     = 6,
    AUDIT_PKG_VERIFY  = 7,
};

typedef struct {
    uint32_t seq;
    uint32_t timestamp_ms;
    uint32_t uid;
    uint32_t pid;
    uint16_t type;
    int16_t  result;
    char     detail[48];
} audit_event_t;

void audit_init(void);
void audit_log(uint32_t uid, uint32_t pid, uint16_t type, int16_t result, const char *detail);
uint32_t audit_count(void);
uint32_t audit_read_recent(audit_event_t *out, uint32_t max_events);
size_t audit_format(char *buf, size_t buf_size);

#endif
