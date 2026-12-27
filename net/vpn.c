#include "vpn.h"
#include "../lib/crypto.h"
#include "../lib/string.h"

static vpn_peer_t g_peers[VPN_MAX_PEERS];

void vpn_init(void) {
    memset(g_peers, 0, sizeof(g_peers));
}

int vpn_add_peer(const uint8_t pubkey[VPN_KEY_SIZE], const uint8_t send_key[VPN_KEY_SIZE],
                 const uint8_t recv_key[VPN_KEY_SIZE], uint32_t endpoint_ip,
                 uint16_t endpoint_port, uint32_t allowed_ip, uint32_t allowed_mask) {
    if (!pubkey || !send_key || !recv_key) return -1;
    for (int i = 0; i < VPN_MAX_PEERS; i++) {
        if (!g_peers[i].used) {
            memset(&g_peers[i], 0, sizeof(vpn_peer_t));
            g_peers[i].used = 1;
            memcpy(g_peers[i].pubkey, pubkey, VPN_KEY_SIZE);
            memcpy(g_peers[i].send_key, send_key, VPN_KEY_SIZE);
            memcpy(g_peers[i].recv_key, recv_key, VPN_KEY_SIZE);
            g_peers[i].endpoint_ip = endpoint_ip;
            g_peers[i].endpoint_port = endpoint_port;
            g_peers[i].allowed_ip = allowed_ip;
            g_peers[i].allowed_mask = allowed_mask;
            return i;
        }
    }
    return -1;
}

int vpn_route_peer(uint32_t dst_ip) {
    int best = -1;
    uint32_t best_mask = 0;
    for (int i = 0; i < VPN_MAX_PEERS; i++) {
        if (!g_peers[i].used) continue;
        if ((dst_ip & g_peers[i].allowed_mask) == (g_peers[i].allowed_ip & g_peers[i].allowed_mask)) {
            if (best < 0 || g_peers[i].allowed_mask >= best_mask) {
                best = i;
                best_mask = g_peers[i].allowed_mask;
            }
        }
    }
    return best;
}

static void make_nonce(uint64_t counter, uint8_t nonce[CHACHA20_NONCE_SIZE]) {
    memset(nonce, 0, CHACHA20_NONCE_SIZE);
    for (int i = 0; i < 8; i++) nonce[4 + i] = (uint8_t)((counter >> (i * 8)) & 0xFFU);
}

int vpn_encapsulate(int peer_idx, const uint8_t *plain, size_t plain_len,
                    uint8_t *out_pkt, size_t cap, size_t *out_len) {
    if (peer_idx < 0 || peer_idx >= VPN_MAX_PEERS || !g_peers[peer_idx].used) return -1;
    if (!plain || !out_pkt || cap < sizeof(vpn_pkt_hdr_t) + plain_len + VPN_TAG_SIZE) return -1;

    vpn_peer_t *p = &g_peers[peer_idx];
    uint64_t cnt = ++p->tx_nonce;
    vpn_pkt_hdr_t *hdr = (vpn_pkt_hdr_t *)out_pkt;
    memset(hdr, 0, sizeof(*hdr));
    hdr->type = 4;
    hdr->receiver_idx = (uint32_t)peer_idx;
    hdr->counter = cnt;

    uint8_t nonce[CHACHA20_NONCE_SIZE];
    make_nonce(cnt, nonce);
    chacha20_xor(p->send_key, 1, nonce, plain, out_pkt + sizeof(vpn_pkt_hdr_t), plain_len);

    uint8_t mac[32];
    hmac_sha256(p->send_key, VPN_KEY_SIZE, out_pkt, sizeof(vpn_pkt_hdr_t) + plain_len, mac);
    memcpy(out_pkt + sizeof(vpn_pkt_hdr_t) + plain_len, mac, VPN_TAG_SIZE);
    p->tx_packets++;
    if (out_len) *out_len = sizeof(vpn_pkt_hdr_t) + plain_len + VPN_TAG_SIZE;
    return 0;
}

int vpn_decapsulate(int peer_idx, const uint8_t *pkt, size_t pkt_len,
                    uint8_t *out_plain, size_t cap, size_t *out_len) {
    if (peer_idx < 0 || peer_idx >= VPN_MAX_PEERS || !g_peers[peer_idx].used) return -1;
    if (!pkt || !out_plain || pkt_len < sizeof(vpn_pkt_hdr_t) + VPN_TAG_SIZE) return -1;

    vpn_peer_t *p = &g_peers[peer_idx];
    const vpn_pkt_hdr_t *hdr = (const vpn_pkt_hdr_t *)pkt;
    if (hdr->type != 4 || hdr->counter <= p->rx_max_nonce) return -1; /* Replay check */

    size_t cipher_len = pkt_len - sizeof(vpn_pkt_hdr_t) - VPN_TAG_SIZE;
    if (cap < cipher_len) return -1;

    uint8_t mac[32];
    hmac_sha256(p->recv_key, VPN_KEY_SIZE, pkt, sizeof(vpn_pkt_hdr_t) + cipher_len, mac);
    if (!crypto_consttime_eq(mac, pkt + sizeof(vpn_pkt_hdr_t) + cipher_len, VPN_TAG_SIZE)) {
        return -1;
    }

    uint8_t nonce[CHACHA20_NONCE_SIZE];
    make_nonce(hdr->counter, nonce);
    chacha20_xor(p->recv_key, 1, nonce, pkt + sizeof(vpn_pkt_hdr_t), out_plain, cipher_len);
    p->rx_max_nonce = hdr->counter;
    p->rx_packets++;
    if (out_len) *out_len = cipher_len;
    return 0;
}

const vpn_peer_t *vpn_get_peer(int peer_idx) {
    if (peer_idx < 0 || peer_idx >= VPN_MAX_PEERS || !g_peers[peer_idx].used) return NULL;
    return &g_peers[peer_idx];
}
