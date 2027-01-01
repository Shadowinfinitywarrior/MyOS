#include "udp.h"
#include "ip.h"
#include "byteorder.h"
#include "../lib/string.h"

int udp_init(void) { return 0; }

/* RFC 1071 one's-complement sum over big-endian 16-bit words. The pseudo
 * header is materialised in wire order so the same routine sums it and the
 * segment; the checksum field itself must read as zero while summing. Returns
 * the host-order checksum; callers store it with htons(). */
static uint16_t udp_checksum(uint32_t src_ip, uint32_t dst_ip, uint8_t *pkt, uint16_t len) {
    uint32_t sum = 0;
    uint8_t ph[12];
    uint32_t s = htonl(src_ip), d = htonl(dst_ip);
    memcpy(ph, &s, 4);
    memcpy(ph + 4, &d, 4);
    ph[8] = 0;
    ph[9] = IPV4_PROTO_UDP;
    uint16_t l = htons(len);
    memcpy(ph + 10, &l, 2);
    for (int i = 0; i < 12; i += 2) sum += ((uint32_t)ph[i] << 8) | ph[i + 1];
    for (uint16_t i = 0; i + 1 < len; i += 2) {
        sum += ((uint32_t)pkt[i] << 8) | pkt[i + 1];
    }
    if (len & 1) sum += (uint32_t)pkt[len - 1] << 8;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    uint16_t cs = (uint16_t)~sum;
    return cs ? cs : 0xFFFF;
}

int udp_send(uint32_t dst, uint16_t src_port, uint16_t dst_port, uint8_t *payload, uint16_t len) {
    if (!payload || len == 0 || len > 1472) return -1;
    uint8_t pkt[1500];
    udp_hdr_t *hdr = (udp_hdr_t *)pkt;
    hdr->src_port = htons(src_port);
    hdr->dst_port = htons(dst_port);
    hdr->len = htons((uint16_t)(sizeof(udp_hdr_t) + len));
    hdr->checksum = 0;
    memcpy(pkt + sizeof(udp_hdr_t), payload, len);
    hdr->checksum = htons(udp_checksum(ip_get_my_ip(), dst, pkt, (uint16_t)(sizeof(udp_hdr_t) + len)));
    int ret = ip_send(dst, IPV4_PROTO_UDP, pkt, sizeof(udp_hdr_t) + len);
    return ret < 0 ? -1 : 0;
}

int udp_recv_ex(uint8_t *buf, uint16_t max_len, uint32_t *src_ip, uint16_t *src_port, uint16_t *dst_port) {
    if (!buf || !src_ip || !src_port) return -1;
    uint8_t pkt[1500];
    /* Pass full packet buffer capacity to ip_recv so the 20-byte IPv4 header
     * does not truncate replies whose payload approaches max_len. */
    int len = ip_recv(pkt, (uint16_t)sizeof(pkt), src_ip);
    if (len < (int)sizeof(udp_hdr_t)) return -1;
    udp_hdr_t *hdr = (udp_hdr_t *)pkt;
    uint16_t udp_len = ntohs(hdr->len);
    if (udp_len < sizeof(udp_hdr_t) || udp_len > (uint16_t)len) return -1;
    uint16_t payload_len = (uint16_t)(udp_len - sizeof(udp_hdr_t));
    if (payload_len > max_len) payload_len = max_len;
    *src_port = ntohs(hdr->src_port);
    if (dst_port) *dst_port = ntohs(hdr->dst_port);
    memcpy(buf, pkt + sizeof(udp_hdr_t), payload_len);
    return (int)payload_len;
}

int udp_recv(uint8_t *buf, uint16_t max_len, uint32_t *src_ip, uint16_t *src_port) {
    return udp_recv_ex(buf, max_len, src_ip, src_port, NULL);
}
