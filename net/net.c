#include "net.h"
#include "eth.h"
#include "ip.h"
#include "icmp.h"
#include "arp.h"
#include "udp.h"
#include "socket.h"
#include "byteorder.h"
#include "../lib/printf.h"
#include "../lib/string.h"

net_driver_t *net_current_driver = NULL;
static net_stats_t g_net_stats = {
    .tx_packets = 0,
    .tx_bytes = 0,
    .rx_packets = 0,
    .rx_bytes = 0,
    .link_enabled = true,
    .driver_ready = false,
    .driver_name = "none"
};

/* A NIC driver calls this once its device is live. */
void net_register_driver(net_driver_t *drv) {
    net_current_driver = drv;
    g_net_stats.driver_ready = (drv != NULL);
    kprintf("[NET] driver registered\n");
}

void net_set_driver_name(const char *name) {
    if (!name) return;
    strncpy(g_net_stats.driver_name, name, sizeof(g_net_stats.driver_name) - 1);
    g_net_stats.driver_name[sizeof(g_net_stats.driver_name) - 1] = '\0';
}

void net_set_link_enabled(bool enabled) {
    g_net_stats.link_enabled = enabled;
}

bool net_is_link_enabled(void) {
    return g_net_stats.link_enabled && net_current_driver != NULL;
}

void net_get_stats(net_stats_t *out) {
    if (!out) return;
    *out = g_net_stats;
    out->driver_ready = (net_current_driver != NULL);
}

int net_init(void) {
    kprintf("[NET] Stack initialized\n");
    eth_init();
    arp_init();
    ip_init();
    icmp_init();
    udp_init();
    socket_init();
    return 0;
}

int net_send(uint8_t *buf, uint16_t len) {
    if (!g_net_stats.link_enabled) return -1;
    if (net_current_driver && net_current_driver->send) {
        int r = net_current_driver->send(buf, len);
        if (r > 0) {
            g_net_stats.tx_packets++;
            g_net_stats.tx_bytes += (uint64_t)r;
        }
        return r;
    }
    return -1;
}

int net_recv(uint8_t *buf, uint16_t max_len) {
    if (!g_net_stats.link_enabled) return 0;
    if (net_current_driver && net_current_driver->recv) {
        int r = net_current_driver->recv(buf, max_len);
        if (r > 0) {
            g_net_stats.rx_packets++;
            g_net_stats.rx_bytes += (uint64_t)r;
        }
        return r;
    }
    return 0;
}

void net_poll(void) {
    if (!net_current_driver || !g_net_stats.link_enabled) return;

    for (int iter = 0; iter < 16; iter++) {
        uint8_t frame[1518];
        int len = net_recv(frame, sizeof(frame));
        if (len <= 0) break;

        if ((size_t)len < sizeof(eth_header_t)) continue;
        eth_header_t *eth = (eth_header_t *)frame;
        uint16_t payload_len = (uint16_t)(len - sizeof(eth_header_t));
        uint8_t *payload = frame + sizeof(eth_header_t);

        if (ntohs(eth->type) == ETH_TYPE_ARP) {
            arp_handle_packet(payload, payload_len);
            continue;
        }

        if (ntohs(eth->type) != ETH_TYPE_IP) continue;

        if ((size_t)payload_len < sizeof(ip_hdr_t)) continue;
        ip_hdr_t *ip = (ip_hdr_t *)payload;
        uint8_t *ip_payload = payload + sizeof(ip_hdr_t);
        uint16_t ip_payload_len = (uint16_t)(payload_len - sizeof(ip_hdr_t));

        if (ip->protocol == IPV4_PROTO_ICMP) {
            icmp_handle_packet(ip_payload, ip_payload_len, ntohl(ip->src_addr));
        } else if (ip->protocol == IPV4_PROTO_UDP) {
            if ((size_t)ip_payload_len >= sizeof(udp_hdr_t)) {
                udp_hdr_t *udp = (udp_hdr_t *)ip_payload;
                uint16_t src_port = ntohs(udp->src_port);
                uint16_t dst_port = ntohs(udp->dst_port);
                uint16_t udp_len = ntohs(udp->len);
                if (udp_len >= sizeof(udp_hdr_t) && (size_t)ip_payload_len >= udp_len) {
                    uint8_t *udp_payload = ip_payload + sizeof(udp_hdr_t);
                    uint16_t u_payload_len = (uint16_t)(udp_len - sizeof(udp_hdr_t));
                    extern void udp_rx_callback(uint32_t, uint16_t, uint16_t, uint8_t *, uint16_t);
                    udp_rx_callback(ntohl(ip->src_addr), src_port, dst_port, udp_payload, u_payload_len);
                }
            }
        }
    }
}
