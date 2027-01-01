/* gui/nsfetch.c - page fetch layer for the browser render core.
 *
 * Supports:
 *   - about:home, about:net, about:adblock (real-time live system pages)
 *   - file:///... and /... (VFS local files)
 *   - http://... and bare domains (direct HTTP client + redirect following + AdBlock)
 *   - Plain search queries -> http://lite.duckduckgo.com/lite/?q=<url-encoded>
 *   - Honest HTTPS/TLS error page (no TLS 1.2/1.3 stack in this build)
 */
#include "nscore_test_page.h"
#include "../fs/vfs.h"
#include "../fs/ramfs.h"
#include "../net/http.h"
#include "../net/httpd.h"
#include "../net/ip.h"
#include "../net/dhcp.h"
#include "../net/dns.h"
#include "../net/net.h"
#include "../net/ip.h"
#include "../kernel/timer.h"
#include "../kernel/power_net.h"
#include "../kernel/acpi.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../kernel/heap.h"

#define NSFETCH_VFS_MAX   (256 * 1024)
#define NSFETCH_HTTP_MAX  (128 * 1024)
#define NSFETCH_CHUNK     4096
#define NSFETCH_ERR_MAX   192
#define NSFETCH_URL_MAX   256

#define NSFETCH_DDG_BASE  "http://lite.duckduckgo.com/lite/?q="

bool nsfetch_load(const char *target, char *out, int out_size, int *out_len);
const char *nsfetch_last_error(void);
int nsfetch_bytes_fetched(void);
int nsfetch_blocked_count(void);
bool nsfetch_adblock_enabled(void);
void nsfetch_set_adblock(bool enabled);
bool nsfetch_is_search_query(const char *input);
int nsfetch_build_search_url(const char *query, char *out, int out_size);

static char last_error[NSFETCH_ERR_MAX];
static int  bytes_fetched;
static int  adblock_blocked = 0;
static bool adblock_on = true;

static const char *const adblock_domains[] = {
    "doubleclick.net",
    "googlesyndication.com",
    "google-analytics.com",
    "googletagmanager.com",
    "adservice.google.com",
    "scorecardresearch.com",
    "adnxs.com",
    "taboola.com",
    "outbrain.com",
    "ads.yahoo.com",
    "pixel.facebook.com",
    NULL
};

int nsfetch_blocked_count(void) { return adblock_blocked; }
bool nsfetch_adblock_enabled(void) { return adblock_on; }
void nsfetch_set_adblock(bool enabled) { adblock_on = enabled; }

static void nsfetch_set_error(const char *msg) {
    strncpy(last_error, msg ? msg : "unknown error", sizeof(last_error) - 1);
    last_error[sizeof(last_error) - 1] = '\0';
}

static int nsfetch_bounded_len(const char *s, int cap) {
    int n = 0;
    while (n < cap && s[n]) n++;
    return n;
}

static void nsfetch_reset(char *out, int *out_len) {
    if (out) out[0] = '\0';
    if (out_len) *out_len = 0;
    bytes_fetched = 0;
}

static void nsfetch_html_escape(const char *src, char *dst, int dst_size) {
    if (!dst || dst_size <= 0) return;
    int pos = 0;
    for (const char *p = src ? src : ""; *p; p++) {
        const char *rep = NULL;
        if (*p == '&') rep = "&amp;";
        else if (*p == '<') rep = "&lt;";
        else if (*p == '>') rep = "&gt;";
        else if (*p == '"') rep = "&quot;";
        else if (*p == '\'') rep = "&#39;";
        if (rep) {
            int rl = (int)strlen(rep);
            if (pos + rl >= dst_size) break;
            memcpy(dst + pos, rep, (size_t)rl);
            pos += rl;
        } else {
            if (pos + 1 >= dst_size) break;
            dst[pos++] = *p;
        }
    }
    dst[pos] = '\0';
}

static bool nsfetch_str_contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i]) {
            char a = p[i], b = needle[i];
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
            if (a != b) break;
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

static bool nsfetch_is_blocked_url(const char *url) {
    if (!adblock_on || !url) return false;
    const char *host = url;
    if (strncasecmp(host, "http://", 7) == 0) host += 7;
    else if (strncasecmp(host, "https://", 8) == 0) host += 8;
    char hbuf[128];
    int n = 0;
    while (host[n] && host[n] != '/' && host[n] != ':' && n < (int)sizeof(hbuf) - 1) {
        hbuf[n] = host[n];
        n++;
    }
    hbuf[n] = '\0';
    for (int i = 0; adblock_domains[i]; i++) {
        if (nsfetch_str_contains_ci(hbuf, adblock_domains[i])) return true;
    }
    return false;
}

static bool nsfetch_parse_ipv4(const char *host, uint32_t *out_ip) {
    if (!host || !host[0] || !out_ip) return false;
    uint32_t ip = 0;
    int octet = 0, digits = 0, parts = 0;
    for (const char *p = host; *p; p++) {
        if (*p >= '0' && *p <= '9') {
            octet = octet * 10 + (*p - '0');
            if (octet > 255) return false;
            digits++;
        } else if (*p == '.') {
            if (digits == 0 || parts >= 3) return false;
            ip = (ip << 8) | (uint32_t)octet;
            octet = 0;
            digits = 0;
            parts++;
        } else {
            return false;
        }
    }
    if (digits == 0 || parts != 3) return false;
    ip = (ip << 8) | (uint32_t)octet;
    *out_ip = ip;
    return true;
}

/* True if input looks like a plain search query rather than a URL/path/host. */
bool nsfetch_is_search_query(const char *input) {
    if (!input) return false;
    while (*input == ' ' || *input == '\t') input++;
    if (!*input) return false;
    if (*input == '/') return false;
    if (strncasecmp(input, "about:", 6) == 0) return false;
    if (strncasecmp(input, "file:", 5) == 0) return false;
    if (strstr(input, "://") != NULL) return false;

    bool has_space = false, has_dot = false, has_colon = false;
    for (const char *p = input; *p; p++) {
        if (*p == ' ' || *p == '\t') has_space = true;
        else if (*p == '.') has_dot = true;
        else if (*p == ':') has_colon = true;
    }
    if (has_space) return true;
    if (strncmp(input, "localhost", 9) == 0 &&
        (input[9] == '\0' || input[9] == ':' || input[9] == '/')) {
        return false;
    }
    if (has_colon) return false;
    return !has_dot;
}

int nsfetch_build_search_url(const char *query, char *out, int out_size) {
    if (!query || !out || out_size <= 0) return -1;
    while (*query == ' ' || *query == '\t') query++;
    if (!*query) return -1;

    char encoded[200];
    int elen = http_url_encode(query, encoded, (int)sizeof(encoded));
    if (elen < 0) return -1;

    int n = snprintf(out, (size_t)out_size, "%s%s", NSFETCH_DDG_BASE, encoded);
    if (n <= 0 || n >= out_size) return -1;
    return n;
}

#define NSFETCH_PROXY_HOST "10.0.2.2"
#define NSFETCH_PROXY_IP   0x0A000202u
#define NSFETCH_PROXY_PORT 8088

static bool g_nsfetch_proxy_enabled = true;

bool nsfetch_proxy_enabled(void) { return g_nsfetch_proxy_enabled; }
void nsfetch_set_proxy_enabled(bool enabled) { g_nsfetch_proxy_enabled = enabled; }

static void nsfetch_url_encode(const char *src, char *dst, int dst_size) {
    static const char hex[] = "0123456789ABCDEF";
    int j = 0;
    for (int i = 0; src[i] && j + 4 < dst_size; i++) {
        unsigned char c = (unsigned char)src[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            dst[j++] = (char)c;
        } else {
            dst[j++] = '%';
            dst[j++] = hex[(c >> 4) & 0xFu];
            dst[j++] = hex[c & 0xFu];
        }
    }
    dst[j] = '\0';
}

static bool nsfetch_via_proxy(const char *endpoint, const char *param_key,
                              const char *raw_val, char *out, int out_size, int *out_len) {
    if (!g_nsfetch_proxy_enabled) return false;
    char enc[NSFETCH_URL_MAX];
    char ppath[NSFETCH_URL_MAX + 32];
    nsfetch_url_encode(raw_val, enc, (int)sizeof(enc));
    snprintf(ppath, sizeof(ppath), "%s?%s=%s", endpoint, param_key, enc);
    kprintf("[BROWSER] proxy=on target=%s via=%s:%d\n",
            raw_val, NSFETCH_PROXY_HOST, NSFETCH_PROXY_PORT);
    int cap = out_size;
    if (cap > NSFETCH_HTTP_MAX) cap = NSFETCH_HTTP_MAX;
    int n = http_client_get_ex(NSFETCH_PROXY_HOST, NSFETCH_PROXY_IP, NSFETCH_PROXY_PORT,
                               ppath, out, cap, HTTP_RECV_TIMEOUT_MS);
    if (n <= 0) {
        kprintf("[BROWSER] status=0 err=proxy_unreachable\n");
        return false;
    }
    if (n >= 5 && strncmp(out, "HTTP/", 5) == 0) {
        int body_off = http_find_body(out, n);
        if (body_off > 0 && body_off <= n) {
            int body_len = n - body_off;
            memmove(out, out + body_off, (size_t)body_len);
            out[body_len] = '\0';
            n = body_len;
        }
    }
    int len = nsfetch_bounded_len(out, n < cap ? n : cap);
    if (len > n) len = n;
    bytes_fetched = len;
    if (out_len) *out_len = len;
    kprintf("[BROWSER] status=200 bytes=%d\n", len);
    return true;
}

static bool nsfetch_https_error_page(const char *requested_url,
                                     const char *redirect_url,
                                     int status_code,
                                     char *out, int out_size, int *out_len) {
    char esc_req[256];
    char esc_redir[256];
    nsfetch_html_escape(requested_url ? requested_url : "", esc_req, (int)sizeof(esc_req));
    nsfetch_html_escape(redirect_url ? redirect_url : "", esc_redir, (int)sizeof(esc_redir));

    int len = 0;
    if (redirect_url && redirect_url[0]) {
        len = ksprintf(out, (size_t)out_size,
            "<html><head><title>HTTPS/TLS Not Available</title></head><body>"
            "<h1>HTTPS/TLS Is Not Available</h1>"
            "<blockquote><b>HTTPS/TLS is not yet available in this build; "
            "HTTP endpoints and local pages work.</b></blockquote>"
            "<hr>"
            "<h2>Request Details</h2>"
            "<ul>"
            "<li><b>Requested URL:</b> <code>%s</code></li>"
            "<li><b>HTTP Status:</b> <code>%d</code></li>"
            "<li><b>Redirect Location:</b> <code>%s</code></li>"
            "</ul>"
            "<p>The server redirected this plain HTTP request to an HTTPS endpoint, "
            "and this kernel build only includes minimal SHA-256/WPA2-PSK helpers "
            "(no TLS 1.2/1.3 handshake, X.509 verification, or AEAD record layer).</p>"
            "<p>If you run a local HTTP search proxy or plain HTTP server, "
            "it will be parsed and rendered directly.</p>"
            "<hr>"
            "<p><a href=\"about:home\">Back to Home</a> | "
            "<a href=\"file:///nova/index.html\">Local Test Page</a> | "
            "<a href=\"http://example.com/\">http://example.com/</a></p>"
            "</body></html>",
            esc_req, status_code, esc_redir);
    } else {
        len = ksprintf(out, (size_t)out_size,
            "<html><head><title>HTTPS/TLS Not Available</title></head><body>"
            "<h1>HTTPS/TLS Is Not Available</h1>"
            "<blockquote><b>HTTPS/TLS is not yet available in this build; "
            "HTTP endpoints and local pages work.</b></blockquote>"
            "<hr>"
            "<h2>Request Details</h2>"
            "<ul>"
            "<li><b>Requested URL:</b> <code>%s</code></li>"
            "</ul>"
            "<p>This kernel build only includes minimal SHA-256/WPA2-PSK helpers "
            "(no TLS 1.2/1.3 handshake, X.509 verification, or AEAD record layer), "
            "so encrypted HTTPS connections cannot be completed.</p>"
            "<hr>"
            "<p><a href=\"about:home\">Back to Home</a> | "
            "<a href=\"file:///nova/index.html\">Local Test Page</a> | "
            "<a href=\"http://example.com/\">http://example.com/</a></p>"
            "</body></html>",
            esc_req);
    }

    if (len < 0) len = 0;
    if (len >= out_size) len = out_size - 1;
    out[len] = '\0';
    bytes_fetched = len;
    last_error[0] = '\0';
    if (out_len) *out_len = len;
    return true;
}

#define NSFETCH_HIST_MAX 16
static char g_nsfetch_hist[NSFETCH_HIST_MAX][128];
static int  g_nsfetch_hist_count = 0;
static int  g_nsfetch_hist_head = 0;

static void nsfetch_hist_push(const char *url) {
    if (!url || !url[0] || strncasecmp(url, "about:", 6) == 0) return;
    int idx = g_nsfetch_hist_head % NSFETCH_HIST_MAX;
    strncpy(g_nsfetch_hist[idx], url, sizeof(g_nsfetch_hist[idx]) - 1);
    g_nsfetch_hist[idx][sizeof(g_nsfetch_hist[idx]) - 1] = '\0';
    g_nsfetch_hist_head = (idx + 1) % NSFETCH_HIST_MAX;
    if (g_nsfetch_hist_count < NSFETCH_HIST_MAX) g_nsfetch_hist_count++;
}

static bool nsfetch_about_page(const char *target, char *out, int out_size, int *out_len) {
    net_stats_t st;
    net_get_stats(&st);
    uint32_t ip = ip_get_my_ip();
    power_state_t pwr;
    power_get_state(&pwr);
    uint32_t secs = timer_get_seconds();
    uint32_t mins = secs / 60;

    int len = 0;
    if (strcmp(target, "about:history") == 0) {
        int pos = ksprintf(out, (size_t)out_size,
            "<html><head><title>History</title></head><body>"
            "<h1>Browsing History</h1>"
            "<p><a href=\"about:home\">Home</a> | <a href=\"about:bookmarks\">Bookmarks</a></p><ul>");
        if (g_nsfetch_hist_count == 0) {
            pos += ksprintf(out + pos, (size_t)(out_size - pos), "<li>No pages visited yet.</li>");
        } else {
            int start = (g_nsfetch_hist_head + NSFETCH_HIST_MAX - g_nsfetch_hist_count) % NSFETCH_HIST_MAX;
            for (int i = g_nsfetch_hist_count - 1; i >= 0 && pos < out_size - 200; i--) {
                int idx = (start + i) % NSFETCH_HIST_MAX;
                char esc[192];
                nsfetch_html_escape(g_nsfetch_hist[idx], esc, (int)sizeof(esc));
                pos += ksprintf(out + pos, (size_t)(out_size - pos),
                                "<li><a href=\"%s\">%s</a></li>", esc, esc);
            }
        }
        pos += ksprintf(out + pos, (size_t)(out_size - pos), "</ul></body></html>");
        out[pos] = '\0';
        bytes_fetched = pos;
        if (out_len) *out_len = pos;
        return true;
    } else if (strcmp(target, "about:bookmarks") == 0) {
        int len = ksprintf(out, (size_t)out_size,
            "<html><head><title>Bookmarks</title></head><body>"
            "<h1>Bookmarks</h1>"
            "<p><a href=\"about:home\">Home</a> | <a href=\"about:history\">History</a></p>"
            "<ul>"
            "<li><a href=\"http://127.0.0.1:8080\">Local MyOS HTTP Server (127.0.0.1:8080)</a></li>"
            "<li><a href=\"http://127.0.0.1:8080/api/status\">Server Status JSON (/api/status)</a></li>"
            "<li><a href=\"file:///nova/index.html\">Local Verification Page (/nova/index.html)</a></li>"
            "<li><a href=\"http://example.com\">Example.com (HTTP)</a></li>"
            "<li><a href=\"https://example.com\">Example.com (HTTPS via proxy)</a></li>"
            "</ul></body></html>");
        if (len < 0) len = 0;
        if (len >= out_size) len = out_size - 1;
        out[len] = '\0';
        bytes_fetched = len;
        if (out_len) *out_len = len;
        return true;
    } else if (strcmp(target, "about:net") == 0) {
        len = ksprintf(out, (size_t)out_size,
            "<html><head><title>Network &amp; Sysfs Live</title></head><body>"
            "<h1>Live Network &amp; Power Telemetry</h1>"
            "<p>This page updates in real time from kernel <code>/sys</code> interfaces.</p><hr>"
            "<h2>Ethernet (/sys/class/net/eth0)</h2>"
            "<ul>"
            "<li><b>Driver:</b> <code>%s</code></li>"
            "<li><b>Link State:</b> <code>%s</code></li>"
            "<li><b>IPv4 Address:</b> <code>%u.%u.%u.%u</code></li>"
            "<li><b>RX:</b> %llu packets (%llu bytes)</li>"
            "<li><b>TX:</b> %llu packets (%llu bytes)</li>"
            "</ul>"
            "<h2>Power (/sys/class/power_supply)</h2>"
            "<ul>"
            "<li><b>Status:</b> %s</li>"
            "<li><b>ACPI Battery (PNP0C0A):</b> %s</li>"
            "<li><b>Uptime:</b> %um %02us</li>"
            "</ul><hr>"
            "<p><a href=\"about:home\">Back to Home</a> | "
            "<a href=\"about:adblock\">AdBlock Status</a></p>"
            "</body></html>",
            st.driver_name[0] ? st.driver_name : "none",
            (st.driver_ready && st.link_enabled) ? "up" : "down",
            (ip >> 24) & 0xFF, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF,
            (unsigned long long)st.rx_packets, (unsigned long long)st.rx_bytes,
            (unsigned long long)st.tx_packets, (unsigned long long)st.tx_bytes,
            pwr.status_str,
            acpi_has_battery() ? "Present" : "Not present (AC Online)",
            (unsigned)mins, (unsigned)(secs % 60));
    } else if (strcmp(target, "about:adblock") == 0) {
        len = ksprintf(out, (size_t)out_size,
            "<html><head><title>Viper AdBlock &amp; Privacy</title></head><body>"
            "<h1>AdBlock &amp; Tracker Shield</h1>"
            "<p>Built-in domain filter inspired by Viper Browser.</p><hr>"
            "<p><b>Shield Status:</b> %s | <b>Blocked Requests:</b> %d</p>"
            "<h2>Filtered Domains</h2><ul>"
            "<li><code>doubleclick.net</code></li>"
            "<li><code>googlesyndication.com</code></li>"
            "<li><code>google-analytics.com</code></li>"
            "<li><code>googletagmanager.com</code></li>"
            "<li><code>adservice.google.com</code></li>"
            "<li><code>scorecardresearch.com</code></li>"
            "<li><code>taboola.com</code> / <code>outbrain.com</code></li>"
            "</ul><hr>"
            "<p><a href=\"about:home\">Back to Home</a> | "
            "<a href=\"about:net\">Live Network Stats</a></p>"
            "</body></html>",
            adblock_on ? "Active" : "Disabled",
            adblock_blocked);
    } else {
        /* about:home (default) with DuckDuckGo search box & quick links */
        len = ksprintf(out, (size_t)out_size,
            "<html><head><title>MyOS Browser - Home</title></head><body>"
            "<h1>MyOS Browser</h1>"
            "<p>Lightweight tabbed HTML browser with local HTTP server, AdBlock, and optional HTTPS proxy.</p>"
            "<h2>Search</h2>"
            "<form action=\"http://lite.duckduckgo.com/lite/\" method=\"get\">"
            "<input type=\"search\" name=\"q\" placeholder=\"Search the web with DuckDuckGo...\"> "
            "<input type=\"submit\" value=\"Search\">"
            "</form>"
            "<p><i>Tip: plain words typed in the address bar search DuckDuckGo automatically.</i></p><hr>"
            "<h2>Quick Launch</h2><ul>"
            "<li><a href=\"http://127.0.0.1:8080/\">Local Server (http://127.0.0.1:8080/)</a></li>"
            "<li><a href=\"http://127.0.0.1:8080/api/status\">Server Status JSON (/api/status)</a></li>"
            "<li><a href=\"file:///nova/index.html\">Local Nova Page (file:///nova/index.html)</a></li>"
            "<li><a href=\"file:///proc/meminfo\">Kernel Memory Info (file:///proc/meminfo)</a></li>"
            "<li><a href=\"http://example.com/\">Example (http://example.com/)</a></li>"
            "<li><a href=\"about:net\">Network &amp; Power Telemetry</a> | <a href=\"about:history\">History</a> | <a href=\"about:bookmarks\">Bookmarks</a></li>"
            "<li><a href=\"about:adblock\">AdBlock &amp; Privacy Shield</a> (%d blocked)</li>"
            "</ul><hr>"
            "<h2>System Status</h2>"
            "<p><b>NIC:</b> <code>%s</code> (%s) | <b>IP:</b> <code>%u.%u.%u.%u</code> | "
            "<b>RX/TX:</b> %llu / %llu pkts | <b>Uptime:</b> %um %02us</p>"
            "<p><b>Transport:</b> Direct HTTP &amp; local VFS; HTTPS via host proxy <code>10.0.2.2:8088</code> (toggleable in toolbar).</p>"
            "<p>Shortcuts: <code>Ctrl+L</code> address bar, <code>Ctrl+T</code> new tab, "
            "<code>Ctrl+W</code> close tab, <code>Ctrl+F</code> find, <code>F5</code> reload.</p>"
            "</body></html>",
            adblock_blocked,
            st.driver_name[0] ? st.driver_name : "none",
            (st.driver_ready && st.link_enabled) ? "up" : "down",
            (ip >> 24) & 0xFF, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF,
            (unsigned long long)st.rx_packets, (unsigned long long)st.tx_packets,
            (unsigned)mins, (unsigned)(secs % 60));
    }

    if (len < 0) len = 0;
    if (len >= out_size) len = out_size - 1;
    out[len] = '\0';
    bytes_fetched = len;
    if (out_len) *out_len = len;
    return true;
}

static const char *nsfetch_vfs_path(const char *target, char *tmp, int tmp_size) {
    const char *p;
    if (strncmp(target, "file:", 5) == 0) {
        p = target + 5;
    } else {
        p = target;
    }
    if (p[0] == '/' && p[1] == '/') {
        p += 2;
        while (*p && *p != '/') p++;
    }
    if (*p != '/') {
        return NULL;
    }
    strncpy(tmp, p, (size_t)tmp_size - 1);
    tmp[tmp_size - 1] = '\0';
    return tmp;
}

static bool nsfetch_from_vfs(const char *target, char *out, int out_size,
                             int *out_len) {
    char path[128];
    const char *p = nsfetch_vfs_path(target, path, (int)sizeof(path));
    if (!p) {
        nsfetch_reset(out, out_len);
        nsfetch_set_error("file: URL must carry an absolute path");
        return false;
    }
    vfs_node_t *node = vfs_resolve_path(p);
    if (!node) {
        nsfetch_reset(out, out_len);
        snprintf(last_error, sizeof(last_error), "file not found: %s", p);
        return false;
    }
    if (!(node->flags & VFS_FILE) || !node->read) {
        nsfetch_reset(out, out_len);
        snprintf(last_error, sizeof(last_error), "not a readable file: %s", p);
        return false;
    }
    if (node->length > NSFETCH_VFS_MAX) {
        nsfetch_reset(out, out_len);
        snprintf(last_error, sizeof(last_error),
                 "file too large: %s (%u bytes > 256KB)", p, node->length);
        return false;
    }
    int total = 0;
    uint32_t off = 0;
    /* /proc files may report length == 0 while still yielding readable bytes. */
    uint32_t target_len = node->length;
    if (target_len == 0) {
        while (total < out_size - 1) {
            int want = out_size - 1 - total;
            if (want > NSFETCH_CHUNK) want = NSFETCH_CHUNK;
            int n = vfs_read(node, off, (uint32_t)want, out + total);
            if (n <= 0) break;
            total += n;
            off += (uint32_t)n;
        }
    } else {
        while (off < target_len && total < out_size - 1) {
            int want = (int)(target_len - off);
            if (want > NSFETCH_CHUNK) want = NSFETCH_CHUNK;
            if (want > out_size - 1 - total) want = out_size - 1 - total;
            int n = vfs_read(node, off, (uint32_t)want, out + total);
            if (n <= 0) break;
            total += n;
            off += (uint32_t)n;
        }
    }
    out[total] = '\0';
    bytes_fetched = total;
    if (out_len) *out_len = total;
    if (total == 0 && node->length > 0) {
        nsfetch_reset(out, out_len);
        nsfetch_set_error("VFS read failed (offset or size refused)");
        return false;
    }
    return true;
}

static bool nsfetch_from_http(const char *start_url, char *out, int out_size,
                              int *out_len) {
    char orig_url[NSFETCH_URL_MAX];
    char cur_url[NSFETCH_URL_MAX];
    strncpy(orig_url, start_url, sizeof(orig_url) - 1);
    orig_url[sizeof(orig_url) - 1] = '\0';
    strncpy(cur_url, start_url, sizeof(cur_url) - 1);
    cur_url[sizeof(cur_url) - 1] = '\0';

    int cap = out_size;
    if (cap > NSFETCH_HTTP_MAX) cap = NSFETCH_HTTP_MAX;

    for (int hop = 0; hop <= HTTP_MAX_REDIRECTS; hop++) {
        if (nsfetch_is_blocked_url(cur_url)) {
            adblock_blocked++;
            char esc[256];
            nsfetch_html_escape(cur_url, esc, (int)sizeof(esc));
            int len = ksprintf(out, (size_t)out_size,
                "<html><head><title>Blocked by AdBlock</title></head><body>"
                "<h1>Blocked by Viper AdBlock</h1>"
                "<p>The request to <code>%s</code> matched a tracker/ad filter rule.</p>"
                "<p><a href=\"about:adblock\">View AdBlock Settings</a> | "
                "<a href=\"about:home\">Home</a></p></body></html>", esc);
            if (len < 0) len = 0;
            if (len >= out_size) len = out_size - 1;
            out[len] = '\0';
            bytes_fetched = len;
            if (out_len) *out_len = len;
            return true;
        }

        char scheme[16];
        char host[128];
        char path[256];
        int port = HTTP_PORT;
        if (http_parse_url(cur_url, scheme, (int)sizeof(scheme),
                           host, (int)sizeof(host), &port,
                           path, (int)sizeof(path)) != 0) {
            nsfetch_reset(out, out_len);
            snprintf(last_error, sizeof(last_error), "Invalid URL: %s", cur_url);
            return false;
        }

        /* Route HTTPS URLs through the host HTTP-to-HTTPS proxy if enabled. */
        if (strcmp(scheme, "https") == 0) {
            if (nsfetch_via_proxy("/fetch", "url", cur_url, out, out_size, out_len)) {
                return true;
            }
            return nsfetch_https_error_page(orig_url,
                                            (hop > 0) ? cur_url : NULL,
                                            (hop > 0) ? 302 : 0,
                                            out, out_size, out_len);
        }

        uint32_t ip = 0;
        uint32_t my_ip = dhcp_get_ip();
        if (my_ip == 0) my_ip = ip_get_my_ip();
        bool is_local_host = (strncasecmp(host, "localhost", 10) == 0);
        if (!is_local_host) {
            if (nsfetch_parse_ipv4(host, &ip)) {
                if (((ip >> 24) & 0xFFu) == 127u || (my_ip != 0 && ip == my_ip)) {
                    is_local_host = true;
                }
            }
        }
        /* Short-circuit loopback / self-IP straight to embedded httpd so local
         * Server Mode pages load cleanly without hitting e1000. */
        if (is_local_host) {
            kprintf("[BROWSER] open %s (local loopback port=%d path=%s)\n", cur_url, port, path);
            int llen = 0;
            int status = httpd_serve_local(path, out, out_size, &llen);
            if (status >= 200) {
                bytes_fetched = llen;
                if (out_len) *out_len = llen;
                kprintf("[BROWSER] status=%d bytes=%d\n", status, llen);
                return true;
            }
            nsfetch_reset(out, out_len);
            snprintf(last_error, sizeof(last_error),
                     "Local HTTP server error on %s:%d", host, port);
            kprintf("[BROWSER] status=%d err=%s\n", status, last_error);
            return false;
        }

        if (!nsfetch_parse_ipv4(host, &ip)) {
            if (dns_resolve(host, &ip) < 0) {
                nsfetch_reset(out, out_len);
                snprintf(last_error, sizeof(last_error), "DNS resolve failed: %s", host);
                kprintf("[BROWSER] open %s dns=FAIL err=%s\n", cur_url, last_error);
                return false;
            }
        }
        kprintf("[BROWSER] open %s dns=%u.%u.%u.%u port=%d\n", cur_url,
                (unsigned)((ip >> 24) & 0xFFu), (unsigned)((ip >> 16) & 0xFFu),
                (unsigned)((ip >> 8) & 0xFFu), (unsigned)(ip & 0xFFu), port);

        int n = http_client_get_ex(host, ip, port, path, out, cap, HTTP_RECV_TIMEOUT_MS);
        if (n <= 0) {
            nsfetch_reset(out, out_len);
            snprintf(last_error, sizeof(last_error),
                     "HTTP request timed out or failed: %s", host);
            kprintf("[BROWSER] status=0 err=%s\n", last_error);
            return false;
        }

        /* Check HTTP status and redirects if headers are present. */
        if (n >= 5 && strncmp(out, "HTTP/", 5) == 0) {
            http_response_t resp;
            if (http_parse_response(out, n, &resp) == 0) {
                if (http_is_redirect_status(resp.status_code) && resp.location[0]) {
                    char next_url[NSFETCH_URL_MAX];
                    if (http_resolve_redirect(cur_url, resp.location,
                                              next_url, (int)sizeof(next_url)) != 0) {
                        nsfetch_reset(out, out_len);
                        snprintf(last_error, sizeof(last_error),
                                 "Invalid redirect Location: %s", resp.location);
                        return false;
                    }
                    if (strncasecmp(next_url, "https://", 8) == 0) {
                        if (nsfetch_via_proxy("/fetch", "url", next_url, out, out_size, out_len)) {
                            return true;
                        }
                        return nsfetch_https_error_page(orig_url, next_url,
                                                        resp.status_code,
                                                        out, out_size, out_len);
                    }
                    if (hop == HTTP_MAX_REDIRECTS) {
                        nsfetch_reset(out, out_len);
                        nsfetch_set_error("Too many HTTP redirects (max 3)");
                        return false;
                    }
                    strncpy(cur_url, next_url, sizeof(cur_url) - 1);
                    cur_url[sizeof(cur_url) - 1] = '\0';
                    continue;
                }
            }

            /* Strip HTTP headers before handing body to HTML parser. */
            int body_off = http_find_body(out, n);
            if (body_off > 0 && body_off <= n) {
                int body_len = n - body_off;
                memmove(out, out + body_off, (size_t)body_len);
                out[body_len] = '\0';
                n = body_len;
            }
        }

        int len = nsfetch_bounded_len(out, n < cap ? n : cap);
        if (len > n) len = n;
        bytes_fetched = len;
        if (out_len) *out_len = len;
        return true;
    }

    nsfetch_reset(out, out_len);
    nsfetch_set_error("Too many HTTP redirects (max 3)");
    return false;
}

bool nsfetch_load(const char *target, char *out, int out_size, int *out_len) {
    if (!target || !target[0] || !out || out_size <= 0) {
        nsfetch_reset(out, out_len);
        nsfetch_set_error("no target given");
        return false;
    }
    if (strncasecmp(target, "about:", 6) == 0) {
        return nsfetch_about_page(target, out, out_size, out_len);
    }
    if (strncasecmp(target, "https://", 8) == 0) {
        if (nsfetch_via_proxy("/fetch", "url", target, out, out_size, out_len)) {
            return true;
        }
        return nsfetch_https_error_page(target, NULL, 0, out, out_size, out_len);
    }
    if (strncasecmp(target, "http://", 7) == 0) {
        nsfetch_hist_push(target);
        return nsfetch_from_http(target, out, out_size, out_len);
    }
    if (strncasecmp(target, "file:", 5) == 0 || target[0] == '/') {
        return nsfetch_from_vfs(target, out, out_size, out_len);
    }
    if (nsfetch_is_search_query(target)) {
        if (nsfetch_via_proxy("/search", "q", target, out, out_size, out_len)) {
            return true;
        }
        char ddg_url[NSFETCH_URL_MAX];
        if (nsfetch_build_search_url(target, ddg_url, (int)sizeof(ddg_url)) > 0) {
            return nsfetch_from_http(ddg_url, out, out_size, out_len);
        }
    }
    /* Auto-prefix http:// for bare domain names (e.g. "example.com") */
    bool has_dot = false, has_colon = false;
    for (const char *p = target; *p; p++) {
        if (*p == '.') has_dot = true;
        if (*p == ':') has_colon = true;
    }
    if (has_dot || has_colon) {
        char http_url[NSFETCH_URL_MAX];
        snprintf(http_url, sizeof(http_url), "http://%s", target);
        return nsfetch_from_http(http_url, out, out_size, out_len);
    }

    nsfetch_reset(out, out_len);
    char shown[64];
    strncpy(shown, target, sizeof(shown) - 1);
    shown[sizeof(shown) - 1] = '\0';
    snprintf(last_error, sizeof(last_error),
             "unsupported target '%s' (use about:home, /path or http://host)",
             shown);
    return false;
}

const char *nsfetch_last_error(void) {
    return last_error;
}

int nsfetch_bytes_fetched(void) {
    return bytes_fetched;
}

static void nsfetch_write_file(vfs_node_t *dir, const char *name,
                               const char *data, size_t len) {
    vfs_node_t *f = dir && dir->finddir ? dir->finddir(dir, name) : NULL;
    if (!f) {
        if (dir && dir->create && dir->create(dir, name, 0) == 0 && dir->finddir)
            f = dir->finddir(dir, name);
        else if (dir)
            f = ramfs_create_file(dir, name);
    }
    if (!f || !f->write) return;
    vfs_write(f, 0, (uint32_t)len, (const uint8_t *)data);
}

void nsfetch_seed_test_pages(void) {
    vfs_node_t *dir = vfs_resolve_path("/nova");
    if (!dir) {
        kprintf("[BROWSER] no /nova volume; test pages skipped\n");
        return;
    }
    nsfetch_write_file(dir, "index.html", NSPAGE_TEST_HTML,
                       strlen(NSPAGE_TEST_HTML));
    nsfetch_write_file(dir, "link.html", NSPAGE_LINK_HTML,
                       strlen(NSPAGE_LINK_HTML));
    kprintf("[BROWSER] test pages seeded on /nova (index.html, link.html)\n");
}
