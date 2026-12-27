#include "biometric_sc.h"
#include "../lib/sha256.h"
#include "../lib/crypto.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "driver.h"
#endif

static fp_template_t g_fp[FP_MAX_TEMPLATES];

void biometric_sc_init(void) {
    memset(g_fp, 0, sizeof(g_fp));
#ifndef MYOS_HOST_TEST
    driver_register("biometric_sc", "security", "ready", "Fingerprint Reader & Smart Card (CCID) Driver");
#endif
}

int fp_enroll(uint32_t uid, const uint8_t *sample, size_t len) {
    if (!sample || len == 0) return -1;
    for (int i = 0; i < FP_MAX_TEMPLATES; i++) {
        if (!g_fp[i].used) {
            g_fp[i].used = 1;
            g_fp[i].uid = uid;
            sha256(sample, len, g_fp[i].hash);
            return 0;
        }
    }
    return -1;
}

int fp_verify(uint32_t uid, const uint8_t *sample, size_t len) {
    if (!sample || len == 0) return -1;
    uint8_t h[32];
    sha256(sample, len, h);
    for (int i = 0; i < FP_MAX_TEMPLATES; i++) {
        if (g_fp[i].used && g_fp[i].uid == uid &&
            crypto_consttime_eq(g_fp[i].hash, h, 32)) {
            return 0;
        }
    }
    return -1;
}

int sc_parse_atr(const uint8_t *atr, size_t len, sc_atr_info_t *out) {
    if (!atr || len < 2 || !out) return -1;
    if (atr[0] != 0x3BU && atr[0] != 0x3FU) return -1;
    memset(out, 0, sizeof(*out));
    out->valid = 1;
    out->ts = atr[0];
    uint8_t t0 = atr[1];
    out->hist_len = t0 & 0x0FU;
    size_t idx = 2;
    uint8_t td = t0;
    for (int round = 0; round < 4 && idx < len; round++) {
        if (td & 0x10U) idx++;
        if (td & 0x20U) idx++;
        if (td & 0x40U) idx++;
        if (td & 0x80U) {
            if (idx >= len) break;
            td = atr[idx++];
            out->protocol = td & 0x0FU;
        } else {
            break;
        }
    }
    size_t avail = (idx < len) ? (len - idx) : 0;
    size_t copy_h = out->hist_len < avail ? out->hist_len : avail;
    if (copy_h > 16) copy_h = 16;
    if (copy_h > 0) memcpy(out->hist, atr + idx, copy_h);
    return 0;
}

int sc_build_apdu(uint8_t cla, uint8_t ins, uint8_t p1, uint8_t p2,
                  const uint8_t *data, uint8_t lc, uint8_t *out, size_t cap) {
    if (!out || cap < (size_t)(4 + (lc ? 1 + lc : 0))) return -1;
    out[0] = cla;
    out[1] = ins;
    out[2] = p1;
    out[3] = p2;
    if (lc > 0 && data) {
        out[4] = lc;
        memcpy(out + 5, data, lc);
        return 5 + lc;
    }
    return 4;
}
