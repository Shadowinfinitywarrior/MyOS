#include "wifi.h"
#include "../lib/sha256.h"
#include "../lib/crypto.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "pci.h"
#include "driver.h"
#include "../lib/printf.h"
#endif

static wifi_state_t g_wifi_state = WIFI_STATE_DOWN;
static wifi_bss_t   g_bss[WIFI_MAX_BSS];
static int          g_bss_count = 0;
static int          g_assoc_idx = -1;
static uint32_t     g_fw_version = 0;

void wifi_init(void) {
    memset(g_bss, 0, sizeof(g_bss));
    g_bss_count = 0;
    g_assoc_idx = -1;
    g_wifi_state = WIFI_STATE_DOWN;
    g_fw_version = 0;
#ifndef MYOS_HOST_TEST
    pci_device_t dev;
    if (pci_find_by_class(0x02, 0x80, &dev)) {
        pci_enable_bus_master(dev.loc.bus, dev.loc.slot, dev.loc.func);
        kprintf("[WIFI] PCIe wireless adapter %04x:%04x detected\n", dev.vendor, dev.device);
        driver_register("wifi", "net", "standby", "802.11 Wi-Fi & Firmware Loader");
    } else {
        driver_register("wifi", "net", "none", "802.11 Wi-Fi adapter not attached");
    }
#endif
}

int wifi_load_firmware(const uint8_t *blob, size_t len) {
    if (!blob || len < sizeof(wifi_fw_header_t)) return -1;
    const wifi_fw_header_t *hdr = (const wifi_fw_header_t *)blob;
    if (hdr->magic != WIFI_FW_MAGIC) return -1;
    if (hdr->payload_size == 0 || sizeof(wifi_fw_header_t) + hdr->payload_size > len) return -1;

    uint8_t digest[SHA256_DIGEST_SIZE];
    sha256(blob + sizeof(wifi_fw_header_t), hdr->payload_size, digest);
    if (!crypto_consttime_eq(digest, hdr->sha256, SHA256_DIGEST_SIZE)) return -1;

    g_fw_version = hdr->version;
    g_wifi_state = WIFI_STATE_FW_LOADED;
    return 0;
}

int wifi_add_scan_bss(const char *ssid, const uint8_t bssid[6],
                      uint8_t channel, int8_t rssi, uint8_t security) {
    if (!ssid || !bssid || g_bss_count >= WIFI_MAX_BSS) return -1;
    wifi_bss_t *b = &g_bss[g_bss_count++];
    memset(b, 0, sizeof(*b));
    b->valid = 1;
    strncpy(b->ssid, ssid, 32);
    memcpy(b->bssid, bssid, 6);
    b->channel = channel;
    b->rssi = rssi;
    b->security = security;
    return g_bss_count - 1;
}

int wifi_connect_bss(const char *ssid) {
    if (!ssid || g_wifi_state == WIFI_STATE_DOWN) return -1;
    for (int i = 0; i < g_bss_count; i++) {
        if (g_bss[i].valid && strcmp(g_bss[i].ssid, ssid) == 0) {
            g_assoc_idx = i;
            g_wifi_state = WIFI_STATE_ASSOCIATED;
            return 0;
        }
    }
    return -1;
}

void wifi_disconnect(void) {
    g_assoc_idx = -1;
    if (g_wifi_state == WIFI_STATE_ASSOCIATED) {
        g_wifi_state = WIFI_STATE_FW_LOADED;
    }
}

wifi_state_t wifi_get_state(void) { return g_wifi_state; }
int wifi_bss_count(void) { return g_bss_count; }
const wifi_bss_t *wifi_get_bss(int idx) {
    if (idx < 0 || idx >= g_bss_count) return NULL;
    return &g_bss[idx];
}
