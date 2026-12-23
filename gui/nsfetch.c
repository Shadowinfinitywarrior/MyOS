/* gui/nsfetch.c - page fetch layer for the browser render core.
 *
 * Supports:
 *   - about:home, about:net, about:adblock (real-time live system pages)
 *   - file:/... and /... (VFS local files)
 *   - http://... and bare domains (via net/web.c + Viper-style AdBlock filter)
 */
#include "../fs/vfs.h"
#include "../net/web.h"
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

bool nsfetch_load(const char *target, char *out, int out_size, int *out_len);
const char *nsfetch_last_error(void);
int nsfetch_bytes_fetched(void);
int nsfetch_blocked_count(void);
bool nsfetch_adblock_enabled(void);
void nsfetch_set_adblock(bool enabled);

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
    /* Extract host part after http:// */
    const char *host = url;
    if (strncmp(host, "http://", 7) == 0) host += 7;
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

static bool nsfetch_about_page(const char *target, char *out, int out_size, int *out_len) {
    net_stats_t st;
    net_get_stats(&st);
    uint32_t ip = ip_get_my_ip();
    power_state_t pwr;
    power_get_state(&pwr);
    uint32_t secs = timer_get_seconds();
    uint32_t mins = secs / 60;

    int len = 0;
    if (strcmp(target, "about:net") == 0) {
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
        /* about:home (default) */
        len = ksprintf(out, (size_t)out_size,
            "<html><head><title>MyOS Browser - Home</title></head><body>"
            "<h1>MyOS Inbuilt Browser</h1>"
            "<p>Lightweight tabbed HTML browser with live system telemetry and built-in AdBlock.</p><hr>"
            "<h2>Quick Links</h2><ul>"
            "<li><a href=\"about:net\">Live Network &amp; Power Telemetry</a> (real-time)</li>"
            "<li><a href=\"about:adblock\">AdBlock &amp; Privacy Shield</a> (%d blocked)</li>"
            "<li><a href=\"/nova/index.html\">Local Verification Page (/nova/index.html)</a></li>"
            "<li><a href=\"http://example.com/\">http://example.com/</a> (HTTP over VirtIO-Net)</li>"
            "<li><a href=\"http://neverssl.com/\">http://neverssl.com/</a> (Plain HTTP test)</li>"
            "</ul><hr>"
            "<h2>Live Status</h2>"
            "<p><b>NIC:</b> <code>%s</code> (%s) | <b>IP:</b> <code>%u.%u.%u.%u</code> | "
            "<b>RX/TX:</b> %llu / %llu pkts | <b>Uptime:</b> %um %02us</p>"
            "<p>Tips: <code>Ctrl+T</code> new tab, <code>Ctrl+W</code> close tab, "
            "<code>Ctrl+D</code> bookmark, <code>Ctrl+F</code> find in page, <code>F5</code> reload.</p>"
            "</body></html>",
            adblock_blocked,
            st.driver_name[0] ? st.driver_name : "none",
            (st.driver_ready && st.link_enabled) ? "up" : "down",
            (ip >> 24) & 0xFF, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF,
            (unsigned long long)st.rx_packets, (unsigned long long)st.tx_packets,
            (unsigned)mins, (unsigned)(secs % 60));
    }

    if (len < 0) len = 0;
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
    const char *p = nsfetch_vfs_path(target, path, sizeof(path));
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
    while (off < node->length && total < out_size - 1) {
        int want = (int)(node->length - off);
        if (want > NSFETCH_CHUNK) want = NSFETCH_CHUNK;
        if (want > out_size - 1 - total) want = out_size - 1 - total;
        int n = vfs_read(node, off, (uint32_t)want, out + total);
        if (n <= 0) break;
        total += n;
        off += (uint32_t)n;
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

static bool nsfetch_from_http(const char *url, char *out, int out_size,
                              int *out_len) {
    if (nsfetch_is_blocked_url(url)) {
        adblock_blocked++;
        int len = ksprintf(out, (size_t)out_size,
            "<html><head><title>Blocked by AdBlock</title></head><body>"
            "<h1>Blocked by Viper AdBlock</h1>"
            "<p>The request to <code>%s</code> matched a tracker/ad filter rule.</p>"
            "<p><a href=\"about:adblock\">View AdBlock Settings</a> | "
            "<a href=\"about:home\">Home</a></p></body></html>", url);
        if (len < 0) len = 0;
        bytes_fetched = len;
        if (out_len) *out_len = len;
        return true;
    }

    int cap = out_size;
    if (cap > NSFETCH_HTTP_MAX) cap = NSFETCH_HTTP_MAX;
    int n = web_fetch(url, out, cap);
    if (n <= 0) {
        char reason[NSFETCH_ERR_MAX];
        int len = nsfetch_bounded_len(out, cap);
        if (len >= (int)sizeof(reason)) len = (int)sizeof(reason) - 1;
        for (int i = 0; i < len; i++) reason[i] = out[i];
        reason[len] = '\0';
        nsfetch_reset(out, out_len);
        if (reason[0]) snprintf(last_error, sizeof(last_error), "%s", reason);
        else nsfetch_set_error("HTTP fetch failed (DNS or connect error)");
        return false;
    }
    int len = nsfetch_bounded_len(out, n < cap ? n : cap);
    if (len > n) len = n;
    bytes_fetched = len;
    if (out_len) *out_len = len;
    return true;
}

bool nsfetch_load(const char *target, char *out, int out_size, int *out_len) {
    if (!target || !target[0] || !out || out_size <= 0) {
        nsfetch_reset(out, out_len);
        nsfetch_set_error("no target given");
        return false;
    }
    if (strncmp(target, "about:", 6) == 0) {
        return nsfetch_about_page(target, out, out_size, out_len);
    }
    if (strncmp(target, "https://", 8) == 0) {
        nsfetch_reset(out, out_len);
        nsfetch_set_error("HTTPS not supported (no TLS in kernel yet)");
        return false;
    }
    if (strncmp(target, "http://", 7) == 0) {
        return nsfetch_from_http(target, out, out_size, out_len);
    }
    if (strncmp(target, "file:", 5) == 0 || target[0] == '/') {
        return nsfetch_from_vfs(target, out, out_size, out_len);
    }
    /* Auto-prefix http:// for bare domain names (e.g. "example.com") */
    bool has_dot = false, has_colon = false;
    for (const char *p = target; *p; p++) {
        if (*p == '.') has_dot = true;
        if (*p == ':') has_colon = true;
    }
    if (has_dot && !has_colon) {
        char http_url[256];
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

#include "nscore_test_page.h"
#include "../fs/ramfs.h"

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
