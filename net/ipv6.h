#ifndef MYOS_IPV6_H
#define MYOS_IPV6_H

#include "../include/types.h"

#define IPV6_NEXT_ICMPV6 58

typedef struct {
    uint32_t ver_tc_fl;
    uint16_t payload_len;
    uint8_t  next_hdr;
    uint8_t  hop_limit;
    uint8_t  src[16];
    uint8_t  dst[16];
} __attribute__((packed)) ipv6_hdr_t;

void ipv6_init(const uint8_t mac[6]);
void ipv6_get_link_local(uint8_t out[16]);
int  ipv6_handle_packet(const uint8_t *buf, uint16_t len);

#endif
