#ifndef MYOS_ROUTE_H
#define MYOS_ROUTE_H

#include "../include/types.h"

#define ROUTE_MAX 16U

typedef struct {
    uint8_t  used;
    uint32_t network;
    uint32_t netmask;
    uint32_t gateway;
    uint32_t metric;
} route_entry_t;

void route_init(void);
int  route_add(uint32_t network, uint32_t netmask, uint32_t gateway, uint32_t metric);
uint32_t route_lookup_next_hop(uint32_t dst_ip);

#endif
