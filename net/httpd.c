#include "httpd.h"
#include "tcp.h"
#include "byteorder.h"
#include "dhcp.h"
#include "ip.h"
#include "../fs/vfs.h"
#include "../fs/ramfs.h"
#include "../kernel/heap.h"
#include "../kernel/pmm.h"
#include "../kernel/process.h"
#include "../kernel/server.h"
#include "../kernel/timer.h"
#include "../include/blkdev.h"
#include "../lib/string.h"
#include "../lib/printf.h"

#define HTTPD_REQ_BUF_SIZE   2048u
#define HTTPD_BODY_BUF_SIZE  8192u
#define HTTPD_HDR_BUF_SIZE   512u
#define HTTPD_SEND_BUF_SIZE  (HTTPD_HDR_BUF_SIZE + HTTPD_BODY_BUF_SIZE)
#define HTTPD_TCP_MAX_CHUNK  1460u

/* All large state and buffers live in static .bss (zero-initialized). */
static httpd_status_t g_httpd;
static bool           g_httpd_inited;
static bool           g_listen_active;
static int            g_listen_fd;
static char           g_req_buf[HTTPD_REQ_BUF_SIZE];
static char           g_hdr_buf[HTTPD_HDR_BUF_SIZE];
static uint8_t        g_body_buf[HTTPD_BODY_BUF_SIZE];
static uint8_t        g_send_buf[HTTPD_SEND_BUF_SIZE];

static void httpd_log(const char *method, const char *path, int status, uint32_t bytes) {
    uint32_t idx = g_httpd.log_head % HTTPD_LOG_CAP;
    snprintf(g_httpd.last_log[idx], HTTPD_LOG_LINE_MAX,
             "[%lus] %s %s -> %d (%uB)",
             (unsigned long)timer_get_seconds(),
             method ? method : "?",
             path ? path : "/",
             status,
             (unsigned)bytes);
    g_httpd.last_log[idx][HTTPD_LOG_LINE_MAX - 1] = '\0';
    g_httpd.log_head = (idx + 1u) % HTTPD_LOG_CAP;
    if (g_httpd.log_count < HTTPD_LOG_CAP) g_httpd.log_count++;
}

static int httpd_send_all(int fd, const void *data, uint32_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t sent = 0;
    while (sent < len) {
        uint32_t chunk = len - sent;
        if (chunk > HTTPD_TCP_MAX_CHUNK) chunk = HTTPD_TCP_MAX_CHUNK;
        int n = tcp_send(fd, p + sent, (uint16_t)chunk);
        if (n <= 0) return -1;
        sent += (uint32_t)n;
    }
    return (int)sent;
}

static const char *httpd_content_type(const char *path) {
    const char *dot = strrchr(path, '.');
    if (!dot) return "application/octet-stream";
    if (strncasecmp(dot, ".html", 6) == 0 || strncasecmp(dot, ".htm", 5) == 0) {
        return "text/html; charset=utf-8";
    }
    if (strncasecmp(dot, ".css", 5) == 0) return "text/css";
    if (strncasecmp(dot, ".js", 4) == 0)  return "application/javascript";
    if (strncasecmp(dot, ".json", 6) == 0) return "application/json";
    if (strncasecmp(dot, ".txt", 5) == 0) return "text/plain; charset=utf-8";
    if (strncasecmp(dot, ".svg", 5) == 0) return "image/svg+xml";
    if (strncasecmp(dot, ".png", 5) == 0) return "image/png";
    if (strncasecmp(dot, ".ico", 5) == 0) return "image/x-icon";
    return "application/octet-stream";
}

static bool httpd_is_safe_path(const char *p) {
    if (!p || p[0] != '/') return false;
    for (size_t i = 0; p[i] != '\0'; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c < 0x20u || c == 0x7Fu || c == '\\') return false;
        if (p[i] == '.' && p[i + 1] == '.') return false;
    }
    return true;
}

static int httpd_count_active_daemons(void) {
    static const char *const names[] = {
        "logd", "devmgr", "mountd", "netmgr", "audiosrv", "powersrv"
    };
    int count = 0;
    int cap = process_table_capacity();
    for (int d = 0; d < 6; d++) {
        for (int i = 0; i < cap; i++) {
            process_t *p = process_table_get(i);
            if (!p) continue;
            if (p->state == PROC_UNUSED || p->state == PROC_ZOMBIE || p->state == PROC_DEAD) {
                continue;
            }
            if (strcmp(p->name, names[d]) == 0) {
                count++;
                break;
            }
        }
    }
    return count;
}

static uint32_t httpd_build_status_json(char *buf, uint32_t cap) {
    uint64_t total_pages = pmm_get_total_pages();
    uint64_t free_pages = pmm_get_free_pages();
    uint64_t total_kb = total_pages * 4ULL;
    uint64_t free_kb = free_pages * 4ULL;
    uint64_t used_kb = (total_kb >= free_kb) ? (total_kb - free_kb) : 0ULL;

    size_t heap_used = 0;
    size_t heap_free = 0;
    heap_stats(&heap_used, &heap_free);

    uint32_t ip = dhcp_get_ip();
    if (ip == 0) ip = ip_get_my_ip();

    int n = snprintf(buf, cap,
        "{\"uptime_sec\":%u,"
        "\"ram_total_kb\":%llu,"
        "\"ram_free_kb\":%llu,"
        "\"ram_used_kb\":%llu,"
        "\"heap_used_bytes\":%llu,"
        "\"heap_free_bytes\":%llu,"
        "\"storage_devices\":%d,"
        "\"ip\":\"%u.%u.%u.%u\","
        "\"daemons_active\":%d,"
        "\"server_mode\":%u,"
        "\"httpd_port\":%u,"
        "\"requests\":%llu,"
        "\"bytes_served\":%llu,"
        "\"errors_404\":%llu}\n",
        (unsigned)timer_get_seconds(),
        (unsigned long long)total_kb,
        (unsigned long long)free_kb,
        (unsigned long long)used_kb,
        (unsigned long long)heap_used,
        (unsigned long long)heap_free,
        blkdev_count(),
        (unsigned)((ip >> 24) & 0xFFu),
        (unsigned)((ip >> 16) & 0xFFu),
        (unsigned)((ip >> 8) & 0xFFu),
        (unsigned)(ip & 0xFFu),
        httpd_count_active_daemons(),
        server_is_mode() ? 1u : 0u,
        (unsigned)g_httpd.port,
        (unsigned long long)g_httpd.requests,
        (unsigned long long)g_httpd.bytes_served,
        (unsigned long long)g_httpd.errors_404);
    if (n < 0) return 0;
    if ((uint32_t)n >= cap) return cap - 1u;
    return (uint32_t)n;
}

static void httpd_send_response(int fd, const char *method, const char *path,
                                int code, const char *reason, const char *ctype,
                                const void *body, uint32_t body_len) {
    int hlen = snprintf(g_hdr_buf, sizeof(g_hdr_buf),
                        "HTTP/1.0 %d %s\r\n"
                        "Server: MyOS-httpd/1.0\r\n"
                        "Content-Type: %s\r\n"
                        "Content-Length: %u\r\n"
                        "Connection: close\r\n\r\n",
                        code, reason, ctype, (unsigned)body_len);
    if (hlen < 0) return;
    if ((uint32_t)hlen >= sizeof(g_hdr_buf)) hlen = (int)sizeof(g_hdr_buf) - 1;

    uint32_t total = (uint32_t)hlen;
    memcpy(g_send_buf, g_hdr_buf, (size_t)hlen);
    if (body && body_len > 0) {
        if (total + body_len > sizeof(g_send_buf)) {
            body_len = (uint32_t)sizeof(g_send_buf) - total;
        }
        memcpy(g_send_buf + total, body, body_len);
        total += body_len;
    }

    (void)httpd_send_all(fd, g_send_buf, total);
    g_httpd.requests++;
    g_httpd.bytes_served += total;
    if (code == 404) g_httpd.errors_404++;
    httpd_log(method, path, code, total);
}

static void httpd_handle_client(int fd) {
    g_httpd.active_conns = 1;
    memset(g_req_buf, 0, sizeof(g_req_buf));

    int n = tcp_recv(fd, g_req_buf, (uint16_t)(sizeof(g_req_buf) - 1u));
    if (n <= 0) {
        g_httpd.active_conns = 0;
        return;
    }
    g_req_buf[n] = '\0';

    /* Parse request line: METHOD TARGET HTTP/... */
    char method[16];
    char target[128];
    memset(method, 0, sizeof(method));
    memset(target, 0, sizeof(target));

    int pos = 0;
    int mi = 0;
    while (pos < n && g_req_buf[pos] != ' ' && g_req_buf[pos] != '\r' &&
           g_req_buf[pos] != '\n' && mi < (int)sizeof(method) - 1) {
        method[mi++] = g_req_buf[pos++];
    }
    method[mi] = '\0';

    while (pos < n && g_req_buf[pos] == ' ') pos++;

    int ti = 0;
    while (pos < n && g_req_buf[pos] != ' ' && g_req_buf[pos] != '\r' &&
           g_req_buf[pos] != '\n' && ti < (int)sizeof(target) - 1) {
        target[ti++] = g_req_buf[pos++];
    }
    target[ti] = '\0';

    /* Strip query string and fragment. */
    char *q = strchr(target, '?');
    if (q) *q = '\0';
    char *hash = strchr(target, '#');
    if (hash) *hash = '\0';

    if (method[0] == '\0' || target[0] == '\0' || !httpd_is_safe_path(target)) {
        static const char bad[] = "400 Bad Request\n";
        httpd_send_response(fd, method[0] ? method : "BAD", target[0] ? target : "?",
                            400, "Bad Request", "text/plain; charset=utf-8",
                            bad, (uint32_t)(sizeof(bad) - 1u));
        g_httpd.active_conns = 0;
        return;
    }

    if (strcmp(method, "GET") != 0 && strcmp(method, "HEAD") != 0) {
        static const char unmeth[] = "405 Method Not Allowed\n";
        httpd_send_response(fd, method, target,
                            405, "Method Not Allowed", "text/plain; charset=utf-8",
                            unmeth, (uint32_t)(sizeof(unmeth) - 1u));
        g_httpd.active_conns = 0;
        return;
    }

    bool is_head = (strcmp(method, "HEAD") == 0);

    /* Dynamic JSON endpoint */
    if (strcmp(target, "/api/status") == 0) {
        uint32_t jlen = httpd_build_status_json((char *)g_body_buf, sizeof(g_body_buf));
        httpd_send_response(fd, method, target, 200, "OK", "application/json",
                            is_head ? NULL : g_body_buf, jlen);
        g_httpd.active_conns = 0;
        return;
    }

    /* Map "/" to "/index.html" */
    const char *rel = (strcmp(target, "/") == 0) ? "/index.html" : target;
    char full_path[192];
    int plen = snprintf(full_path, sizeof(full_path), "%s%s", g_httpd.docroot, rel);
    if (plen < 0 || (size_t)plen >= sizeof(full_path)) {
        static const char nf[] = "404 Not Found\n";
        httpd_send_response(fd, method, target, 404, "Not Found", "text/plain; charset=utf-8",
                            is_head ? NULL : nf, (uint32_t)(sizeof(nf) - 1u));
        g_httpd.active_conns = 0;
        return;
    }

    vfs_node_t *node = vfs_resolve_path(full_path);
    if (!node || (node->flags & VFS_DIRECTORY)) {
        static const char nf[] = "404 Not Found\n";
        httpd_send_response(fd, method, target, 404, "Not Found", "text/plain; charset=utf-8",
                            is_head ? NULL : nf, (uint32_t)(sizeof(nf) - 1u));
        g_httpd.active_conns = 0;
        return;
    }

    uint32_t fsize = (uint32_t)node->length;
    if (fsize > sizeof(g_body_buf)) fsize = (uint32_t)sizeof(g_body_buf);

    uint32_t got = 0;
    if (!is_head && fsize > 0) {
        while (got < fsize) {
            int r = vfs_read(node, got, fsize - got, g_body_buf + got);
            if (r <= 0) break;
            got += (uint32_t)r;
        }
    }

    httpd_send_response(fd, method, target, 200, "OK",
                        httpd_content_type(rel),
                        is_head ? NULL : g_body_buf,
                        is_head ? fsize : got);
    g_httpd.active_conns = 0;
}

void httpd_seed_www(void) {
    vfs_node_t *root = vfs_resolve_path("/");
    if (!root) return;

    vfs_node_t *var_dir = vfs_finddir(root, "var");
    if (!var_dir) {
        var_dir = ramfs_create_dir(root, "var");
    }
    if (!var_dir) return;

    vfs_node_t *www_dir = vfs_finddir(var_dir, "www");
    if (!www_dir) {
        www_dir = ramfs_create_dir(var_dir, "www");
    }
    if (!www_dir) return;

    if (vfs_finddir(www_dir, "index.html")) return;

    static const char index_html[] =
        "<!DOCTYPE html>\n"
        "<html lang=\"en\">\n"
        "<head>\n"
        "<meta charset=\"utf-8\">\n"
        "<title>MyOS Server</title>\n"
        "<style>\n"
        "body{margin:0;background:#0F1115;color:#E6E8EE;font-family:sans-serif;padding:40px;}\n"
        ".card{max-width:640px;margin:0 auto;background:#161920;border:1px solid #2A2F3A;border-radius:10px;padding:28px;}\n"
        ".hdr{display:flex;align-items:center;gap:14px;margin-bottom:18px;}\n"
        "h1{margin:0;font-size:22px;font-weight:600;}\n"
        "p{color:#9AA2B2;line-height:1.5;margin:8px 0;}\n"
        "a{color:#4C82D6;text-decoration:none;}\n"
        "pre{background:#1E222B;border:1px solid #2A2F3A;border-radius:6px;padding:12px;color:#E6E8EE;overflow:auto;}\n"
        ".badge{display:inline-block;background:#1E222B;border:1px solid #2A2F3A;border-radius:999px;padding:3px 10px;font-size:12px;color:#3AA67A;}\n"
        "</style>\n"
        "</head>\n"
        "<body>\n"
        "<div class=\"card\">\n"
        "<div class=\"hdr\">\n"
        "<svg width=\"32\" height=\"32\" viewBox=\"0 0 32 32\" xmlns=\"http://www.w3.org/2000/svg\">"
        "<rect width=\"32\" height=\"32\" rx=\"8\" fill=\"#4C82D6\"/>"
        "<path d=\"M8 22V10h3l5 7 5-7h3v12h-3v-7l-5 6.5L11 15v7H8z\" fill=\"#FFFFFF\"/>"
        "</svg>\n"
        "<div><h1>MyOS HTTP Server</h1><span class=\"badge\">ONLINE</span></div>\n"
        "</div>\n"
        "<p>Served directly from <code>/var/www/index.html</code> by the embedded MyOS HTTP daemon.</p>\n"
        "<p>Live telemetry endpoint: <a href=\"/api/status\">/api/status</a></p>\n"
        "<pre id=\"st\">Loading /api/status...</pre>\n"
        "</div>\n"
        "<script>\n"
        "fetch('/api/status').then(function(r){return r.text();}).then(function(t){"
        "document.getElementById('st').textContent=t;}).catch(function(){"
        "document.getElementById('st').textContent='Open /api/status for JSON telemetry.';});\n"
        "</script>\n"
        "</body>\n"
        "</html>\n";

    vfs_node_t *idx = ramfs_create_file(www_dir, "index.html");
    if (idx) {
        ramfs_write(idx, 0, (uint32_t)(sizeof(index_html) - 1u), index_html);
        kprintf("[HTTPD] Seeded /var/www/index.html (%u bytes)\n",
                (unsigned)(sizeof(index_html) - 1u));
    }
}

void httpd_init(void) {
    if (g_httpd_inited) return;
    g_httpd_inited = true;
    memset(&g_httpd, 0, sizeof(g_httpd));
    g_httpd.port = HTTPD_DEFAULT_PORT;
    strncpy(g_httpd.docroot, "/var/www", sizeof(g_httpd.docroot) - 1);
    g_listen_active = false;
    g_listen_fd = 0;
    kprintf("[HTTPD] Initialized (default port %u, docroot %s)\n",
            (unsigned)g_httpd.port, g_httpd.docroot);
}

int httpd_start(uint16_t port) {
    if (!g_httpd_inited) httpd_init();
    if (port == 0) port = g_httpd.port ? g_httpd.port : HTTPD_DEFAULT_PORT;

    if (g_httpd.running) {
        if (g_httpd.port == port) return 0;
        httpd_stop();
    }

    int fd = tcp_socket();
    if (fd < 0) {
        kprintf("[HTTPD] Failed to allocate TCP socket\n");
        return -1;
    }
    if (tcp_bind(fd, 0, htons(port)) < 0) {
        tcp_close(fd);
        kprintf("[HTTPD] Failed to bind port %u\n", (unsigned)port);
        return -1;
    }
    if (tcp_listen(fd, 4) < 0) {
        tcp_close(fd);
        kprintf("[HTTPD] Failed to listen on port %u\n", (unsigned)port);
        return -1;
    }

    g_listen_fd = fd;
    g_listen_active = true;
    g_httpd.port = port;
    g_httpd.running = 1;
    g_httpd.start_sec = timer_get_seconds();
    httpd_log("SYS", g_httpd.docroot, 200, 0);
    kprintf("[HTTPD] Listening on 0.0.0.0:%u (docroot %s)\n",
            (unsigned)port, g_httpd.docroot);
    return 0;
}

int httpd_stop(void) {
    if (!g_httpd_inited) httpd_init();
    if (g_listen_active) {
        tcp_close(g_listen_fd);
        g_listen_active = false;
        g_listen_fd = 0;
    }
    g_httpd.running = 0;
    g_httpd.active_conns = 0;
    kprintf("[HTTPD] Stopped\n");
    return 0;
}

int httpd_set_port(uint16_t port) {
    if (!g_httpd_inited) httpd_init();
    if (port == 0) return -1;
    bool was_running = (g_httpd.running != 0);
    g_httpd.port = port;
    if (was_running) {
        httpd_stop();
        return httpd_start(port);
    }
    return 0;
}

int httpd_set_docroot(const char *docroot) {
    if (!g_httpd_inited) httpd_init();
    if (!docroot || !httpd_is_safe_path(docroot)) return -1;
    size_t len = strlen(docroot);
    if (len == 0 || len >= sizeof(g_httpd.docroot)) return -1;
    strncpy(g_httpd.docroot, docroot, sizeof(g_httpd.docroot) - 1);
    g_httpd.docroot[sizeof(g_httpd.docroot) - 1] = '\0';
    return 0;
}

bool httpd_is_running(void) {
    return g_httpd.running != 0;
}

uint16_t httpd_get_port(void) {
    return g_httpd.port ? g_httpd.port : HTTPD_DEFAULT_PORT;
}

void httpd_get_status(httpd_status_t *out) {
    if (!out) return;
    if (!g_httpd_inited) httpd_init();
    memcpy(out, &g_httpd, sizeof(*out));
}

void httpd_poll(void) {
    /* Strictly non-blocking: net/tcp.c tcp_accept() only pops an already-queued
     * socket and returns -1 immediately when none is waiting. */
    if (!g_httpd.running || !g_listen_active) return;

    int client_fd = tcp_accept(g_listen_fd, NULL, NULL);
    if (client_fd < 3) return;

    httpd_handle_client(client_fd);
    tcp_close(client_fd);
}

int httpd_serve_local(const char *target, char *out, int cap, int *out_len) {
    if (!g_httpd_inited) httpd_init();
    if (!target || !out || cap <= 1) return -1;

    char clean[128];
    strncpy(clean, target[0] ? target : "/", sizeof(clean) - 1);
    clean[sizeof(clean) - 1] = '\0';
    char *q = strchr(clean, '?'); if (q) *q = '\0';
    char *h = strchr(clean, '#'); if (h) *h = '\0';
    if (!httpd_is_safe_path(clean)) return 400;

    if (strcmp(clean, "/api/status") == 0) {
        uint32_t jlen = httpd_build_status_json(out, (uint32_t)(cap - 1));
        out[jlen] = '\0';
        if (out_len) *out_len = (int)jlen;
        g_httpd.requests++;
        g_httpd.bytes_served += jlen;
        httpd_log("LOCAL", clean, 200, jlen);
        return 200;
    }

    const char *rel = (strcmp(clean, "/") == 0) ? "/index.html" : clean;
    char full_path[192];
    int plen = snprintf(full_path, sizeof(full_path), "%s%s",
                        g_httpd.docroot[0] ? g_httpd.docroot : "/var/www", rel);
    if (plen < 0 || (size_t)plen >= sizeof(full_path)) return 404;

    vfs_node_t *node = vfs_resolve_path(full_path);
    if (!node || (node->flags & VFS_DIRECTORY)) {
        static const char nf[] = "<html><body><h1>404 Not Found</h1><p>File not found in /var/www.</p></body></html>\n";
        uint32_t l = (uint32_t)(sizeof(nf) - 1u);
        if (l > (uint32_t)(cap - 1)) l = (uint32_t)(cap - 1);
        memcpy(out, nf, l);
        out[l] = '\0';
        if (out_len) *out_len = (int)l;
        g_httpd.requests++;
        g_httpd.errors_404++;
        g_httpd.bytes_served += l;
        httpd_log("LOCAL", clean, 404, l);
        return 404;
    }

    uint32_t fsize = (uint32_t)node->length;
    if (fsize > (uint32_t)(cap - 1)) fsize = (uint32_t)(cap - 1);
    uint32_t got = 0;
    while (got < fsize) {
        int r = vfs_read(node, got, fsize - got, (uint8_t *)out + got);
        if (r <= 0) break;
        got += (uint32_t)r;
    }
    out[got] = '\0';
    if (out_len) *out_len = (int)got;
    g_httpd.requests++;
    g_httpd.bytes_served += got;
    httpd_log("LOCAL", clean, 200, got);
    return 200;
}
