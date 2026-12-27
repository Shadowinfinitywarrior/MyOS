#include "proxy.h"
#include "../lib/string.h"

static proxy_config_t g_proxy;

void proxy_init(void) {
    memset(&g_proxy, 0, sizeof(g_proxy));
}

int proxy_set(uint8_t enabled, const char *host, uint16_t port) {
    g_proxy.enabled = enabled ? 1 : 0;
    g_proxy.port = port;
    if (host) {
        strncpy(g_proxy.host, host, sizeof(g_proxy.host) - 1);
        g_proxy.host[sizeof(g_proxy.host) - 1] = '\0';
    } else {
        g_proxy.host[0] = '\0';
    }
    return 0;
}

void proxy_get(proxy_config_t *out) {
    if (out) *out = g_proxy;
}
