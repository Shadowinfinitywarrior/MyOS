#ifndef MYOS_PROXY_H
#define MYOS_PROXY_H

#include "../include/types.h"

typedef struct {
    uint8_t  enabled;
    char     host[64];
    uint16_t port;
} proxy_config_t;

void proxy_init(void);
int  proxy_set(uint8_t enabled, const char *host, uint16_t port);
void proxy_get(proxy_config_t *out);

#endif
