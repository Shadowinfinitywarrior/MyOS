#ifndef WIFI_H
#define WIFI_H

#include "../include/types.h"

#define WIFI_FW_MAGIC      0x57464931U /* "WFI1" */
#define WIFI_MAX_BSS       16
#define WIFI_SEC_OPEN      0
#define WIFI_SEC_WPA2      1
#define WIFI_SEC_WPA3      2

typedef struct wifi_fw_header {
    uint32_t magic;
    uint32_t version;
    uint32_t payload_size;
    uint8_t  sha256[32];
} PACKED wifi_fw_header_t;

typedef struct wifi_bss {
    uint8_t  valid;
    char     ssid[33];
    uint8_t  bssid[6];
    uint8_t  channel;
    int8_t   rssi;
    uint8_t  security;
} wifi_bss_t;

typedef enum {
    WIFI_STATE_DOWN = 0,
    WIFI_STATE_FW_LOADED,
    WIFI_STATE_SCANNING,
    WIFI_STATE_ASSOCIATED
} wifi_state_t;

void         wifi_init(void);
int          wifi_load_firmware(const uint8_t *blob, size_t len);
int          wifi_add_scan_bss(const char *ssid, const uint8_t bssid[6],
                               uint8_t channel, int8_t rssi, uint8_t security);
int          wifi_connect_bss(const char *ssid);
void         wifi_disconnect(void);
wifi_state_t wifi_get_state(void);
int          wifi_bss_count(void);
const wifi_bss_t *wifi_get_bss(int idx);

#endif
