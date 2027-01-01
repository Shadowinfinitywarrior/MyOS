#ifndef MYOS_SHA256_H
#define MYOS_SHA256_H

#include "../include/types.h"

#define SHA256_DIGEST_SIZE 32

typedef struct sha256_ctx {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t  data[64];
    size_t   datalen;
} sha256_ctx_t;

void sha256_init(sha256_ctx_t *ctx);
void sha256_update(sha256_ctx_t *ctx, const void *data, size_t len);
void sha256_final(sha256_ctx_t *ctx, uint8_t hash[SHA256_DIGEST_SIZE]);
void sha256(const void *data, size_t len, uint8_t hash[SHA256_DIGEST_SIZE]);

#endif
