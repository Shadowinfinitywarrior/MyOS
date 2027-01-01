#include "server.h"
#include "storage.h"
#include "process.h"
#include "heap.h"
#include "timer.h"
#include "../fs/vfs.h"
#include "../net/httpd.h"
#include "../net/dhcp.h"
#include "../net/ip.h"
#include "../net/dns.h"
#include "../net/firewall.h"
#include "../lib/string.h"
#include "../lib/printf.h"

extern void arp_set_my_ip(uint32_t ip);

#define SERVER_DAEMON_MAX_ELF (512u * 1024u)
#define SERVER_SYNC_INTERVAL_SEC 2u
#define SERVER_DHCP_RETRY_SEC    15u

typedef struct {
    const char *name;
    const char *desc;
    uint8_t     is_httpd;
} server_svc_def_t;

static const server_svc_def_t g_svc_defs[] = {
    { "logd",     "System logging daemon",    0 },
    { "devmgr",   "Device manager daemon",    0 },
    { "mountd",   "Filesystem mount daemon",  0 },
    { "netmgr",   "Network manager daemon",   0 },
    { "audiosrv", "Audio subsystem server",   0 },
    { "powersrv", "Power management server",  0 },
    { "httpd",    "Embedded HTTP web server", 1 },
};

#define SERVER_BUILTIN_COUNT ((int)(sizeof(g_svc_defs) / sizeof(g_svc_defs[0])))

/* Static .bss state (zero-initialized). */
static server_service_info_t g_services[SERVER_MAX_SERVICES];
static int                   g_svc_count;
static server_config_t       g_cfg;
static bool                  g_server_inited;
static uint64_t              g_last_sync_sec;
static uint64_t              g_last_dhcp_retry_sec;

static void server_cfg_defaults(void) {
    memset(&g_cfg, 0, sizeof(g_cfg));
    g_cfg.server_mode = 0;
    g_cfg.httpd_enabled = 0;
    g_cfg.httpd_port = HTTPD_DEFAULT_PORT;
    strncpy(g_cfg.docroot, "/var/www", sizeof(g_cfg.docroot) - 1);
    g_cfg.auto_dhcp_retry = 1;
    g_cfg.fw_default_in = FW_ACCEPT;
}

static uint32_t server_find_pid_by_name(const char *name) {
    if (!name || !name[0]) return 0;
    int cap = process_table_capacity();
    for (int i = 0; i < cap; i++) {
        process_t *p = process_table_get(i);
        if (!p) continue;
        if (p->state == PROC_UNUSED || p->state == PROC_ZOMBIE || p->state == PROC_DEAD) {
            continue;
        }
        if (strcmp(p->name, name) == 0 && p->pid > 0) {
            return (uint32_t)p->pid;
        }
    }
    return 0;
}

static void server_sync_services(void) {
    for (int i = 0; i < g_svc_count; i++) {
        server_service_info_t *svc = &g_services[i];
        if (strcmp(svc->name, "httpd") == 0) {
            if (httpd_is_running()) {
                httpd_status_t st;
                httpd_get_status(&st);
                svc->state = SERVER_SVC_RUNNING;
                svc->port = st.port;
                svc->pid = 0;
                svc->start_sec = st.start_sec;
                svc->enabled = 1;
            } else {
                if (svc->state == SERVER_SVC_RUNNING) {
                    svc->state = SERVER_SVC_STOPPED;
                }
                svc->port = 0;
                svc->pid = 0;
            }
        } else {
            uint32_t pid = server_find_pid_by_name(svc->name);
            if (pid > 0) {
                if (svc->state != SERVER_SVC_RUNNING || svc->pid != pid) {
                    svc->start_sec = timer_get_seconds();
                }
                svc->state = SERVER_SVC_RUNNING;
                svc->pid = pid;
            } else {
                if (svc->state == SERVER_SVC_RUNNING) {
                    svc->state = SERVER_SVC_STOPPED;
                }
                svc->pid = 0;
            }
        }
    }
}

void server_load_settings(void) {
    server_cfg_defaults();
    uint8_t mode = 0;
    uint8_t httpd_en = 0;
    uint16_t port = HTTPD_DEFAULT_PORT;
    char docroot[64];
    uint8_t fw_in = FW_ACCEPT;
    memset(docroot, 0, sizeof(docroot));

    if (storage_load_server_config(&mode, &httpd_en, &port, docroot,
                                   (int)sizeof(docroot), &fw_in) == 0) {
        g_cfg.server_mode = mode ? 1 : 0;
        g_cfg.httpd_enabled = httpd_en ? 1 : 0;
        g_cfg.httpd_port = (port > 0) ? port : HTTPD_DEFAULT_PORT;
        g_cfg.fw_default_in = fw_in ? 1 : 0;
        if (docroot[0] == '/') {
            strncpy(g_cfg.docroot, docroot, sizeof(g_cfg.docroot) - 1);
            g_cfg.docroot[sizeof(g_cfg.docroot) - 1] = '\0';
        }
    }
}

void server_save_settings(void) {
    (void)storage_save_server_config(g_cfg.server_mode,
                                     g_cfg.httpd_enabled,
                                     g_cfg.httpd_port ? g_cfg.httpd_port : HTTPD_DEFAULT_PORT,
                                     g_cfg.docroot[0] ? g_cfg.docroot : "/var/www",
                                     g_cfg.fw_default_in);
}

void server_init(void) {
    if (g_server_inited) return;
    g_server_inited = true;

    memset(g_services, 0, sizeof(g_services));
    g_svc_count = 0;
    for (int i = 0; i < SERVER_BUILTIN_COUNT && i < SERVER_MAX_SERVICES; i++) {
        server_service_info_t *svc = &g_services[g_svc_count++];
        strncpy(svc->name, g_svc_defs[i].name, sizeof(svc->name) - 1);
        strncpy(svc->desc, g_svc_defs[i].desc, sizeof(svc->desc) - 1);
        svc->state = SERVER_SVC_STOPPED;
        svc->enabled = g_svc_defs[i].is_httpd ? 0 : 1;
        svc->port = 0;
        svc->pid = 0;
    }

    server_load_settings();
    g_last_sync_sec = timer_get_seconds();
    g_last_dhcp_retry_sec = g_last_sync_sec;

    fw_set_default(FW_DIR_IN, g_cfg.fw_default_in ? FW_ACCEPT : FW_DROP);

    (void)httpd_set_docroot(g_cfg.docroot);
    (void)httpd_set_port(g_cfg.httpd_port);
    if (g_cfg.httpd_enabled) {
        (void)httpd_start(g_cfg.httpd_port);
    }

    server_sync_services();
    kprintf("[SERVER] Service registry initialized (%d services)\n", g_svc_count);
}

bool server_is_mode(void) {
    return g_cfg.server_mode != 0;
}

void server_set_mode(bool on) {
    if (!g_server_inited) server_init();
    g_cfg.server_mode = on ? 1 : 0;
    server_save_settings();
    kprintf("[SERVER] Server Mode %s\n", on ? "ENABLED" : "DISABLED");
}

int server_service_count(void) {
    return g_svc_count;
}

int server_service_find(const char *name) {
    if (!name || !name[0]) return -1;
    for (int i = 0; i < g_svc_count; i++) {
        if (strcmp(g_services[i].name, name) == 0) return i;
    }
    return -1;
}

int server_service_get(int idx, server_service_info_t *out) {
    if (!out || idx < 0 || idx >= g_svc_count) return -1;
    memcpy(out, &g_services[idx], sizeof(*out));
    return 0;
}

int server_service_set_state(const char *name, uint8_t state, uint32_t pid, uint16_t port) {
    int idx = server_service_find(name);
    if (idx < 0) return -1;
    server_service_info_t *svc = &g_services[idx];
    svc->state = state;
    svc->pid = pid;
    svc->port = port;
    if (state == SERVER_SVC_RUNNING) {
        svc->start_sec = timer_get_seconds();
    }
    return 0;
}

static int server_spawn_daemon(const char *name, uint32_t *out_pid) {
    char path[64];
    snprintf(path, sizeof(path), "/sbin/%s", name);
    vfs_node_t *node = vfs_resolve_path(path);
    if (!node || (node->flags & VFS_DIRECTORY)) return -1;
    if (node->length == 0 || node->length > SERVER_DAEMON_MAX_ELF) return -1;

    uint32_t sz = (uint32_t)node->length;
    uint8_t *buf = (uint8_t *)kmalloc(sz);
    if (!buf) return -1;

    uint32_t got = 0;
    while (got < sz) {
        int r = vfs_read(node, got, sz - got, buf + got);
        if (r <= 0) break;
        got += (uint32_t)r;
    }

    if (got != sz) {
        kfree(buf);
        return -1;
    }

    process_t *proc = process_create_user(name, buf, (uint64_t)sz);
    kfree(buf);
    if (!proc) return -1;
    if (out_pid) *out_pid = (uint32_t)proc->pid;
    return 0;
}

int server_service_start(const char *name) {
    if (!g_server_inited) server_init();
    int idx = server_service_find(name);
    if (idx < 0) return -1;
    server_service_info_t *svc = &g_services[idx];

    if (strcmp(svc->name, "httpd") == 0) {
        uint16_t port = g_cfg.httpd_port ? g_cfg.httpd_port : HTTPD_DEFAULT_PORT;
        if (httpd_start(port) == 0) {
            svc->state = SERVER_SVC_RUNNING;
            svc->enabled = 1;
            svc->port = port;
            svc->pid = 0;
            svc->start_sec = timer_get_seconds();
            g_cfg.httpd_enabled = 1;
            server_save_settings();
            return 0;
        }
        svc->state = SERVER_SVC_ERROR;
        return -1;
    }

    uint32_t existing = server_find_pid_by_name(svc->name);
    if (existing > 0) {
        svc->state = SERVER_SVC_RUNNING;
        svc->pid = existing;
        svc->enabled = 1;
        return 0;
    }

    uint32_t new_pid = 0;
    if (server_spawn_daemon(svc->name, &new_pid) == 0) {
        svc->state = SERVER_SVC_RUNNING;
        svc->enabled = 1;
        svc->pid = new_pid;
        svc->start_sec = timer_get_seconds();
        kprintf("[SERVER] Started service %s (pid %u)\n", svc->name, (unsigned)new_pid);
        return 0;
    }

    svc->state = SERVER_SVC_ERROR;
    kprintf("[SERVER] Failed to start service %s\n", svc->name);
    return -1;
}

int server_service_stop(const char *name) {
    if (!g_server_inited) server_init();
    int idx = server_service_find(name);
    if (idx < 0) return -1;
    server_service_info_t *svc = &g_services[idx];

    if (strcmp(svc->name, "httpd") == 0) {
        (void)httpd_stop();
        svc->state = SERVER_SVC_STOPPED;
        svc->enabled = 0;
        svc->port = 0;
        svc->pid = 0;
        g_cfg.httpd_enabled = 0;
        server_save_settings();
        return 0;
    }

    uint32_t pid = server_find_pid_by_name(svc->name);
    if (pid > 1) {
        (void)process_kill((pid_t)pid, SIGTERM);
        kprintf("[SERVER] Stopped service %s (pid %u)\n", svc->name, (unsigned)pid);
    } else if (pid == 1) {
        /* Refuse to terminate PID 1 (init). */
        return -1;
    }
    svc->state = SERVER_SVC_STOPPED;
    svc->pid = 0;
    return 0;
}

int server_service_restart(const char *name) {
    if (!g_server_inited) server_init();
    int idx = server_service_find(name);
    if (idx < 0) return -1;
    (void)server_service_stop(name);
    int rc = server_service_start(name);
    g_services[idx].restarts++;
    return rc;
}

void server_get_config(server_config_t *out) {
    if (!out) return;
    if (!g_server_inited) server_init();
    memcpy(out, &g_cfg, sizeof(*out));
}

int server_set_config(const server_config_t *cfg) {
    if (!cfg) return -1;
    if (!g_server_inited) server_init();

    g_cfg.server_mode = cfg->server_mode ? 1 : 0;
    g_cfg.httpd_enabled = cfg->httpd_enabled ? 1 : 0;
    g_cfg.httpd_port = (cfg->httpd_port > 0) ? cfg->httpd_port : HTTPD_DEFAULT_PORT;
    g_cfg.auto_dhcp_retry = cfg->auto_dhcp_retry ? 1 : 0;
    g_cfg.fw_default_in = cfg->fw_default_in ? 1 : 0;

    if (cfg->docroot[0] == '/') {
        strncpy(g_cfg.docroot, cfg->docroot, sizeof(g_cfg.docroot) - 1);
        g_cfg.docroot[sizeof(g_cfg.docroot) - 1] = '\0';
    }

    fw_set_default(FW_DIR_IN, g_cfg.fw_default_in ? FW_ACCEPT : FW_DROP);
    (void)httpd_set_docroot(g_cfg.docroot);
    (void)httpd_set_port(g_cfg.httpd_port);

    if (g_cfg.httpd_enabled && !httpd_is_running()) {
        (void)httpd_start(g_cfg.httpd_port);
    } else if (!g_cfg.httpd_enabled && httpd_is_running()) {
        (void)httpd_stop();
    }

    server_sync_services();
    server_save_settings();
    return 0;
}

int server_list_listeners(server_listener_t *out, int max) {
    if (!out || max <= 0) return 0;
    int count = 0;

    if (httpd_is_running() && count < max) {
        server_listener_t *l = &out[count++];
        memset(l, 0, sizeof(*l));
        l->proto = 6;
        l->port = httpd_get_port();
        l->bind_ip = 0;
        strncpy(l->state, "LISTEN", sizeof(l->state) - 1);
        strncpy(l->service, "httpd", sizeof(l->service) - 1);
    }

    uint32_t ip = dhcp_get_ip();
    if (ip != 0 && count < max) {
        server_listener_t *l = &out[count++];
        memset(l, 0, sizeof(*l));
        l->proto = 17;
        l->port = DHCP_CLIENT_PORT;
        l->bind_ip = ip;
        strncpy(l->state, "BOUND", sizeof(l->state) - 1);
        strncpy(l->service, "dhcpc", sizeof(l->service) - 1);
    }

    return count;
}

void server_poll(void) {
    if (!g_server_inited) return;

    if (httpd_is_running()) {
        httpd_poll();
    }

    uint64_t now = timer_get_seconds();
    if (now >= g_last_sync_sec + SERVER_SYNC_INTERVAL_SEC) {
        g_last_sync_sec = now;
        server_sync_services();
    }

    /* Optional low-frequency DHCP retry only when Server Mode is enabled and
     * no IP address is currently leased (never fires when 10.0.2.15 is up). */
    if (g_cfg.server_mode && g_cfg.auto_dhcp_retry &&
        dhcp_get_ip() == 0 && ip_get_my_ip() == 0 &&
        now >= g_last_dhcp_retry_sec + SERVER_DHCP_RETRY_SEC) {
        g_last_dhcp_retry_sec = now;
        if (dhcp_discover() == 0) {
            uint32_t ip = dhcp_get_ip();
            ip_set_my_ip(ip);
            arp_set_my_ip(ip);
            dns_set_server(0x0A000203u);
            kprintf("[SERVER] DHCP auto-retry acquired %u.%u.%u.%u\n",
                    (unsigned)((ip >> 24) & 0xFFu),
                    (unsigned)((ip >> 16) & 0xFFu),
                    (unsigned)((ip >> 8) & 0xFFu),
                    (unsigned)(ip & 0xFFu));
        }
    }
}
