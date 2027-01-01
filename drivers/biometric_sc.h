#ifndef BIOMETRIC_SC_H
#define BIOMETRIC_SC_H

#include "../include/types.h"

#define FP_MAX_TEMPLATES 8

typedef struct fp_template {
    uint8_t  used;
    uint32_t uid;
    uint8_t  hash[32];
} fp_template_t;

typedef struct sc_atr_info {
    uint8_t valid;
    uint8_t ts;
    uint8_t protocol; /* 0 = T=0, 1 = T=1 */
    uint8_t hist_len;
    uint8_t hist[16];
} sc_atr_info_t;

void biometric_sc_init(void);
int  fp_enroll(uint32_t uid, const uint8_t *sample, size_t len);
int  fp_verify(uint32_t uid, const uint8_t *sample, size_t len);
int  sc_parse_atr(const uint8_t *atr, size_t len, sc_atr_info_t *out);
int  sc_build_apdu(uint8_t cla, uint8_t ins, uint8_t p1, uint8_t p2,
                   const uint8_t *data, uint8_t lc, uint8_t *out, size_t cap);

#endif
