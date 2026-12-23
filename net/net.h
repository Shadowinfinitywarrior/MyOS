#ifndef NET_H
#define NET_H

#include "../include/types.h"

#define NET_BUFSIZE 2048
#define NET_MAX_PACKET 1500

typedef struct net_buf {
    uint8_t  data[NET_MAX_PACKET];
    uint16_t len;
    uint32_t timestamp;
} net_buf_t;

typedef struct net_driver {
    int   (*init)(void);
    int   (*send)(uint8_t *buf, uint16_t len);
    int   (*recv)(uint8_t *buf, uint16_t max_len);
} net_driver_t;

typedef struct net_stats {
    uint64_t tx_packets;
    uint64_t tx_bytes;
    uint64_t rx_packets;
    uint64_t rx_bytes;
    bool     link_enabled;
    bool     driver_ready;
    char     driver_name[32];
} net_stats_t;

int net_init(void);
int net_send(uint8_t *buf, uint16_t len);
int net_recv(uint8_t *buf, uint16_t max_len);
void net_poll(void);
void net_set_link_enabled(bool enabled);
bool net_is_link_enabled(void);
void net_set_driver_name(const char *name);
void net_get_stats(net_stats_t *out);

extern net_driver_t *net_current_driver;
void net_register_driver(net_driver_t *drv);

#endif
