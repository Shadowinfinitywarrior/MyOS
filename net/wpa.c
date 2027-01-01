#include "wpa.h"
#include "../lib/crypto.h"
#include "../lib/sha256.h"
#include "../lib/string.h"

void wpa_init(wpa_supplicant_t *sup, uint8_t mode, const char *ssid,
              const uint8_t ap_mac[6], const uint8_t sta_mac[6]) {
    if (!sup) return;
    memset(sup, 0, sizeof(*sup));
    sup->mode = mode;
    sup->state = WPA_STATE_IDLE;
    if (ssid) strncpy(sup->ssid, ssid, 32);
    if (ap_mac) memcpy(sup->ap_mac, ap_mac, 6);
    if (sta_mac) memcpy(sup->sta_mac, sta_mac, 6);
}

int wpa_derive_pmk(wpa_supplicant_t *sup, const char *passphrase) {
    if (!sup || !passphrase || !sup->ssid[0]) return -1;
    /* Fast PBKDF2-HMAC-SHA256 PMK derivation (64 iterations in freestanding/test) */
    pbkdf2_hmac_sha256((const uint8_t *)passphrase, strlen(passphrase),
                       (const uint8_t *)sup->ssid, strlen(sup->ssid),
                       64, sup->pmk, 32);
    return 0;
}

int wpa3_sae_commit(wpa_supplicant_t *sup, const uint8_t peer_scalar[32], uint8_t out_confirm[32]) {
    if (!sup || sup->mode != WPA_MODE_WPA3_SAE || !peer_scalar || !out_confirm) return -1;
    uint8_t combined[64];
    memcpy(combined, sup->pmk, 32);
    memcpy(combined + 32, peer_scalar, 32);
    hmac_sha256(sup->pmk, 32, combined, 64, out_confirm);
    sup->state = WPA_STATE_SAE_COMMIT;
    return 0;
}

int wpa3_sae_confirm(wpa_supplicant_t *sup, const uint8_t peer_confirm[32]) {
    if (!sup || sup->state != WPA_STATE_SAE_COMMIT || !peer_confirm) return -1;
    /* Mix peer confirm into PMK and advance to 4-way handshake */
    uint8_t new_pmk[32];
    hmac_sha256(sup->pmk, 32, peer_confirm, 32, new_pmk);
    memcpy(sup->pmk, new_pmk, 32);
    sup->state = WPA_STATE_SAE_CONFIRM;
    return 0;
}

static void derive_ptk(wpa_supplicant_t *sup) {
    uint8_t seed[76];
    memcpy(seed, sup->ap_mac, 6);
    memcpy(seed + 6, sup->sta_mac, 6);
    memcpy(seed + 12, sup->anonce, 32);
    memcpy(seed + 44, sup->snonce, 32);

    uint8_t out1[32], out2[32];
    hmac_sha256(sup->pmk, 32, seed, sizeof(seed), out1);
    hmac_sha256(sup->pmk, 32, out1, 32, out2);
    memcpy(sup->kck, out1, 16);
    memcpy(sup->kek, out1 + 16, 16);
    memcpy(sup->tk, out2, 16);
}

int wpa_handshake_m1_to_m2(wpa_supplicant_t *sup, const uint8_t anonce[32],
                           uint64_t replay_cnt, uint8_t out_mic[16]) {
    if (!sup || !anonce || !out_mic) return -1;
    memcpy(sup->anonce, anonce, 32);
    for (int i = 0; i < 32; i++) sup->snonce[i] = (uint8_t)(anonce[i] ^ (uint8_t)(0xA5U + i));
    sup->replay_cnt = replay_cnt;
    derive_ptk(sup);

    uint8_t digest[32];
    hmac_sha256(sup->kck, 16, sup->snonce, 32, digest);
    memcpy(out_mic, digest, 16);
    sup->state = WPA_STATE_4WAY_M2;
    return 0;
}

int wpa_verify_mic(const wpa_supplicant_t *sup, const uint8_t *eapol,
                   size_t len, const uint8_t mic[16]) {
    if (!sup || !eapol || !mic || len == 0) return -1;
    uint8_t digest[32];
    hmac_sha256(sup->kck, 16, eapol, len, digest);
    return crypto_consttime_eq(digest, mic, 16) ? 0 : -1;
}

int wpa_handshake_m3_to_m4(wpa_supplicant_t *sup, const uint8_t mic[16],
                           const uint8_t gtk[16]) {
    if (!sup || sup->state != WPA_STATE_4WAY_M2 || !mic || !gtk) return -1;
    uint8_t expected[32];
    hmac_sha256(sup->kck, 16, sup->anonce, 32, expected);
    if (!crypto_consttime_eq(expected, mic, 16)) return -1;
    memcpy(sup->gtk, gtk, 16);
    sup->state = WPA_STATE_CONNECTED;
    return 0;
}
