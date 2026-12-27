#ifndef MYOS_NTP_H
#define MYOS_NTP_H

#include "../include/types.h"

#define NTP_PACKET_SIZE 48U
#define NTP_UNIX_OFFSET 2208988800ULL

void ntp_build_request(uint8_t pkt[NTP_PACKET_SIZE]);
int  ntp_parse_response(const uint8_t pkt[NTP_PACKET_SIZE], uint64_t *unix_sec_out);

#endif
