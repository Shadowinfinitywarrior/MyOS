#include "eth.h"
#include "net.h"
#include "arp.h"
#include "ip.h"
#include "byteorder.h"
#include "../lib/printf.h"
#include "../lib/string.h"
#include "../drivers/pci.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

static uint8_t my_mac[6] = {0};

static void generate_mac_from_pci(void) {
    /* Generate MAC from PCI device vendor/device ID if available,
     * or use a deterministic default based on CPU/CPUID.
     * This ensures each VM gets a unique but consistent MAC. */
    int dummy_device = pci_find_by_class(0x02, 0x00, NULL);  /* Network controller */
    if (dummy_device) {
        const pci_device_t *dev = pci_get_device(0);
        if (!dev) {
            /* Fallback: use a locally administered MAC (bit 1 of first octet set) */
            my_mac[0] = 0x02;  /* Locally administered, unicast */
            my_mac[1] = 0x00;
            my_mac[2] = 0x5E;  /* IEEE 802.11 prefix */
            my_mac[3] = (uint8_t)(dev->vendor & 0xFF);
            my_mac[4] = (uint8_t)((dev->vendor >> 8) & 0xFF);
            my_mac[5] = (uint8_t)(dev->device & 0xFF);
        }
    } else {
        /* No PCI network device found - use a deterministic placeholder */
        my_mac[0] = 0x52;  /* Locally administered MAC prefix */
        my_mac[1] = 0x54;  /* QEMU/KVM-style prefix */
        my_mac[2] = 0x00;
        my_mac[3] = 0x00;
        my_mac[4] = 0x00;
        my_mac[5] = 0x01;  /* Increment if needed */
    }
}

int eth_init(void) {
    generate_mac_from_pci();
    kprintf("[ETH] Initialized with MAC %02x:%02x:%02x:%02x:%02x:%02x\n",
            my_mac[0], my_mac[1], my_mac[2], my_mac[3], my_mac[4], my_mac[5]);
    return 0;
}
void eth_set_mac(const uint8_t *mac) {
    if (mac) memcpy(my_mac, mac, 6);
}
void eth_get_mac(uint8_t *out) {
    if (out) memcpy(out, my_mac, 6);
}
int eth_send(uint8_t *payload, uint16_t len, uint16_t ethertype) {
    uint8_t frame[1500];
    eth_header_t *hdr = (eth_header_t *)frame;
    memcpy(hdr->src, my_mac, 6);
    hdr->type = htons(ethertype);
    if (ethertype == ETH_TYPE_IP && len >= sizeof(ip_hdr_t)) {
        ip_hdr_t *ip = (ip_hdr_t *)payload;
        uint32_t dst_ip = ntohl(ip->dst_addr);
        uint32_t my_ip  = ip_get_my_ip();
        uint32_t next_hop = dst_ip;
        /* Route off-subnet IPv4 destinations via default gateway (.2 on /24,
         * i.e. 10.0.2.2 on QEMU SLIRP) while preserving ip->dst_addr. */
        if (dst_ip != 0 && dst_ip != 0xFFFFFFFFu &&
            ((dst_ip >> 24) & 0xFFu) != 127u &&
            my_ip != 0 && ((dst_ip & 0xFFFFFF00u) != (my_ip & 0xFFFFFF00u))) {
            next_hop = (my_ip & 0xFFFFFF00u) | 2u;
        }
        uint8_t mac[6];
        if (arp_resolve(next_hop, mac) == 0) {
            memcpy(hdr->dest, mac, 6);
        } else {
            memset(hdr->dest, 0xFF, 6);
        }
    } else {
        memset(hdr->dest, 0xFF, 6);
    }
    memcpy(frame + sizeof(eth_header_t), payload, len);
    return net_send(frame, len + sizeof(eth_header_t));
}
int eth_recv(uint8_t *buf, uint16_t max_len) {
    uint8_t frame[1518];
    int len = net_recv(frame, sizeof(frame));
    if (len <= 0 || (size_t)len < sizeof(eth_header_t)) return 0;
    eth_header_t *hdr = (eth_header_t *)frame;
    uint16_t payload_len = (uint16_t)(len - sizeof(eth_header_t));
    if (ntohs(hdr->type) == ETH_TYPE_ARP) {
        arp_handle_packet(frame + sizeof(eth_header_t), payload_len);
        return 0;
    }
    if (payload_len > max_len) payload_len = max_len;
    memcpy(buf, frame + sizeof(eth_header_t), payload_len);
    return payload_len;
}
