#ifndef MYOS_CRYPTO_H
#define MYOS_CRYPTO_H

#include "../include/types.h"
#include "sha256.h"

#define CHACHA20_KEY_SIZE   32U
#define CHACHA20_NONCE_SIZE 12U
#define CHACHA20_BLOCK_SIZE 64U

int crypto_consttime_eq(const void *a, const void *b, size_t len);

void hmac_sha256(const uint8_t *key, size_t key_len,
                 const uint8_t *data, size_t data_len,
                 uint8_t out[SHA256_DIGEST_SIZE]);

void pbkdf2_hmac_sha256(const uint8_t *pass, size_t pass_len,
                        const uint8_t *salt, size_t salt_len,
                        uint32_t iterations,
                        uint8_t *dk, size_t dk_len);

void chacha20_block(const uint8_t key[CHACHA20_KEY_SIZE],
                    uint32_t counter,
                    const uint8_t nonce[CHACHA20_NONCE_SIZE],
                    uint8_t out[CHACHA20_BLOCK_SIZE]);

void chacha20_xor(const uint8_t key[CHACHA20_KEY_SIZE],
                  uint32_t counter,
                  const uint8_t nonce[CHACHA20_NONCE_SIZE],
                  const uint8_t *in, uint8_t *out, size_t len);

void csprng_init(void);
void csprng_add_entropy(const void *data, size_t len);
void csprng_bytes(void *out, size_t len);

#endif
