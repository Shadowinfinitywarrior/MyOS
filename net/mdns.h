#ifndef MYOS_MDNS_H
#define MYOS_MDNS_H

#include "../include/types.h"

#define MDNS_PORT 5353U
#define MDNS_MCAST_IP 0xE00000FBU /* 224.0.0.251 */

int mdns_build_query(const char *hostname, uint8_t *buf, size_t max_len);

#endif
