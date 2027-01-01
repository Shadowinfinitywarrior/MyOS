#include "http.h"
#include "tcp.h"
#include "socket.h"
#include "dns.h"
#include "../kernel/timer.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "byteorder.h"

static int (*g_http_handler)(const http_request_t *req, http_response_t *resp, char *body_buf, int body_size) = NULL;

static int http_is_unreserved(unsigned char c) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9')) {
        return 1;
    }
    return (c == '-' || c == '_' || c == '.' || c == '~');
}

/* RFC 3986 percent-encoding; space encodes as %20. */
int http_url_encode(const char *src, char *dst, int dst_size) {
    static const char hex[] = "0123456789ABCDEF";
    if (!src || !dst || dst_size <= 0) return -1;
    int pos = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p; p++) {
        if (http_is_unreserved(*p)) {
            if (pos + 1 >= dst_size) return -1;
            dst[pos++] = (char)*p;
        } else {
            if (pos + 3 >= dst_size) return -1;
            dst[pos++] = '%';
            dst[pos++] = hex[(*p >> 4) & 0x0F];
            dst[pos++] = hex[*p & 0x0F];
        }
    }
    dst[pos] = '\0';
    return pos;
}

int http_is_redirect_status(int status_code) {
    return status_code == 301 || status_code == 302 || status_code == 303 ||
           status_code == 307 || status_code == 308;
}

/* Parse http(s)://host[:port][/path?query] (fragment stripped). */
int http_parse_url(const char *url, char *scheme, int scheme_size,
                   char *host, int host_size, int *port,
                   char *path, int path_size) {
    if (!url || !url[0]) return -1;

    const char *p = url;
    const char *sch = "http";
    int def_port = HTTP_PORT;

    if (strncasecmp(p, "https://", 8) == 0) {
        sch = "https";
        def_port = HTTPS_PORT;
        p += 8;
    } else if (strncasecmp(p, "http://", 7) == 0) {
        sch = "http";
        def_port = HTTP_PORT;
        p += 7;
    } else if (strstr(p, "://") != NULL) {
        return -1;
    }

    if (scheme && scheme_size > 0) {
        int slen = (int)strlen(sch);
        if (slen >= scheme_size) slen = scheme_size - 1;
        memcpy(scheme, sch, (size_t)slen);
        scheme[slen] = '\0';
    }

    const char *host_start = p;
    while (*p && *p != '/' && *p != '?' && *p != '#') p++;
    const char *auth_end = p;
    if (auth_end == host_start) return -1;

    const char *colon = NULL;
    for (const char *q = host_start; q < auth_end; q++) {
        if (*q == ':') { colon = q; break; }
    }

    const char *host_end = colon ? colon : auth_end;
    int hlen = (int)(host_end - host_start);
    if (hlen <= 0) return -1;

    if (host && host_size > 0) {
        if (hlen >= host_size) hlen = host_size - 1;
        memcpy(host, host_start, (size_t)hlen);
        host[hlen] = '\0';
    }

    int parsed_port = def_port;
    if (colon && colon + 1 < auth_end) {
        int v = 0;
        for (const char *q = colon + 1; q < auth_end; q++) {
            if (*q >= '0' && *q <= '9') {
                v = v * 10 + (*q - '0');
                if (v > 65535) { v = def_port; break; }
            } else {
                v = def_port;
                break;
            }
        }
        if (v > 0 && v < 65536) parsed_port = v;
    }
    if (port) *port = parsed_port;

    if (path && path_size > 0) {
        if (*p == '/' || *p == '?') {
            int plen = 0;
            if (*p == '?') {
                if (path_size < 2) return -1;
                path[plen++] = '/';
            }
            while (*p && *p != '#' && plen < path_size - 1) {
                path[plen++] = *p++;
            }
            path[plen] = '\0';
        } else {
            if (path_size < 2) return -1;
            path[0] = '/';
            path[1] = '\0';
        }
    }
    return 0;
}

/* Resolve Location header against base_url (absolute, //, /, ?, relative). */
int http_resolve_redirect(const char *base_url, const char *location,
                          char *out, int out_size) {
    if (!location || !location[0] || !out || out_size <= 0) return -1;

    while (*location == ' ' || *location == '\t') location++;
    if (!*location) return -1;

    /* Absolute URL with scheme */
    if (strncasecmp(location, "http://", 7) == 0 ||
        strncasecmp(location, "https://", 8) == 0) {
        int len = (int)strlen(location);
        if (len >= out_size) len = out_size - 1;
        memcpy(out, location, (size_t)len);
        out[len] = '\0';
        return 0;
    }

    char scheme[16] = "http";
    char host[128] = "";
    char base_path[256] = "/";
    int port = HTTP_PORT;
    if (base_url && base_url[0]) {
        if (http_parse_url(base_url, scheme, (int)sizeof(scheme),
                           host, (int)sizeof(host), &port,
                           base_path, (int)sizeof(base_path)) != 0) {
            return -1;
        }
    } else {
        return -1;
    }

    int def_port = (strcmp(scheme, "https") == 0) ? HTTPS_PORT : HTTP_PORT;

    /* Protocol-relative //host/path */
    if (location[0] == '/' && location[1] == '/') {
        int n = snprintf(out, (size_t)out_size, "%s:%s", scheme, location);
        return (n > 0 && n < out_size) ? 0 : -1;
    }

    /* Root-relative /path */
    if (location[0] == '/') {
        int n;
        if (port != def_port) {
            n = snprintf(out, (size_t)out_size, "%s://%s:%d%s", scheme, host, port, location);
        } else {
            n = snprintf(out, (size_t)out_size, "%s://%s%s", scheme, host, location);
        }
        return (n > 0 && n < out_size) ? 0 : -1;
    }

    /* Query-relative ?foo=bar */
    if (location[0] == '?') {
        char *q = strchr(base_path, '?');
        if (q) *q = '\0';
        int n;
        if (port != def_port) {
            n = snprintf(out, (size_t)out_size, "%s://%s:%d%s%s", scheme, host, port, base_path, location);
        } else {
            n = snprintf(out, (size_t)out_size, "%s://%s%s%s", scheme, host, base_path, location);
        }
        return (n > 0 && n < out_size) ? 0 : -1;
    }

    /* Directory-relative path */
    char *q = strchr(base_path, '?');
    if (q) *q = '\0';
    char *last_slash = strrchr(base_path, '/');
    if (last_slash) *(last_slash + 1) = '\0';
    else strcpy(base_path, "/");

    int n;
    if (port != def_port) {
        n = snprintf(out, (size_t)out_size, "%s://%s:%d%s%s", scheme, host, port, base_path, location);
    } else {
        n = snprintf(out, (size_t)out_size, "%s://%s%s%s", scheme, host, base_path, location);
    }
    return (n > 0 && n < out_size) ? 0 : -1;
}

static const char *http_find_crlf(const char *p, const char *end) {
    for (const char *q = p; q < end; q++) {
        if (*q == '\r' && q + 1 < end && q[1] == '\n') return q;
        if (*q == '\n') return q;
    }
    return NULL;
}

int http_parse_request(const char *buf, int len, http_request_t *req) {
    if (!buf || !req || len <= 0) return -1;
    memset(req, 0, sizeof(http_request_t));

    const char *p = buf;
    const char *end = buf + len;
    const char *line_end = http_find_crlf(p, end);
    if (!line_end) return -1;

    /* Method */
    const char *space1 = p;
    while (space1 < line_end && *space1 != ' ') space1++;
    if (space1 >= line_end) return -1;
    int mlen = (int)(space1 - p);
    if (mlen >= (int)sizeof(req->method)) mlen = (int)sizeof(req->method) - 1;
    memcpy(req->method, p, (size_t)mlen);
    req->method[mlen] = '\0';
    p = space1 + 1;

    /* Path */
    const char *space2 = p;
    while (space2 < line_end && *space2 != ' ') space2++;
    if (space2 >= line_end) return -1;
    int plen = (int)(space2 - p);
    if (plen >= (int)sizeof(req->path)) plen = (int)sizeof(req->path) - 1;
    memcpy(req->path, p, (size_t)plen);
    req->path[plen] = '\0';
    p = space2 + 1;

    /* Version */
    int vlen = (int)(line_end - p);
    if (vlen > 0 && p[vlen - 1] == '\r') vlen--;
    if (vlen >= (int)sizeof(req->version)) vlen = (int)sizeof(req->version) - 1;
    memcpy(req->version, p, (size_t)vlen);
    req->version[vlen] = '\0';

    /* Headers */
    p = line_end;
    if (p < end && *p == '\r') p++;
    if (p < end && *p == '\n') p++;

    while (p < end) {
        const char *h_end = http_find_crlf(p, end);
        if (!h_end) break;
        if (h_end == p) break; /* empty line */
        const char *colon = p;
        while (colon < h_end && *colon != ':') colon++;
        if (colon < h_end) {
            int nlen = (int)(colon - p);
            const char *hval = colon + 1;
            while (hval < h_end && (*hval == ' ' || *hval == '\t')) hval++;
            int hval_len = (int)(h_end - hval);
            if (hval_len > 0 && hval[hval_len - 1] == '\r') hval_len--;

            if (nlen == 4 && strncasecmp(p, "Host", 4) == 0) {
                if (hval_len >= (int)sizeof(req->host)) hval_len = (int)sizeof(req->host) - 1;
                memcpy(req->host, hval, (size_t)hval_len);
                req->host[hval_len] = '\0';
            } else if (nlen == 14 && strncasecmp(p, "Content-Length", 14) == 0) {
                req->content_length = atoi(hval);
                if (req->content_length > (64 << 20)) req->content_length = -1;
            } else if (nlen == 12 && strncasecmp(p, "Content-Type", 12) == 0) {
                if (hval_len >= (int)sizeof(req->content_type)) hval_len = (int)sizeof(req->content_type) - 1;
                memcpy(req->content_type, hval, (size_t)hval_len);
                req->content_type[hval_len] = '\0';
            } else if (nlen == 10 && strncasecmp(p, "Connection", 10) == 0) {
                if (hval_len >= 10 && strncasecmp(hval, "keep-alive", 10) == 0) req->keep_alive = 1;
            } else if (nlen == 10 && strncasecmp(p, "User-Agent", 10) == 0) {
                if (hval_len >= (int)sizeof(req->user_agent)) hval_len = (int)sizeof(req->user_agent) - 1;
                memcpy(req->user_agent, hval, (size_t)hval_len);
                req->user_agent[hval_len] = '\0';
            }
        }
        p = h_end;
        if (p < end && *p == '\r') p++;
        if (p < end && *p == '\n') p++;
    }
    return 0;
}

/* Bounded search for \r\n\r\n or \n\n header terminator. */
int http_find_body(const char *buf, int len) {
    if (!buf || len <= 0) return -1;
    for (int i = 0; i + 3 < len; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n' &&
            buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            return i + 4;
        }
    }
    for (int i = 0; i + 1 < len; i++) {
        if (buf[i] == '\n' && buf[i + 1] == '\n') {
            return i + 2;
        }
    }
    return -1;
}

/* True if headers in [0, header_len) advertise Transfer-Encoding: chunked. */
static int http_is_chunked(const char *buf, int header_len) {
    if (!buf || header_len <= 0) return 0;
    const char *p = buf;
    const char *end = buf + header_len;
    const char *line_end = http_find_crlf(p, end);
    if (!line_end) return 0;
    p = line_end;
    if (p < end && *p == '\r') p++;
    if (p < end && *p == '\n') p++;

    while (p < end) {
        const char *h_end = http_find_crlf(p, end);
        if (!h_end || h_end == p) break;
        const char *colon = p;
        while (colon < h_end && *colon != ':') colon++;
        if (colon < h_end && (int)(colon - p) == 17 &&
            strncasecmp(p, "Transfer-Encoding", 17) == 0) {
            const char *v = colon + 1;
            while (v < h_end && (*v == ' ' || *v == '\t')) v++;
            for (const char *q = v; q + 7 <= h_end; q++) {
                if (strncasecmp(q, "chunked", 7) == 0) return 1;
            }
        }
        p = h_end;
        if (p < end && *p == '\r') p++;
        if (p < end && *p == '\n') p++;
    }
    return 0;
}

static int http_chunked_complete(const char *body, int body_len) {
    if (!body || body_len < 5) return 0;
    if (body_len >= 5 && memcmp(body, "0\r\n\r\n", 5) == 0) return 1;
    for (int i = 0; i + 7 <= body_len; i++) {
        if (memcmp(body + i, "\r\n0\r\n\r\n", 7) == 0) return 1;
    }
    return 0;
}

/* Decode Transfer-Encoding: chunked body in place after header_len. */
static int http_decode_chunked_inplace(char *buf, int total) {
    int header_len = http_find_body(buf, total);
    if (header_len < 0) return total;
    if (!http_is_chunked(buf, header_len)) return total;

    int src = header_len;
    int dst = header_len;
    while (src < total) {
        const char *line_end = http_find_crlf(buf + src, buf + total);
        if (!line_end) break;
        int line_pos = (int)(line_end - buf);

        uint32_t chunk_size = 0;
        int digits = 0;
        for (int i = src; i < line_pos; i++) {
            char c = buf[i];
            if (c == ';' || c == ' ' || c == '\t' || c == '\r') break;
            if (c >= '0' && c <= '9') {
                chunk_size = (chunk_size << 4) | (uint32_t)(c - '0');
                digits++;
            } else if (c >= 'a' && c <= 'f') {
                chunk_size = (chunk_size << 4) | (uint32_t)(c - 'a' + 10);
                digits++;
            } else if (c >= 'A' && c <= 'F') {
                chunk_size = (chunk_size << 4) | (uint32_t)(c - 'A' + 10);
                digits++;
            } else {
                return total;
            }
        }
        if (digits == 0) return total;

        src = line_pos;
        if (src < total && buf[src] == '\r') src++;
        if (src < total && buf[src] == '\n') src++;
        if (chunk_size == 0) break;

        int avail = total - src;
        if (avail <= 0) break;
        int copy_n = (chunk_size > (uint32_t)avail) ? avail : (int)chunk_size;
        memmove(buf + dst, buf + src, (size_t)copy_n);
        dst += copy_n;
        src += copy_n;
        if (src < total && buf[src] == '\r') src++;
        if (src < total && buf[src] == '\n') src++;
    }
    buf[dst] = '\0';
    return dst;
}

/* True once the buffered bytes hold the headers plus the full declared body.
 * When Content-Length is absent (-1), wait for connection close / timeout
 * (or the terminating 0-chunk for Transfer-Encoding: chunked). */
static int http_body_complete(const char *buf, int len) {
    int header_len = http_find_body(buf, len);
    if (header_len < 0) return 0;
    http_response_t meta;
    if (http_parse_response(buf, len, &meta) != 0) return 0;
    if (meta.content_length < 0) {
        /* Header-only responses (redirect, 204, 304) have no body to wait for. */
        if (http_is_redirect_status(meta.status_code) ||
            meta.status_code == 204 || meta.status_code == 304) {
            return 1;
        }
        if (http_is_chunked(buf, header_len)) {
            return http_chunked_complete(buf + header_len, len - header_len);
        }
        return 0;
    }
    if (meta.content_length == 0) return 1;
    return (int64_t)len >= (int64_t)header_len + (int64_t)meta.content_length;
}

int http_parse_response(const char *buf, int len, http_response_t *resp) {
    if (!buf || !resp || len <= 0) return -1;
    memset(resp, 0, sizeof(http_response_t));
    resp->content_length = -1;

    const char *p = buf;
    const char *end = buf + len;
    const char *line_end = http_find_crlf(p, end);
    if (!line_end) return -1;

    const char *space1 = p;
    while (space1 < line_end && *space1 != ' ') space1++;
    if (space1 >= line_end) return -1;
    space1++;

    const char *space2 = space1;
    while (space2 < line_end && *space2 != ' ') space2++;

    resp->status_code = 0;
    for (const char *q = space1; q < space2; q++) {
        if (*q >= '0' && *q <= '9') resp->status_code = resp->status_code * 10 + (*q - '0');
    }
    if (space2 < line_end) {
        int text_len = (int)(line_end - space2 - 1);
        if (text_len > 0 && space2[text_len] == '\r') text_len--;
        if (text_len >= (int)sizeof(resp->status_text)) text_len = (int)sizeof(resp->status_text) - 1;
        if (text_len > 0) memcpy(resp->status_text, space2 + 1, (size_t)text_len);
        resp->status_text[text_len > 0 ? text_len : 0] = '\0';
    }

    p = line_end;
    if (p < end && *p == '\r') p++;
    if (p < end && *p == '\n') p++;

    while (p < end) {
        const char *h_end = http_find_crlf(p, end);
        if (!h_end) break;
        if (h_end == p) break;
        const char *colon = p;
        while (colon < h_end && *colon != ':') colon++;
        if (colon < h_end) {
            int nlen = (int)(colon - p);
            const char *hval = colon + 1;
            while (hval < h_end && (*hval == ' ' || *hval == '\t')) hval++;
            int hval_len = (int)(h_end - hval);
            if (hval_len > 0 && hval[hval_len - 1] == '\r') hval_len--;

            if (nlen == 14 && strncasecmp(p, "Content-Length", 14) == 0) {
                int cl = 0;
                int digits = 0;
                for (int i = 0; i < hval_len; i++) {
                    if (hval[i] >= '0' && hval[i] <= '9') {
                        if (cl < (64 << 20)) cl = cl * 10 + (hval[i] - '0');
                        digits++;
                    } else {
                        break;
                    }
                }
                if (digits > 0 && cl <= (64 << 20)) resp->content_length = cl;
                else resp->content_length = -1;
            } else if (nlen == 12 && strncasecmp(p, "Content-Type", 12) == 0) {
                if (hval_len >= (int)sizeof(resp->content_type)) hval_len = (int)sizeof(resp->content_type) - 1;
                memcpy(resp->content_type, hval, (size_t)hval_len);
                resp->content_type[hval_len] = '\0';
            } else if (nlen == 8 && strncasecmp(p, "Location", 8) == 0) {
                if (hval_len >= (int)sizeof(resp->location)) hval_len = (int)sizeof(resp->location) - 1;
                memcpy(resp->location, hval, (size_t)hval_len);
                resp->location[hval_len] = '\0';
            } else if (nlen == 10 && strncasecmp(p, "Connection", 10) == 0) {
                if (hval_len >= 10 && strncasecmp(hval, "keep-alive", 10) == 0) resp->keep_alive = 1;
            }
        }
        p = h_end;
        if (p < end && *p == '\r') p++;
        if (p < end && *p == '\n') p++;
    }
    return 0;
}

int http_build_request(http_request_t *req, char *buf, int buf_size) {
    if (!req || !buf || buf_size <= 0) return -1;
    char tmp[768];
    int pos = 0;
    pos += snprintf(tmp + pos, sizeof(tmp) - (size_t)pos, "%s %s %s\r\n", req->method, req->path, req->version);
    if (req->host[0]) pos += snprintf(tmp + pos, sizeof(tmp) - (size_t)pos, "Host: %s\r\n", req->host);
    if (req->user_agent[0]) pos += snprintf(tmp + pos, sizeof(tmp) - (size_t)pos, "User-Agent: %s\r\n", req->user_agent);
    else pos += snprintf(tmp + pos, sizeof(tmp) - (size_t)pos, "User-Agent: MyOS/1.0\r\n");
    pos += snprintf(tmp + pos, sizeof(tmp) - (size_t)pos, "Accept: text/html,text/plain,*/*\r\n");
    pos += snprintf(tmp + pos, sizeof(tmp) - (size_t)pos, "Accept-Encoding: identity\r\n");
    if (req->content_type[0]) pos += snprintf(tmp + pos, sizeof(tmp) - (size_t)pos, "Content-Type: %s\r\n", req->content_type);
    if (req->content_length > 0) pos += snprintf(tmp + pos, sizeof(tmp) - (size_t)pos, "Content-Length: %d\r\n", req->content_length);
    pos += snprintf(tmp + pos, sizeof(tmp) - (size_t)pos, "Connection: %s\r\n\r\n", req->keep_alive ? "keep-alive" : "close");
    if (pos >= buf_size || pos >= (int)sizeof(tmp)) return -1;
    memcpy(buf, tmp, (size_t)pos);
    buf[pos] = '\0';
    return pos;
}

int http_build_response(http_response_t *resp, const char *body, char *buf, int buf_size) {
    if (!resp || !buf || buf_size <= 0) return -1;
    char tmp[4096];
    int pos = 0;
    pos += snprintf(tmp + pos, sizeof(tmp) - (size_t)pos, "HTTP/1.1 %d %s\r\n", resp->status_code, resp->status_text);
    if (resp->content_type[0]) pos += snprintf(tmp + pos, sizeof(tmp) - (size_t)pos, "Content-Type: %s\r\n", resp->content_type);
    else pos += snprintf(tmp + pos, sizeof(tmp) - (size_t)pos, "Content-Type: text/plain\r\n");
    int body_len = body ? (int)strlen(body) : 0;
    if (resp->content_length >= 0) pos += snprintf(tmp + pos, sizeof(tmp) - (size_t)pos, "Content-Length: %d\r\n", resp->content_length > 0 ? resp->content_length : body_len);
    pos += snprintf(tmp + pos, sizeof(tmp) - (size_t)pos, "Connection: %s\r\n\r\n", resp->keep_alive ? "keep-alive" : "close");
    if (body && body_len > 0 && pos + body_len < (int)sizeof(tmp)) {
        memcpy(tmp + pos, body, (size_t)body_len);
        pos += body_len;
    }
    if (pos >= buf_size) return -1;
    memcpy(buf, tmp, (size_t)pos);
    return pos;
}

int http_client_get_ex(const char *host, uint32_t ip, int port, const char *path,
                       char *resp_buf, int resp_size, int timeout_ms) {
    if (!host || !resp_buf || resp_size <= 1) return -1;
    if (timeout_ms <= 0) timeout_ms = HTTP_RECV_TIMEOUT_MS;
    int connect_ms = timeout_ms < HTTP_CONNECT_TIMEOUT_MS ? timeout_ms : HTTP_CONNECT_TIMEOUT_MS;

    int sock = tcp_socket();
    if (sock < 0) return -1;
    if (tcp_connect(sock, htonl(ip), htons((uint16_t)port)) < 0) {
        tcp_close(sock);
        return -1;
    }

    /* Bounded handshake poll: guard with both timer_get_ms() and a spin cap
     * so a missing timer tick or unresponsive host never freezes the GUI. */
    uint32_t t0 = timer_get_ms();
    int spin = 0;
    while (!tcp_is_established(sock)) {
        uint8_t scratch[32];
        int rc = tcp_recv(sock, scratch, sizeof(scratch));
        if (rc < 0 && !tcp_is_established(sock)) {
            tcp_close(sock);
            return -1;
        }
        if ((uint32_t)(timer_get_ms() - t0) >= (uint32_t)connect_ms) break;
        if (++spin > 10000000) break;
    }
    if (!tcp_is_established(sock)) {
        tcp_close(sock);
        return -1;
    }

    http_request_t req;
    memset(&req, 0, sizeof(req));
    strcpy(req.method, "GET");
    if (path && path[0]) {
        strncpy(req.path, path, sizeof(req.path) - 1);
        req.path[sizeof(req.path) - 1] = '\0';
    } else {
        strcpy(req.path, "/");
    }
    strcpy(req.version, "HTTP/1.0");
    strncpy(req.host, host, sizeof(req.host) - 1);
    req.host[sizeof(req.host) - 1] = '\0';
    strcpy(req.user_agent, "MyOS/1.0");
    req.keep_alive = 0;

    char req_buf[768];
    int req_len = http_build_request(&req, req_buf, (int)sizeof(req_buf));
    if (req_len < 0) {
        tcp_close(sock);
        return -1;
    }
    if (tcp_send(sock, (uint8_t *)req_buf, (uint16_t)req_len) < 0) {
        tcp_close(sock);
        return -1;
    }

    int total = 0;
    uint32_t start_ms = timer_get_ms();
    uint32_t last_rx_ms = start_ms;
    int idle_spins = 0;
    while (total < resp_size - 1) {
        int want = resp_size - 1 - total;
        if (want > 1460) want = 1460;
        int n = tcp_recv(sock, (uint8_t *)(resp_buf + total), (uint16_t)want);
        if (n > 0) {
            total += n;
            last_rx_ms = timer_get_ms();
            idle_spins = 0;
            if (http_body_complete(resp_buf, total)) break;
        } else if (n < 0) {
            break;
        } else {
            uint32_t now = timer_get_ms();
            if ((uint32_t)(now - start_ms) >= (uint32_t)timeout_ms) break;
            if (total > 0 && (uint32_t)(now - last_rx_ms) >= HTTP_RECV_IDLE_MS) break;
            if (++idle_spins > 20000000) break;
        }
    }
    resp_buf[total] = '\0';
    total = http_decode_chunked_inplace(resp_buf, total);
    tcp_close(sock);
    return total;
}

int http_client_get(const char *host, uint32_t ip, int port, const char *path, char *resp_buf, int resp_size) {
    return http_client_get_ex(host, ip, port, path, resp_buf, resp_size, HTTP_RECV_TIMEOUT_MS);
}

int http_client_post(const char *host, uint32_t ip, int port, const char *path, const char *body, const char *content_type, char *resp_buf, int resp_size) {
    if (!host || !resp_buf || resp_size <= 1) return -1;
    int sock = tcp_socket();
    if (sock < 0) return -1;
    if (tcp_connect(sock, htonl(ip), htons((uint16_t)port)) < 0) {
        tcp_close(sock);
        return -1;
    }

    uint32_t t0 = timer_get_ms();
    int spin = 0;
    while (!tcp_is_established(sock)) {
        uint8_t scratch[32];
        int rc = tcp_recv(sock, scratch, sizeof(scratch));
        if (rc < 0 && !tcp_is_established(sock)) {
            tcp_close(sock);
            return -1;
        }
        if ((uint32_t)(timer_get_ms() - t0) >= HTTP_CONNECT_TIMEOUT_MS) break;
        if (++spin > 10000000) break;
    }
    if (!tcp_is_established(sock)) {
        tcp_close(sock);
        return -1;
    }

    http_request_t req;
    memset(&req, 0, sizeof(req));
    strcpy(req.method, "POST");
    if (path && path[0]) {
        strncpy(req.path, path, sizeof(req.path) - 1);
        req.path[sizeof(req.path) - 1] = '\0';
    } else {
        strcpy(req.path, "/");
    }
    strcpy(req.version, "HTTP/1.0");
    strncpy(req.host, host, sizeof(req.host) - 1);
    req.host[sizeof(req.host) - 1] = '\0';
    strcpy(req.user_agent, "MyOS/1.0");
    if (content_type) {
        strncpy(req.content_type, content_type, sizeof(req.content_type) - 1);
        req.content_type[sizeof(req.content_type) - 1] = '\0';
    } else {
        strcpy(req.content_type, "text/plain");
    }
    req.content_length = body ? (int)strlen(body) : 0;
    req.keep_alive = 0;

    char req_buf[1024];
    int req_len = http_build_request(&req, req_buf, (int)sizeof(req_buf));
    if (req_len < 0 || req_len + req.content_length >= (int)sizeof(req_buf)) {
        tcp_close(sock);
        return -1;
    }
    if (body && req.content_length > 0) {
        memcpy(req_buf + req_len, body, (size_t)req.content_length);
        req_len += req.content_length;
    }
    if (tcp_send(sock, (uint8_t *)req_buf, (uint16_t)req_len) < 0) {
        tcp_close(sock);
        return -1;
    }

    int total = 0;
    uint32_t start_ms = timer_get_ms();
    uint32_t last_rx_ms = start_ms;
    int idle_spins = 0;
    while (total < resp_size - 1) {
        int want = resp_size - 1 - total;
        if (want > 1460) want = 1460;
        int n = tcp_recv(sock, (uint8_t *)(resp_buf + total), (uint16_t)want);
        if (n > 0) {
            total += n;
            last_rx_ms = timer_get_ms();
            idle_spins = 0;
            if (http_body_complete(resp_buf, total)) break;
        } else if (n < 0) {
            break;
        } else {
            uint32_t now = timer_get_ms();
            if ((uint32_t)(now - start_ms) >= HTTP_RECV_TIMEOUT_MS) break;
            if (total > 0 && (uint32_t)(now - last_rx_ms) >= HTTP_RECV_IDLE_MS) break;
            if (++idle_spins > 20000000) break;
        }
    }
    resp_buf[total] = '\0';
    total = http_decode_chunked_inplace(resp_buf, total);
    tcp_close(sock);
    return total;
}

int http_server_start(int port) {
    (void)port;
    return 0;
}

int http_server_stop(void) {
    return 0;
}

void http_server_set_handler(int (*handler)(const http_request_t *req, http_response_t *resp, char *body_buf, int body_size)) {
    g_http_handler = handler;
}
