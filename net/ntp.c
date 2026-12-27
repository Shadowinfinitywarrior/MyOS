#include "ntp.h"
#include "../lib/string.h"

void ntp_build_request(uint8_t pkt[NTP_PACKET_SIZE]) {
    if (!pkt) return;
    memset(pkt, 0, NTP_PACKET_SIZE);
    pkt[0] = 0x23; /* LI=0, VN=4, Mode=3 (client) */
}

int ntp_parse_response(const uint8_t pkt[NTP_PACKET_SIZE], uint64_t *unix_sec_out) {
    if (!pkt || !unix_sec_out) return -1;
    uint8_t mode = pkt[0] & 0x07U;
    if (mode != 4U && mode != 5U) return -1; /* server or broadcast */
    uint32_t secs = ((uint32_t)pkt[40] << 24) |
                    ((uint32_t)pkt[41] << 16) |
                    ((uint32_t)pkt[42] << 8)  |
                    ((uint32_t)pkt[43]);
    if (secs < (uint32_t)NTP_UNIX_OFFSET) return -1;
    *unix_sec_out = (uint64_t)secs - NTP_UNIX_OFFSET;
    return 0;
}
