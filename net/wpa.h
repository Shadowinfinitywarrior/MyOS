#ifndef WPA_H
#define WPA_H

#include "../include/types.h"

#define WPA_MODE_WPA2_PSK 2
#define WPA_MODE_WPA3_SAE 3

typedef enum {
    WPA_STATE_IDLE = 0,
    WPA_STATE_SAE_COMMIT,
    WPA_STATE_SAE_CONFIRM,
    WPA_STATE_4WAY_M1,
    WPA_STATE_4WAY_M2,
    WPA_STATE_4WAY_M3,
    WPA_STATE_CONNECTED
} wpa_state_t;

typedef struct wpa_supplicant {
    uint8_t     mode;
    wpa_state_t state;
    char        ssid[33];
    uint8_t     pmk[32];
    uint8_t     kck[16];
    uint8_t     kek[16];
    uint8_t     tk[16];
    uint8_t     gtk[16];
    uint8_t     anonce[32];
    uint8_t     snonce[32];
    uint8_t     ap_mac[6];
    uint8_t     sta_mac[6];
    uint64_t    replay_cnt;
} wpa_supplicant_t;

void wpa_init(wpa_supplicant_t *sup, uint8_t mode, const char *ssid,
              const uint8_t ap_mac[6], const uint8_t sta_mac[6]);
int  wpa_derive_pmk(wpa_supplicant_t *sup, const char *passphrase);
int  wpa3_sae_commit(wpa_supplicant_t *sup, const uint8_t peer_scalar[32], uint8_t out_confirm[32]);
int  wpa3_sae_confirm(wpa_supplicant_t *sup, const uint8_t peer_confirm[32]);
int  wpa_handshake_m1_to_m2(wpa_supplicant_t *sup, const uint8_t anonce[32],
                            uint64_t replay_cnt, uint8_t out_mic[16]);
int  wpa_handshake_m3_to_m4(wpa_supplicant_t *sup, const uint8_t mic[16],
                            const uint8_t gtk[16]);
int  wpa_verify_mic(const wpa_supplicant_t *sup, const uint8_t *eapol,
                    size_t len, const uint8_t mic[16]);

#endif
