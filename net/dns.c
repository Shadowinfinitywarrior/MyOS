#include "dns.h"
#include "arp.h"
#include "udp.h"
#include "../kernel/timer.h"
#include "../lib/printf.h"
#include "../lib/string.h"

#define DNS_CACHE_SIZE     16
#define DNS_CACHE_HOST_MAX 128
#define DNS_TTL_MIN_S      10u
#define DNS_TTL_MAX_S      3600u
#define DNS_TTL_DEFAULT_S  60u
#define DNS_TIMEOUT_MS     1000u
#define DNS_MAX_RETRIES    3

typedef struct {
    char     host[DNS_CACHE_HOST_MAX];
    uint32_t ip;
    uint64_t expires_ms;
    uint8_t  valid;
} dns_cache_entry_t;

static uint32_t dns_server = 0;
static uint16_t dns_id = 0x1000;
static dns_cache_entry_t dns_cache[DNS_CACHE_SIZE];

static int dns_ascii_lower(int c) {
    if (c >= 'A' && c <= 'Z') return c + ('a' - 'A');
    return c;
}

static int dns_host_eq(const char *a, const char *b) {
    while (*a && *b) {
        if (dns_ascii_lower((unsigned char)*a) != dns_ascii_lower((unsigned char)*b)) {
            return 0;
        }
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0');
}

static int dns_cache_lookup(const char *hostname, uint32_t *out_ip) {
    uint64_t now = (uint64_t)timer_get_ms();
    for (int i = 0; i < DNS_CACHE_SIZE; i++) {
        if (!dns_cache[i].valid) continue;
        if (now >= dns_cache[i].expires_ms) {
            dns_cache[i].valid = 0;
            continue;
        }
        if (dns_host_eq(dns_cache[i].host, hostname)) {
            *out_ip = dns_cache[i].ip;
            return 0;
        }
    }
    return -1;
}

static void dns_cache_store(const char *hostname, uint32_t ip, uint32_t ttl_s) {
    size_t hlen = strlen(hostname);
    if (hlen == 0 || hlen >= DNS_CACHE_HOST_MAX) return;

    if (ttl_s == 0) ttl_s = DNS_TTL_DEFAULT_S;
    else if (ttl_s < DNS_TTL_MIN_S) ttl_s = DNS_TTL_MIN_S;
    else if (ttl_s > DNS_TTL_MAX_S) ttl_s = DNS_TTL_MAX_S;

    uint64_t now = (uint64_t)timer_get_ms();
    uint64_t expires = now + (uint64_t)ttl_s * 1000ULL;

    int slot = -1;
    int oldest = 0;
    for (int i = 0; i < DNS_CACHE_SIZE; i++) {
        if (dns_cache[i].valid && dns_host_eq(dns_cache[i].host, hostname)) {
            slot = i;
            break;
        }
        if (!dns_cache[i].valid || now >= dns_cache[i].expires_ms) {
            dns_cache[i].valid = 0;
            if (slot < 0) slot = i;
        } else if (dns_cache[i].expires_ms < dns_cache[oldest].expires_ms) {
            oldest = i;
        }
    }
    if (slot < 0) slot = oldest;

    for (size_t i = 0; i < hlen; i++) {
        dns_cache[slot].host[i] = (char)dns_ascii_lower((unsigned char)hostname[i]);
    }
    dns_cache[slot].host[hlen] = '\0';
    dns_cache[slot].ip = ip;
    dns_cache[slot].expires_ms = expires;
    dns_cache[slot].valid = 1;
}

void dns_set_server(uint32_t ip) {
    if (dns_server != ip) {
        memset(dns_cache, 0, sizeof(dns_cache));
    }
    dns_server = ip;
}

uint32_t dns_get_server(void) {
    return dns_server;
}

static int dns_skip_name(const uint8_t *resp, int len, int pos) {
    int steps = 0;
    while (pos < len && steps < 128) {
        uint8_t lab = resp[pos];
        if (lab == 0) {
            return pos + 1;
        }
        if ((lab & 0xC0) == 0xC0) {
            if (pos + 2 > len) return -1;
            return pos + 2;
        }
        if ((lab & 0xC0) != 0) return -1; /* reserved label type */
        pos += (int)lab + 1;
        if (pos > len) return -1;
        steps++;
    }
    return -1;
}

int dns_resolve(const char *hostname, uint32_t *out_ip) {
    if (!hostname || !hostname[0] || !out_ip) return -1;

    if (dns_cache_lookup(hostname, out_ip) == 0) {
        kprintf("[DNS] %s -> %u.%u.%u.%u (cached)\n", hostname,
                (*out_ip >> 24) & 0xFF, (*out_ip >> 16) & 0xFF,
                (*out_ip >> 8) & 0xFF, *out_ip & 0xFF);
        return 0;
    }

    if (dns_server == 0) {
        kprintf("[DNS] no server (%s)\n", hostname);
        return -1;
    }

    uint8_t query[512];
    memset(query, 0, sizeof(query));
    uint16_t id = dns_id++;
    uint16_t local_port = (uint16_t)(49152u + (id & 0x3FFFu));
    query[0] = (uint8_t)(id >> 8);
    query[1] = (uint8_t)(id & 0xFF);
    query[2] = 0x01; /* RD */
    query[3] = 0x00;
    query[4] = 0x00;
    query[5] = 0x01; /* QDCOUNT = 1 */

    int offset = 12;
    const char *p = hostname;
    while (*p) {
        uint8_t lab_len = 0;
        const char *lab_start = p;
        while (*p && *p != '.' && lab_len < 63) {
            lab_len++;
            p++;
        }
        if (lab_len == 0) {
            if (*p == '.') { p++; continue; }
            return -1;
        }
        if (*p && *p != '.') return -1; /* label > 63 bytes */
        if (offset + 1 + (int)lab_len + 5 >= (int)sizeof(query)) return -1;
        query[offset++] = lab_len;
        memcpy(query + offset, lab_start, lab_len);
        offset += lab_len;
        if (*p == '.') p++;
    }
    if (offset == 12) return -1;
    query[offset++] = 0;
    query[offset++] = 0x00;
    query[offset++] = 0x01; /* QTYPE = A */
    query[offset++] = 0x00;
    query[offset++] = 0x01; /* QCLASS = IN */

    /* Prime ARP for the DNS server if it isn't cached yet (draining RX via
     * net_poll() so the reply is actually processed), then retry the UDP
     * query up to DNS_MAX_RETRIES times using real millisecond waits. */
    uint8_t dns_mac[6];
    uint8_t resp[512];
    uint32_t src_ip = 0;
    uint16_t src_port = 0;
    int len = -1;

    for (int attempt = 0; attempt < DNS_MAX_RETRIES && len < 12; attempt++) {
        if (arp_resolve(dns_server, dns_mac) != 0) {
            uint32_t arp_start = timer_get_ms();
            while ((uint32_t)(timer_get_ms() - arp_start) < 150u) {
                net_poll();
                if (arp_resolve(dns_server, dns_mac) == 0) break;
                __asm__ __volatile__("pause");
            }
        }

        if (udp_send(dns_server, local_port, DNS_PORT, query, (uint16_t)offset) < 0) {
            if (attempt + 1 < DNS_MAX_RETRIES) {
                uint32_t bstart = timer_get_ms();
                while ((uint32_t)(timer_get_ms() - bstart) < 150u) {
                    __asm__ __volatile__("pause");
                }
            }
            continue;
        }

        uint32_t start_ms = timer_get_ms();
        uint16_t dst_port = 0;
        for (uint32_t spin = 0; spin < 200000000u; spin++) {
            int n = udp_recv_ex(resp, sizeof(resp), &src_ip, &src_port, &dst_port);
            if (n >= 12 &&
                src_ip == dns_server &&
                src_port == DNS_PORT &&
                dst_port == local_port &&
                resp[0] == (uint8_t)(id >> 8) &&
                resp[1] == (uint8_t)(id & 0xFF) &&
                (resp[2] & 0x80) != 0) {
                len = n;
                break;
            }
            if ((spin & 0x3FFu) == 0 && (uint32_t)(timer_get_ms() - start_ms) >= DNS_TIMEOUT_MS) {
                break;
            }
            __asm__ __volatile__("pause");
        }
    }
    if (len < 12) {
        kprintf("[DNS] timeout (%s via %u.%u.%u.%u)\n", hostname,
                (dns_server >> 24) & 0xFF, (dns_server >> 16) & 0xFF,
                (dns_server >> 8) & 0xFF, dns_server & 0xFF);
        return -1;
    }

    uint16_t rcode = (uint16_t)(resp[3] & 0x0F);
    if (rcode != 0) {
        kprintf("[DNS] error rcode=%u (%s)\n", (unsigned)rcode, hostname);
        return -1;
    }
    uint16_t qdcount = (uint16_t)(((uint16_t)resp[4] << 8) | (uint16_t)resp[5]);
    uint16_t ancount = (uint16_t)(((uint16_t)resp[6] << 8) | (uint16_t)resp[7]);
    if (ancount == 0) {
        kprintf("[DNS] no A record (%s)\n", hostname);
        return -1;
    }

    int pos = 12;
    for (uint16_t q = 0; q < qdcount; q++) {
        pos = dns_skip_name(resp, len, pos);
        if (pos < 0 || pos + 4 > len) {
            kprintf("[DNS] malformed reply (%s)\n", hostname);
            return -1;
        }
        pos += 4; /* skip QTYPE + QCLASS */
    }

    for (uint16_t i = 0; i < ancount && pos < len; i++) {
        pos = dns_skip_name(resp, len, pos);
        if (pos < 0 || pos + 10 > len) break;

        uint16_t type = (uint16_t)(((uint16_t)resp[pos] << 8) | (uint16_t)resp[pos + 1]);
        uint16_t class_ = (uint16_t)(((uint16_t)resp[pos + 2] << 8) | (uint16_t)resp[pos + 3]);
        uint32_t ttl = ((uint32_t)resp[pos + 4] << 24) |
                       ((uint32_t)resp[pos + 5] << 16) |
                       ((uint32_t)resp[pos + 6] << 8)  |
                       (uint32_t)resp[pos + 7];
        uint16_t rdlen = (uint16_t)(((uint16_t)resp[pos + 8] << 8) | (uint16_t)resp[pos + 9]);
        pos += 10;

        if (pos + (int)rdlen > len) break;
        if (type == 1 && class_ == 1 && rdlen == 4) {
            uint32_t ip = ((uint32_t)resp[pos] << 24) |
                          ((uint32_t)resp[pos + 1] << 16) |
                          ((uint32_t)resp[pos + 2] << 8)  |
                          (uint32_t)resp[pos + 3];
            *out_ip = ip;
            dns_cache_store(hostname, ip, ttl);
            kprintf("[DNS] %s -> %u.%u.%u.%u\n", hostname,
                    (ip >> 24) & 0xFF, (ip >> 16) & 0xFF,
                    (ip >> 8) & 0xFF, ip & 0xFF);
            return 0;
        }
        pos += (int)rdlen;
    }
    kprintf("[DNS] no A record (%s)\n", hostname);
    return -1;
}
