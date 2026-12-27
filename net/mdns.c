#include "mdns.h"
#include "../lib/string.h"

int mdns_build_query(const char *hostname, uint8_t *buf, size_t max_len) {
    if (!hostname || !buf || max_len < 32) return -1;
    memset(buf, 0, 12);
    buf[5] = 1; /* QDCOUNT = 1 */
    size_t pos = 12;

    const char *p = hostname;
    while (*p) {
        const char *dot = p;
        while (*dot && *dot != '.') dot++;
        size_t l = (size_t)(dot - p);
        if (l == 0 || l > 63 || pos + 1 + l + 5 > max_len) return -1;
        buf[pos++] = (uint8_t)l;
        memcpy(buf + pos, p, l);
        pos += l;
        p = (*dot == '.') ? (dot + 1) : dot;
    }
    if (pos + 5 > max_len) return -1;
    buf[pos++] = 0;    /* root label */
    buf[pos++] = 0; buf[pos++] = 1; /* QTYPE = A */
    buf[pos++] = 0; buf[pos++] = 1; /* QCLASS = IN */
    return (int)pos;
}
