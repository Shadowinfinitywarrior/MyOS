#ifndef VPN_H
#define VPN_H

#include "../include/types.h"

#define VPN_MAX_PEERS 8
#define VPN_KEY_SIZE  32U
#define VPN_TAG_SIZE  16U

typedef struct vpn_peer {
    uint8_t  used;
    uint8_t  pubkey[VPN_KEY_SIZE];
    uint8_t  send_key[VPN_KEY_SIZE];
    uint8_t  recv_key[VPN_KEY_SIZE];
    uint32_t endpoint_ip;
    uint16_t endpoint_port;
    uint32_t allowed_ip;
    uint32_t allowed_mask;
    uint64_t tx_nonce;
    uint64_t rx_max_nonce;
    uint64_t rx_packets;
    uint64_t tx_packets;
} vpn_peer_t;

typedef struct vpn_pkt_hdr {
    uint8_t  type; /* 4 = transport data */
    uint8_t  rsvd[3];
    uint32_t receiver_idx;
    uint64_t counter;
} PACKED vpn_pkt_hdr_t;

void vpn_init(void);
int  vpn_add_peer(const uint8_t pubkey[VPN_KEY_SIZE], const uint8_t send_key[VPN_KEY_SIZE],
                  const uint8_t recv_key[VPN_KEY_SIZE], uint32_t endpoint_ip,
                  uint16_t endpoint_port, uint32_t allowed_ip, uint32_t allowed_mask);
int  vpn_route_peer(uint32_t dst_ip);
int  vpn_encapsulate(int peer_idx, const uint8_t *plain, size_t plain_len,
                     uint8_t *out_pkt, size_t cap, size_t *out_len);
int  vpn_decapsulate(int peer_idx, const uint8_t *pkt, size_t pkt_len,
                     uint8_t *out_plain, size_t cap, size_t *out_len);
const vpn_peer_t *vpn_get_peer(int peer_idx);

#endif
