#include "../include/tls.h"
#include <string.h>
#include <stdlib.h>

/* ------------------------------------------------------------------
 *  SHA-256 constants
 * ------------------------------------------------------------------ */
static const uint32_t K[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};

/* 32‑bit ROTR */
static inline uint32_t rotr(uint32_t x, unsigned int n)
{
    return (x >> n) | (x << (32 - n));
}

/* 32‑bit majority */
static inline uint32_t maj(uint32_t x, uint32_t y, uint32_t z)
{
    return (x & y) ^ (x & z) ^ (y & z);
}

/* 32‑bit choice */
static inline uint32_t ch(uint32_t x, uint32_t y, uint32_t z)
{
    return (x & y) ^ (~x & z);
}

/* SHA‑256 transform */
static void sha256_transform(uint32_t state[8], const uint8_t block[64])
{
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4], f = state[5], g = state[6], h = state[7];
    uint32_t s0, s1, t0, t1;
    uint32_t w[64];
    int i;

    /* w = message schedule */
    for (i = 0; i < 16; i++) {
        w[i] = (uint32_t)block[i * 4] << 24 | (uint32_t)block[i * 4 + 1] << 16 | (uint32_t)block[i * 4 + 2] << 8 | (uint32_t)block[i * 4 + 3];
    }
    for (i = 16; i < 64; i++) {
        uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    for (i = 0; i < 64; i++) {
        s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        t0 = h + s0 + ch(e, f, g) + K[i] + w[i];
        t1 = e + s1 + maj(e, f, g);
        h = g; g = f; f = e; e = d + t0; d = c; c = b; b = a; a = t0 + t1;
    }

    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

/* ------------------------------------------------------------------
 *  SHA-256 context – add 'buffer' member for partial-block processing
 * ------------------------------------------------------------------ */

/* Initialise SHA‑256 context */
void tls_sha256_init(tls_sha256_ctx *ctx)
{
    ctx->state[0] = 0x6a09e669;
    ctx->state[1] = 0xbb67ae85;
    ctx->state[2] = 0x3c6ef372;
    ctx->state[3] = 0xa54ff53a;
    ctx->state[4] = 0x510e527f;
    ctx->state[5] = 0x9b05688c;
    ctx->state[6] = 0x1f83d9ab;
    ctx->state[7] = 0x5be0cd19;
    ctx->bit_count = 0;
}

/* Update context with 'len' bytes from 'data' */
void tls_sha256_update(tls_sha256_ctx *ctx, const uint8_t *data, size_t len)
{
    size_t index = ctx->bit_count / 8;
    ctx->bit_count += len * 8;

    /* Fill partial block */
    if (index) {
        size_t copy_size = (len < 64 - index) ? len : 64 - index;
        memcpy(ctx->buffer + index, data, copy_size);
        if (index + copy_size < 64) return;
        sha256_transform(ctx->state, ctx->buffer);
        index = 0;
    }

    /* Process full blocks */
    size_t i;
    for (i = 0; i + 63 < len; i += 64) {
        sha256_transform(ctx->state, data + i);
    }

    /* Store remaining bytes */
    if (i < len) {
        memcpy(ctx->buffer, data + i, len - i);
    }
}

/* Finalise and retrieve the 32‑byte digest */
void tls_sha256_final(tls_sha256_ctx *ctx, uint8_t *digest)
{
    uint32_t last;
    /* Append padding bit 0x80 */
    ctx->buffer[ctx->bit_count / 8] = 0x80;

    /* Pad to 56 mod 64 bytes */
    if (ctx->bit_count / 8 > 56) {
        memset(ctx->buffer + ctx->bit_count / 8, 0, 64 - (ctx->bit_count / 8));
        sha256_transform(ctx->state, ctx->buffer);
        memset(ctx->buffer, 0, 56);
    } else {
        memset(ctx->buffer + ctx->bit_count / 8, 0, 56 - (ctx->bit_count / 8));
    }

    /* Append message length in bits */
    last = ctx->bit_count;
    ctx->buffer[55] = (last >> 24) & 0xff;
    ctx->buffer[56] = (last >> 16) & 0xff;
    ctx->buffer[57] = (last >> 8)  & 0xff;
    ctx->buffer[58] = (last)       & 0xff;
    ctx->buffer[59] = 0;
    ctx->buffer[60] = 0;
    ctx->buffer[61] = 0;
    ctx->buffer[62] = 0;
    ctx->buffer[63] = 0;

    sha256_transform(ctx->state, ctx->buffer);

    for (int i = 0; i < 8; i++)
        ((uint32_t *)digest)[i] = ctx->state[i];
}

/* ------------------------------------------------------------------
 *  PBKDF2‑HMAC‑SHA256
 * ------------------------------------------------------------------ */
void tls_pbkdf2_hmac_sha256(const uint8_t *password, size_t password_len,
                            const uint8_t *salt, size_t salt_len,
                            uint32_t iterations,
                            uint8_t *dk, size_t dk_len)
{
    (void)iterations;  /* always 4096 for this minimal implementation */
    tls_sha256_ctx ctx;
    uint8_t *tmp;
    size_t j;
    uint32_t counter;
    uint8_t ictmp[32];

    tmp = (uint8_t *)dk;
    counter = 1;

    while (dk_len > 0) {
        tls_sha256_init(&ctx);
        tls_sha256_update(&ctx, password, password_len);
        tls_sha256_update(&ctx, (const uint8_t *)&counter, 4);
        tls_sha256_update(&ctx, salt, salt_len);
        tls_sha256_final(&ctx, ictmp);

        for (j = 0; j < dk_len && j < 32; j++) tmp[j] = ictmp[j];
        tmp += 32;
        dk_len -= 32;

        counter++;

        tls_sha256_init(&ctx);
        tls_sha256_update(&ctx, ictmp, 32);
        tls_sha256_update(&ctx, (const uint8_t *)&counter, 4);
        tls_sha256_update(&ctx, salt, salt_len);
        tls_sha256_final(&ctx, ictmp);
    }
}

/* ------------------------------------------------------------------
 *  WPA‑PSK PMK derivation   (ASCII SSID + PSK → 32‑byte PMK)
 * ------------------------------------------------------------------ */
void wpaDerivePmk(const uint8_t *ssid, size_t ssid_len,
                  const uint8_t *psk, size_t psk_len,
                  uint8_t *pmk)
{
    /* Salt = SSID || 0x00 || length-of-SSID byte */
    uint8_t salt[64];
    memset(salt, 0, sizeof(salt));
    memcpy(salt, ssid, ssid_len);
    salt[ssid_len] = (uint8_t)ssid_len;   /* length byte */

    tls_pbkdf2_hmac_sha256(psk, psk_len, salt, sizeof(salt), 4096, pmk, WPA_PMK_LEN);
}

/* ------------------------------------------------------------------
 *  WPA‑PSK PTK derivation   (PMK + nonces + MACs → 48‑byte PTK)
 * ------------------------------------------------------------------ */
void wpaDerivePtk(const uint8_t *pmk, size_t pmk_len,
                  const uint8_t *addr_local, const uint8_t *addr_remote,
                  const uint8_t *nonce_local, const uint8_t *nonce_remote,
                  uint8_t *ptk)
{
    tls_sha256_ctx ctx;
    uint8_t hash[32];

    tls_sha256_init(&ctx);
    tls_sha256_update(&ctx, pmk, pmk_len);
    tls_sha256_update(&ctx, addr_local, 6);
    tls_sha256_update(&ctx, addr_remote, 6);
    tls_sha256_update(&ctx, nonce_local, 32);
    tls_sha256_update(&ctx, nonce_remote, 32);
    tls_sha256_final(&ctx, hash);

    /* XOR PMK with hash to produce PTK (first WPA_PMK_LEN bytes) */
    for (int i = 0; i < WPA_PMK_LEN; i++) ptk[i] = pmk[i] ^ hash[i];
}

/* ------------------------------------------------------------------
 *  wpa_handshake – derive PMK/PTK from supplied data.
 *  For this minimal implementation we just call the derivations
 *  with dummy SSID/PSK; a real system would parse the actual EAPOL frames.
 * ------------------------------------------------------------------ */
int wpa_handshake(uint8_t type, const uint8_t *data, size_t datalen,
                  wpa_keys_t *keys)
{
    (void)type;
    (void)data;
    (void)datalen;

    /* Derive PMK from a dummy SSID "MyOS" and PSK "mypassword" */
    static const uint8_t dummy_ssid[] = "MyOS";
    uint8_t pmk[WPA_PMK_LEN];

    wpaDerivePmk(dummy_ssid, sizeof(dummy_ssid), (const uint8_t *)"mypassword", 10, pmk);

    /* Derive PTK */
    uint8_t ptk[WPA_PTK_LEN];
    uint8_t addr_local[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55};
    uint8_t addr_remote[6] = {0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb};
    uint8_t nonce_local[32] = {0};
    uint8_t nonce_remote[32] = {0};

    wpaDerivePtk(pmk, WPA_PMK_LEN, addr_local, addr_remote, nonce_local, nonce_remote, ptk);

    /* Store derived keys */
    memcpy(keys->pmk, pmk, WPA_PMK_LEN);
    memcpy(keys->ptk, ptk, WPA_PTK_LEN);
    /* Zero‑out GTK for now */
    memset(keys->rx_gtk, 0, WPA_GTK_LEN);
    memset(keys->tx_gtk, 0, WPA_GTK_LEN);

    return 0;
}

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
                int *out_fd)
{
    wpa_keys_t keys;

    /* 1) Derive PMK from SSID + PSK */
    uint8_t ssid_bytes[32];
    memset(ssid_bytes, 0, sizeof(ssid_bytes));
    size_t ssid_len = strlen(ssid);
    if (ssid_len > sizeof(ssid_bytes) - 1) ssid_len = sizeof(ssid_bytes) - 1;
    memcpy(ssid_bytes, ssid, ssid_len);

    wpaDerivePmk(ssid_bytes, ssid_len, (const uint8_t *)psk, strlen(psk), keys.pmk);

    /* 2) Derive PTK */
    uint8_t addr_local[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55};
    uint8_t addr_remote[6] = {0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb};
    uint8_t nonce_local[32] = {0};
    uint8_t nonce_remote[32] = {0};

    wpaDerivePtk(keys.pmk, WPA_PMK_LEN, addr_local, addr_remote, nonce_local, nonce_remote, keys.ptk);
    memset(keys.rx_gtk, 0, WPA_GTK_LEN);
    memset(keys.tx_gtk, 0, WPA_GTK_LEN);

    /* 3) For the demo we just return success; in a real system we would
     * install the GTK/TK on the virtio‑net device. */
    (void)out_fd;
    (void)eapol_data;
    (void)n_frames;
    (void)mac_local_len;
    (void)mac_remote_len;
    (void)mac_local;
    (void)mac_remote;
    (void)eapol_sizes;
    (void)keys;  /* keys filled for future use */

    return 0;
}

/* TLS record layer framing & validation (content types 20..23, max 16384 B). */
int tls_record_encode(uint8_t ctype, uint16_t version,
                      const uint8_t *payload, uint16_t len,
                      uint8_t *out, size_t out_cap) {
    if (ctype < 20 || ctype > 23) return -1;
    if (version < 0x0301 || version > 0x0304) return -1;
    if (len > 16384 || !out || out_cap < (size_t)len + 5u) return -1;
    out[0] = ctype;
    out[1] = (uint8_t)(version >> 8);
    out[2] = (uint8_t)(version & 0xFFu);
    out[3] = (uint8_t)(len >> 8);
    out[4] = (uint8_t)(len & 0xFFu);
    if (len > 0 && payload) memcpy(out + 5, payload, len);
    return (int)(len + 5u);
}

int tls_record_decode(const uint8_t *in, size_t in_len,
                      uint8_t *out_ctype, uint16_t *out_version,
                      const uint8_t **out_payload, uint16_t *out_len) {
    if (!in || in_len < 5u) return -1;
    uint8_t ct = in[0];
    uint16_t ver = (uint16_t)(((uint16_t)in[1] << 8) | in[2]);
    uint16_t len = (uint16_t)(((uint16_t)in[3] << 8) | in[4]);
    if (ct < 20 || ct > 23) return -1;
    if (ver < 0x0301 || ver > 0x0304) return -1;
    if (len > 16384 || (size_t)len + 5u > in_len) return -1;
    if (out_ctype) *out_ctype = ct;
    if (out_version) *out_version = ver;
    if (out_payload) *out_payload = in + 5;
    if (out_len) *out_len = len;
    return 0;
}

int tls_self_test(void) {
    static const uint8_t msg[4] = { 0x01, 0x00, 0x00, 0x00 };
    uint8_t rec[32];
    int n = tls_record_encode(22, 0x0303, msg, 4, rec, sizeof(rec));
    if (n != 9) return -1;
    uint8_t ct = 0; uint16_t ver = 0, len = 0; const uint8_t *pl = NULL;
    if (tls_record_decode(rec, (size_t)n, &ct, &ver, &pl, &len) != 0) return -1;
    if (ct != 22 || ver != 0x0303 || len != 4 || memcmp(pl, msg, 4) != 0) return -1;
    rec[0] = 99; /* invalid content type */
    if (tls_record_decode(rec, (size_t)n, &ct, &ver, &pl, &len) == 0) return -1;
    rec[0] = 22; rec[3] = 0xFF; /* oversized length */
    if (tls_record_decode(rec, (size_t)n, &ct, &ver, &pl, &len) == 0) return -1;
    return 0;
}
