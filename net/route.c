#include "route.h"
#include "../include/spinlock.h"
#include "../lib/string.h"

static spinlock_t route_lock = SPINLOCK_INIT;
static route_entry_t route_table[ROUTE_MAX];

void route_init(void) {
    uint64_t flags = spin_lock_irqsave(&route_lock);
    memset(route_table, 0, sizeof(route_table));
    spin_unlock_irqrestore(&route_lock, flags);
}

int route_add(uint32_t network, uint32_t netmask, uint32_t gateway, uint32_t metric) {
    uint64_t flags = spin_lock_irqsave(&route_lock);
    for (int i = 0; i < (int)ROUTE_MAX; i++) {
        if (!route_table[i].used) {
            route_table[i].used = 1;
            route_table[i].network = network & netmask;
            route_table[i].netmask = netmask;
            route_table[i].gateway = gateway;
            route_table[i].metric = metric;
            spin_unlock_irqrestore(&route_lock, flags);
            return 0;
        }
    }
    spin_unlock_irqrestore(&route_lock, flags);
    return -1;
}

uint32_t route_lookup_next_hop(uint32_t dst_ip) {
    uint64_t flags = spin_lock_irqsave(&route_lock);
    int best = -1;
    for (int i = 0; i < (int)ROUTE_MAX; i++) {
        if (!route_table[i].used) continue;
        if ((dst_ip & route_table[i].netmask) != route_table[i].network) continue;
        if (best < 0 || route_table[i].netmask > route_table[best].netmask ||
            (route_table[i].netmask == route_table[best].netmask &&
             route_table[i].metric < route_table[best].metric)) {
            best = i;
        }
    }
    uint32_t hop = (best >= 0) ? (route_table[best].gateway ? route_table[best].gateway : dst_ip) : dst_ip;
    spin_unlock_irqrestore(&route_lock, flags);
    return hop;
}
