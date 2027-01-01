#include "dhcp.h"
#include "udp.h"
#include "../kernel/timer.h"
#include "../lib/string.h"

#define DHCP_MAX_RETRIES     3
#define DHCP_WAIT_MS         1000u
#define DHCP_BACKOFF_BASE_MS 150u

static void dhcp_delay_ms(uint32_t ms) {
    uint32_t start = timer_get_ms();
    while ((uint32_t)(timer_get_ms() - start) < ms) {
        __asm__ __volatile__("pause");
    }
}

/* Poll UDP using real millisecond ticks (APIC/HPET 1000 Hz) so KVM does
 * not burn through a spin budget before SLIRP/router replies arrive.
 * Keeps a generous safety spin cap in case ticks are halted. */
static int udp_recv_wait(uint8_t *buf, uint16_t max_len, uint32_t *src_ip,
                         uint16_t *src_port, uint32_t timeout_ms) {
    uint32_t start = timer_get_ms();
    for (uint32_t spin = 0; spin < 200000000u; spin++) {
        int len = udp_recv(buf, max_len, src_ip, src_port);
        if (len > 0) return len;
        if ((spin & 0x3FFu) == 0 && (uint32_t)(timer_get_ms() - start) >= timeout_ms) {
            break;
        }
        __asm__ __volatile__("pause");
    }
    return -1;
}

static uint32_t dhcp_ip = 0;
static uint32_t dhcp_server = 0;
static uint32_t dhcp_xid = 0x12345678;
static uint8_t dhcp_mac[6] = {0xDE,0xAD,0xBE,0xEF,0x00,0x01};

void dhcp_init(void)
{
    dhcp_ip = 0;
    dhcp_server = 0;
    dhcp_xid = 0x12345678;
}

void dhcp_set_mac(const uint8_t *mac)
{
    if (mac) memcpy(dhcp_mac, mac, 6);
}

static void dhcp_set_xid(uint8_t *pkt, uint32_t xid)
{
    pkt[4] = (xid >> 24) & 0xFF;
    pkt[5] = (xid >> 16) & 0xFF;
    pkt[6] = (xid >> 8) & 0xFF;
    pkt[7] = xid & 0xFF;
}

static void dhcp_set_chaddr(uint8_t *pkt)
{
    for (int i = 0; i < 6; i++) {
        pkt[28 + i] = dhcp_mac[i];
    }
}

static int dhcp_send_request(uint8_t msg_type, uint32_t requested_ip, uint32_t server_id, uint32_t dst_ip)
{
    uint8_t pkt[548];
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 1;
    pkt[1] = 1;
    pkt[2] = 6;
    dhcp_set_xid(pkt, dhcp_xid);
    pkt[10] = 0x80;
    pkt[11] = 0x00;
    dhcp_set_chaddr(pkt);
    pkt[236] = 99;
    pkt[237] = 130;
    pkt[238] = 83;
    pkt[239] = 99;
    int idx = 240;
    pkt[idx++] = 53;
    pkt[idx++] = 1;
    pkt[idx++] = msg_type;
    if (requested_ip) {
        pkt[idx++] = 50;
        pkt[idx++] = 4;
        pkt[idx++] = (requested_ip >> 24) & 0xFF;
        pkt[idx++] = (requested_ip >> 16) & 0xFF;
        pkt[idx++] = (requested_ip >> 8) & 0xFF;
        pkt[idx++] = requested_ip & 0xFF;
    }
    if (server_id) {
        pkt[idx++] = 54;
        pkt[idx++] = 4;
        pkt[idx++] = (server_id >> 24) & 0xFF;
        pkt[idx++] = (server_id >> 16) & 0xFF;
        pkt[idx++] = (server_id >> 8) & 0xFF;
        pkt[idx++] = server_id & 0xFF;
    }
    pkt[idx++] = 255;
    return udp_send(dst_ip, 68, 67, pkt, idx);
}

static uint8_t dhcp_parse_msg_type(uint8_t *pkt, int len)
{
    if (len < 240) return 0;
    int idx = 240;
    while (idx + 1 < len) {
        uint8_t code = pkt[idx];
        if (code == 255) break;
        uint8_t opt_len = pkt[idx + 1];
        if (code == 53 && opt_len >= 1) {
            return pkt[idx + 2];
        }
        idx += 2 + opt_len;
    }
    return 0;
}

static uint32_t dhcp_parse_yiaddr(uint8_t *pkt)
{
    return (pkt[16] << 24) | (pkt[17] << 16) | (pkt[18] << 8) | pkt[19];
}

static int dhcp_wait_for_msg(uint8_t *resp, uint16_t max_len, uint32_t *src_ip,
                             uint16_t *src_port, uint32_t xid, uint8_t want_type,
                             uint32_t timeout_ms) {
    uint32_t start = timer_get_ms();
    uint8_t xb[4] = {
        (uint8_t)((xid >> 24) & 0xFF),
        (uint8_t)((xid >> 16) & 0xFF),
        (uint8_t)((xid >> 8) & 0xFF),
        (uint8_t)(xid & 0xFF)
    };
    while ((uint32_t)(timer_get_ms() - start) < timeout_ms) {
        uint32_t rem = timeout_ms - (uint32_t)(timer_get_ms() - start);
        if (rem == 0) break;
        int len = udp_recv_wait(resp, max_len, src_ip, src_port, rem);
        if (len <= 0) break;
        if (len >= 240 && resp[0] == 2 &&
            resp[4] == xb[0] && resp[5] == xb[1] &&
            resp[6] == xb[2] && resp[7] == xb[3] &&
            dhcp_parse_msg_type(resp, len) == want_type) {
            return len;
        }
    }
    return -1;
}

int dhcp_discover(void)
{
    uint8_t pkt[548];
    uint8_t resp[548];
    uint32_t src_ip = 0;
    uint16_t src_port = 0;

    for (int attempt = 0; attempt < DHCP_MAX_RETRIES; attempt++) {
        dhcp_xid++;
        uint32_t discover_xid = dhcp_xid;
        memset(pkt, 0, sizeof(pkt));
        pkt[0] = 1;
        pkt[1] = 1;
        pkt[2] = 6;
        dhcp_set_xid(pkt, discover_xid);
        pkt[10] = 0x80;
        pkt[11] = 0x00;
        dhcp_set_chaddr(pkt);
        pkt[236] = 99;
        pkt[237] = 130;
        pkt[238] = 83;
        pkt[239] = 99;
        int idx = 240;
        pkt[idx++] = 53;
        pkt[idx++] = 1;
        pkt[idx++] = 1;
        pkt[idx++] = 255;

        if (udp_send(0xFFFFFFFF, 68, 67, pkt, idx) >= 0) {
            int len = dhcp_wait_for_msg(resp, sizeof(resp), &src_ip, &src_port,
                                        discover_xid, 2 /* DHCPOFFER */, DHCP_WAIT_MS);
            if (len > 0) {
                uint32_t offered = dhcp_parse_yiaddr(resp);
                dhcp_server = src_ip;
                dhcp_xid++;
                uint32_t req_xid = dhcp_xid;
                if (dhcp_send_request(3, offered, dhcp_server, dhcp_server) >= 0) {
                    len = dhcp_wait_for_msg(resp, sizeof(resp), &src_ip, &src_port,
                                            req_xid, 5 /* DHCPACK */, DHCP_WAIT_MS);
                    if (len > 0) {
                        uint32_t assigned = dhcp_parse_yiaddr(resp);
                        if (assigned != 0) {
                            dhcp_ip = assigned;
                            return 0;
                        }
                    }
                }
            }
        }

        if (attempt + 1 < DHCP_MAX_RETRIES) {
            dhcp_delay_ms(DHCP_BACKOFF_BASE_MS << (uint32_t)attempt);
        }
    }
    return -1;
}

int dhcp_renew(void)
{
    if (dhcp_ip == 0 || dhcp_server == 0) return -1;
    dhcp_xid++;
    uint32_t req_xid = dhcp_xid;
    if (dhcp_send_request(3, dhcp_ip, dhcp_server, dhcp_server) < 0) return -1;
    uint8_t resp[548];
    uint32_t src_ip = 0;
    uint16_t src_port = 0;
    int len = dhcp_wait_for_msg(resp, sizeof(resp), &src_ip, &src_port,
                                req_xid, 5 /* DHCPACK */, DHCP_WAIT_MS);
    if (len <= 0) return -1;
    uint32_t assigned = dhcp_parse_yiaddr(resp);
    if (assigned != dhcp_ip) return -1;
    return 0;
}

uint32_t dhcp_get_ip(void)
{
    return dhcp_ip;
}
