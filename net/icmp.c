#include "icmp.h"
#include "ip.h"
#include "byteorder.h"
#include "../lib/string.h"

/* Big-endian one's-complement sum, matching the wire convention (see
 * net/udp.c): packet fields are stored big-endian, so checksums must be
 * accumulated over the same byte order regardless of host endianness. */
static uint16_t icmp_checksum(void *buf, uint16_t len) {
    const uint8_t *b = (const uint8_t *)buf;
    uint32_t sum = 0;
    for (uint16_t i = 0; i + 1 < len; i += 2) {
        sum += ((uint32_t)b[i] << 8) | b[i + 1];
    }
    if (len & 1) sum += (uint32_t)b[len - 1] << 8;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return ~sum;
}

int icmp_init(void) { return 0; }

int icmp_send_echo(uint32_t dst, uint16_t id, uint16_t seq) {
    uint8_t pkt[64];
    icmp_hdr_t *hdr = (icmp_hdr_t *)pkt;
    hdr->type = ICMP_ECHO_REQUEST;
    hdr->code = 0;
    hdr->checksum = 0;
    hdr->id = id;
    hdr->seq = seq;
    hdr->checksum = htons(icmp_checksum(hdr, sizeof(icmp_hdr_t)));
    return ip_send(dst, IPV4_PROTO_ICMP, pkt, sizeof(icmp_hdr_t));
}

int icmp_handle_packet(uint8_t *buf, uint16_t len, uint32_t src_ip) {
    if (len < sizeof(icmp_hdr_t)) return 0;
    icmp_hdr_t *hdr = (icmp_hdr_t *)buf;
    if (hdr->type == ICMP_ECHO_REQUEST) {
        icmp_hdr_t reply;
        reply.type = ICMP_ECHO_REPLY;
        reply.code = 0;
        reply.id = hdr->id;
        reply.seq = hdr->seq;
        reply.checksum = 0;
        reply.checksum = htons(icmp_checksum(&reply, sizeof(icmp_hdr_t)));
        return ip_send(src_ip, IPV4_PROTO_ICMP, (uint8_t *)&reply, sizeof(icmp_hdr_t));
    }
    return 0;
}
