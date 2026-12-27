#include "ipv6.h"
#include "byteorder.h"
#include "../lib/string.h"

static uint8_t g_ll_addr[16];

void ipv6_init(const uint8_t mac[6]) {
    memset(g_ll_addr, 0, sizeof(g_ll_addr));
    g_ll_addr[0] = 0xFE;
    g_ll_addr[1] = 0x80;
    if (mac) {
        g_ll_addr[8]  = (uint8_t)(mac[0] ^ 0x02U);
        g_ll_addr[9]  = mac[1];
        g_ll_addr[10] = mac[2];
        g_ll_addr[11] = 0xFF;
        g_ll_addr[12] = 0xFE;
        g_ll_addr[13] = mac[3];
        g_ll_addr[14] = mac[4];
        g_ll_addr[15] = mac[5];
    }
}

void ipv6_get_link_local(uint8_t out[16]) {
    if (out) memcpy(out, g_ll_addr, 16);
}

int ipv6_handle_packet(const uint8_t *buf, uint16_t len) {
    if (!buf || len < sizeof(ipv6_hdr_t)) return -1;
    const ipv6_hdr_t *hdr = (const ipv6_hdr_t *)buf;
    uint8_t ver = (uint8_t)((ntohl(hdr->ver_tc_fl) >> 28) & 0xFU);
    if (ver != 6U) return -1;
    uint16_t plen = ntohs(hdr->payload_len);
    if ((uint32_t)sizeof(ipv6_hdr_t) + plen > len) return -1;
    /* ICMPv6 Neighbor Solicitation (135) / Advertisement (136) */
    if (hdr->next_hdr == IPV6_NEXT_ICMPV6 && plen >= 24) {
        uint8_t icmp_type = buf[sizeof(ipv6_hdr_t)];
        if (icmp_type == 135 || icmp_type == 136) return 0;
    }
    return 0;
}
