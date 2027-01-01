#ifndef MYOS_TLS_H
#define MYOS_TLS_H

#include "types.h"

/* WPA/PMK constants */
#define WPA_PMK_LEN 32
#define WPA_PTK_LEN 48
#define WPA_GTK_LEN 16

/* Minimal TLS/WPA2-PSK primitives (software only, no hardware acceleration).
 * Provides: SHA-256, PBKDF2-HMAC-SHA256, PMK/PTK derivation,
 * and a high‑level wpa_connect() helper.
 *–––––––––––––––––––––––––––––––––––––––––––––––––––––––––––– */

/* ------------------------------------------------------------------
 *  SHA-256 context
 * ------------------------------------------------------------------ */
typedef struct {
    uint32_t state[8];
    size_t bit_count;
    uint8_t buffer[64];
} tls_sha256_ctx;

/* ------------------------------------------------------------------
 *  WPA keys structure
 * ------------------------------------------------------------------ */
typedef struct {
    uint8_t pmk[WPA_PMK_LEN];
    uint8_t ptk[WPA_PTK_LEN];
    uint8_t rx_gtk[WPA_GTK_LEN];
    uint8_t tx_gtk[WPA_GTK_LEN];
} wpa_keys_t;

/* Initialise SHA‑256 context */
void tls_sha256_init(tls_sha256_ctx *ctx);

/* Update context with 'len' bytes from 'data' */
void tls_sha256_update(tls_sha256_ctx *ctx, const uint8_t *data, size_t len);

/* Finalise and retrieve the 32‑byte digest */
void tls_sha256_final(tls_sha256_ctx *ctx, uint8_t *digest);

/* ------------------------------------------------------------------
 *  PBKDF2‑HMAC‑SHA256
 *  password: zero‑terminated string (length password_len)
 *  salt:      length salt_len
 *  iterations: typically 4096
 *  dk_len:    desired key length (e.g. 32)
 * ------------------------------------------------------------------ */
void tls_pbkdf2_hmac_sha256(const uint8_t *password, size_t password_len,
                            const uint8_t *salt, size_t salt_len,
                            uint32_t iterations,
                            uint8_t *dk, size_t dk_len);

/* ------------------------------------------------------------------
 *  WPA‑PSK PMK derivation   (SSID + PSK → PMK)
 * ------------------------------------------------------------------ */
void wpaDerivePmk(const uint8_t *ssid, size_t ssid_len,
                  const uint8_t *psk, size_t psk_len,
                  uint8_t *pmk);

/* ------------------------------------------------------------------
 *  WPA‑PSK PTK derivation   (PMK + nonces + MACs → PTK)
 * ------------------------------------------------------------------ */
void wpaDerivePtk(const uint8_t *pmk, size_t pmk_len,
                  const uint8_t *addr_local, const uint8_t *addr_remote,
                  const uint8_t *nonce_local, const uint8_t *nonce_remote,
                  uint8_t *ptk);

/* ------------------------------------------------------------------
 *  wpa_handshake – derive PMK/PTK from supplied EAPOL data.
 *  Returns 0 on success, -1 on failure.
 * ------------------------------------------------------------------ */
int wpa_handshake(uint8_t type, const uint8_t *data, size_t datalen,
                  wpa_keys_t *keys);

/* ------------------------------------------------------------------
 *  wpa_connect – high‑level helper.
 *  Derives PMK/PTK and stores them in *keys.
 *  Returns 0 on success, negative on error.
 * ------------------------------------------------------------------ */
int wpa_connect(const char *ssid, const char *psk,
                const uint8_t *mac_local, size_t mac_local_len,
                const uint8_t *mac_remote, size_t mac_remote_len,
                const uint8_t *eapol_data[], size_t eapol_sizes[],
                int n_frames,
                int *out_fd);

/* ------------------------------------------------------------------
 *  Feature flag – TLS/WPA2 is active when this bit is set
 * ------------------------------------------------------------------ */
#define TLS_FEATURE_ACTIVE 0x01

#endif /* MYOS_TLS_H */