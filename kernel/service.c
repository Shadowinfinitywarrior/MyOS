#include "service.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "heap.h"
#include "timer.h"

static service_entry_t g_services[SERVICE_MAX_COUNT];
static int g_service_count = 0;

static service_entry_t *find_service(const char *name) {
    if (!name) return NULL;
    for (int i = 0; i < g_service_count; i++) {
        if (strcmp(g_services[i].name, name) == 0) {
            return &g_services[i];
        }
    }
    return NULL;
}

int service_register(const char *name, const char *description, const char *category,
                     service_restart_policy_t restart_policy, const char *deps) {
    if (!name || g_service_count >= SERVICE_MAX_COUNT) return -1;
    if (find_service(name) != NULL) return -1; /* already registered */

    service_entry_t *s = &g_services[g_service_count++];
    memset(s, 0, sizeof(*s));
    strncpy(s->name, name, SERVICE_NAME_MAX - 1);
    if (description) strncpy(s->description, description, SERVICE_DESC_MAX - 1);
    if (category) strncpy(s->category, category, sizeof(s->category) - 1);
    else strcpy(s->category, "system");
    if (deps) strncpy(s->dependencies, deps, SERVICE_DEPS_MAX - 1);
    
    s->state = SERVICE_STATE_RUNNING;
    s->restart_policy = restart_policy;
    s->enabled = true;
    s->last_start_time = timer_get_ticks();
    return 0;
}

void service_init(void) {
    g_service_count = 0;
    memset(g_services, 0, sizeof(g_services));

    /* Core system services */
    service_register("storage", "Storage & Persistent Filesystem Service", "system",
                     RESTART_ALWAYS, "none");
    service_register("device", "Device Discovery & HAL Manager", "system",
                     RESTART_ALWAYS, "none");
    service_register("network", "TCP/IP Networking Stack & Socket Daemon", "system",
                     RESTART_ALWAYS, "device");
    service_register("logger", "Central Diagnostic & Event Logger", "system",
                     RESTART_ALWAYS, "storage");
    service_register("power", "ACPI Power & Battery Management Daemon", "system",
                     RESTART_ON_FAILURE, "device");
    service_register("pkg", "Debian APT/DPKG Package Management Daemon", "system",
                     RESTART_ON_FAILURE, "storage");
    service_register("login", "User Session & Authentication Manager", "system",
                     RESTART_ALWAYS, "storage");

    /* Desktop services */
    service_register("compositor", "Desktop Compositor & Surface Blender", "desktop",
                     RESTART_ALWAYS, "device");
    service_register("window-manager", "Desktop Window Manager & Placement Engine", "desktop",
                     RESTART_ALWAYS, "compositor");
    service_register("shell", "Interactive Desktop Shell & Application Launcher", "desktop",
                     RESTART_ALWAYS, "window-manager");
    service_register("audio", "Audio Engine & Sound Studio Service", "desktop",
                     RESTART_ON_FAILURE, "device");
    service_register("settings", "System Configuration & Preferences Service", "desktop",
                     RESTART_ON_FAILURE, "storage");

    kprintf("[SERVICE] Initialized process supervision framework with %d registered services\n",
            g_service_count);
}

int service_start(const char *name) {
    service_entry_t *s = find_service(name);
    if (!s) return -1;
    if (s->state == SERVICE_STATE_RUNNING) return 0; /* already running */

    s->state = SERVICE_STATE_RUNNING;
    s->last_start_time = timer_get_ticks();
    kprintf("[SERVICE] Service '%s' started successfully\n", s->name);
    return 0;
}

int service_stop(const char *name) {
    service_entry_t *s = find_service(name);
    if (!s) return -1;
    if (s->state == SERVICE_STATE_STOPPED) return 0;

    s->state = SERVICE_STATE_STOPPED;
    kprintf("[SERVICE] Service '%s' stopped\n", s->name);
    return 0;
}

int service_restart(const char *name) {
    service_entry_t *s = find_service(name);
    if (!s) return -1;

    s->state = SERVICE_STATE_STOPPED;
    s->restart_count++;
    s->state = SERVICE_STATE_RUNNING;
    s->last_start_time = timer_get_ticks();
    kprintf("[SERVICE] Service '%s' restarted (restart #%u)\n", s->name, s->restart_count);
    return 0;
}

int service_status(const char *name, char *out, size_t max_len) {
    service_entry_t *s = find_service(name);
    if (!s || !out || max_len == 0) return -1;

    const char *st_str = "unknown";
    switch (s->state) {
        case SERVICE_STATE_RUNNING: st_str = "active (running)"; break;
        case SERVICE_STATE_STOPPED: st_str = "inactive (dead)"; break;
        case SERVICE_STATE_FAILED:  st_str = "failed (crashed)"; break;
    }

    snprintf(out, max_len,
             "* %s.service - %s\n"
             "   Loaded: loaded (%s; %s)\n"
             "   Active: %s\n"
             "   Category: %s\n"
             "   Dependencies: %s\n"
             "   Restart Policy: %s (restarts: %u, crashes: %u)\n",
             s->name, s->description,
             s->enabled ? "enabled" : "disabled",
             (s->restart_policy == RESTART_ALWAYS) ? "restart=always" :
             (s->restart_policy == RESTART_ON_FAILURE) ? "restart=on-failure" : "restart=no",
             st_str,
             s->category,
             s->dependencies,
             (s->restart_policy == RESTART_ALWAYS) ? "always" :
             (s->restart_policy == RESTART_ON_FAILURE) ? "on-failure" : "never",
             s->restart_count, s->crash_count);
    return 0;
}

int service_list(char *out, size_t max_len) {
    if (!out || max_len == 0) return -1;
    out[0] = '\0';

    char header[] = "UNIT                         LOAD   ACTIVE SUB     DESCRIPTION\n";
    if (strlen(header) < max_len) {
        strcat(out, header);
    }

    for (int i = 0; i < g_service_count; i++) {
        service_entry_t *s = &g_services[i];
        const char *sub = (s->state == SERVICE_STATE_RUNNING) ? "running" :
                          (s->state == SERVICE_STATE_FAILED)  ? "failed"  : "dead";
        const char *act = (s->state == SERVICE_STATE_RUNNING) ? "active  " :
                          (s->state == SERVICE_STATE_FAILED)  ? "failed  " : "inactive";

        char line[128];
        snprintf(line, sizeof(line), "%-28s loaded %s %-7s %s\n",
                 s->name, act, sub, s->description);

        if (strlen(out) + strlen(line) < max_len - 1) {
            strcat(out, line);
        }
    }
    return g_service_count;
}

void service_report_crash(const char *name) {
    service_entry_t *s = find_service(name);
    if (!s) return;

    s->crash_count++;
    kprintf("[SUPERVISOR] Detected failure in service '%s' (crashes: %u)\n",
            s->name, s->crash_count);

    if (s->restart_policy != RESTART_NEVER) {
        kprintf("[SUPERVISOR] Auto-restarting service '%s' per supervision policy...\n", s->name);
        service_restart(name);
    } else {
        s->state = SERVICE_STATE_FAILED;
    }
}

void service_supervise(void) {
    for (int i = 0; i < g_service_count; i++) {
        service_entry_t *s = &g_services[i];
        if (s->state == SERVICE_STATE_FAILED && s->restart_policy == RESTART_ALWAYS) {
            kprintf("[SUPERVISOR] Auto-recovering failed service '%s'\n", s->name);
            service_restart(s->name);
        }
    }
}

int service_count(void) {
    return g_service_count;
}

const service_entry_t *service_get(int index) {
    if (index >= 0 && index < g_service_count) {
        return &g_services[index];
    }
    return NULL;
}
