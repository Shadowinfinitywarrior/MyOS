#include "ip.h"
#include "eth.h"
#include "firewall.h"
#include "byteorder.h"
#include "../lib/string.h"
#include "../net/socket.h"
#include "../lib/printf.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

static uint32_t my_ip = 0;

uint32_t ip_get_my_ip(void) { return my_ip; }
void ip_set_my_ip(uint32_t ip) { my_ip = ip; }

/* Derive IP from MAC using a simple hash - typically done by DHCP in real systems */
static void derive_ip_from_mac(void) {
    uint8_t mac[6];
    eth_get_mac(mac);
    /* Generate a link-local-ish IP based on MAC (169.254.x.x range would be for LLA) */
    /* For now, use a simple assignment that won't conflict with DHCP */
    my_ip = ((uint32_t)169 << 24) | ((uint32_t)254 << 16) |
            ((uint32_t)mac[3] << 8) | mac[4];
    kprintf("[IP] Derived IP %u.%u.%u.%u from MAC\n",
            (my_ip >> 24) & 0xFF, (my_ip >> 16) & 0xFF,
            (my_ip >> 8) & 0xFF, my_ip & 0xFF);
}

int ip_init(void) {
    my_ip = 0;  /* Will be set by DHCP or static config */
    derive_ip_from_mac();
    return 0;
}

/* One's-complement sum over the buffer read as big-endian 16-bit words (the
 * wire convention): every field in a packet struct is stored big-endian, so
 * checksums must be accumulated the same way regardless of host endianness. */
static uint16_t ones_sum(const uint8_t *b, uint16_t len) {
    uint32_t sum = 0;
    for (uint16_t i = 0; i + 1 < len; i += 2) {
        sum += ((uint32_t)b[i] << 8) | b[i + 1];
    }
    if (len & 1) sum += (uint32_t)b[len - 1] << 8;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)sum;
}

uint16_t ip_checksum(void *buf, uint16_t len) {
    return (uint16_t)~ones_sum((const uint8_t *)buf, len);
}

int ip_send(uint32_t dst, uint8_t proto, uint8_t *payload, uint16_t len) {
    uint16_t dst_port = 0;
    if ((proto == 6 || proto == 17) && payload && len >= 4) {
        dst_port = (uint16_t)(((uint16_t)payload[2] << 8) | payload[3]);
    }
    if (fw_check(FW_DIR_OUT, proto, dst, dst_port) == FW_DROP) {
        return -1;
    }
    static uint16_t ip_id = 0;
    uint8_t pkt[1500];
    ip_hdr_t *hdr = (ip_hdr_t *)pkt;
    hdr->ver_ihl = (IPV4_VERSION << 4) | IPV4_IHL;
    hdr->dscp_ecn = IPV4_DSCP;
    hdr->total_len = htons((uint16_t)(sizeof(ip_hdr_t) + len));
    hdr->id = htons(++ip_id);
    hdr->flags_offset = 0;
    hdr->ttl = IPV4_TTL;
    hdr->protocol = proto;
    hdr->checksum = 0;
    hdr->src_addr = htonl(my_ip);
    hdr->dst_addr = htonl(dst);
    hdr->checksum = htons(ip_checksum(hdr, sizeof(ip_hdr_t)));
    memcpy(pkt + sizeof(ip_hdr_t), payload, len);
    return eth_send(pkt, sizeof(ip_hdr_t) + len, ETH_TYPE_IP);
}

int ip_recv(uint8_t *buf, uint16_t max_len, uint32_t *src) {
    uint8_t pkt[1500];
    int len = eth_recv(pkt, max_len);
    if ((size_t)len < sizeof(ip_hdr_t)) return 0;
    ip_hdr_t *hdr = (ip_hdr_t *)pkt;
    uint32_t sip = ntohl(hdr->src_addr);
    uint16_t dst_port = 0;
    if ((hdr->protocol == 6 || hdr->protocol == 17) &&
        (size_t)len >= sizeof(ip_hdr_t) + 4) {
        const uint8_t *pl = pkt + sizeof(ip_hdr_t);
        dst_port = (uint16_t)(((uint16_t)pl[2] << 8) | pl[3]);
    }
    if (fw_check(FW_DIR_IN, hdr->protocol, sip, dst_port) == FW_DROP) {
        return 0;
    }
    if (src) *src = sip;
    memcpy(buf, pkt + sizeof(ip_hdr_t), len - sizeof(ip_hdr_t));
    return len - sizeof(ip_hdr_t);
}
