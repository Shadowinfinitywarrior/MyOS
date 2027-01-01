#include "dmcrypt.h"
#include "../lib/crypto.h"
#include "../lib/sha256.h"
#include "../lib/string.h"

static void dmcrypt_sector_nonce(uint64_t lba, uint8_t nonce[CHACHA20_NONCE_SIZE]) {
    memset(nonce, 0, CHACHA20_NONCE_SIZE);
    for (int i = 0; i < 8; i++) {
        nonce[i] = (uint8_t)((lba >> (i * 8)) & 0xFFU);
    }
}

int dmcrypt_read(block_device_t *dev, uint64_t lba, uint32_t count, void *buf) {
    if (!dev || !dev->priv || !buf || count == 0) return -1;
    dmcrypt_dev_t *ctx = (dmcrypt_dev_t *)dev->priv;
    if (!ctx->backing || !ctx->backing->read) return -1;
    if (ctx->backing->read(ctx->backing, lba, count, buf) != 0) return -1;

    uint32_t sec_sz = ctx->backing->sector_size ? ctx->backing->sector_size : 512U;
    uint8_t *p = (uint8_t *)buf;
    for (uint32_t i = 0; i < count; i++) {
        uint8_t nonce[CHACHA20_NONCE_SIZE];
        dmcrypt_sector_nonce(lba + i, nonce);
        chacha20_xor(ctx->key, 0, nonce, p + (size_t)i * sec_sz,
                     p + (size_t)i * sec_sz, sec_sz);
    }
    return 0;
}

int dmcrypt_write(block_device_t *dev, uint64_t lba, uint32_t count, const void *buf) {
    if (!dev || !dev->priv || !buf || count == 0) return -1;
    dmcrypt_dev_t *ctx = (dmcrypt_dev_t *)dev->priv;
    if (!ctx->backing || !ctx->backing->write) return -1;

    uint32_t sec_sz = ctx->backing->sector_size ? ctx->backing->sector_size : 512U;
    if (sec_sz > 4096U) return -1;
    uint8_t enc_sec[4096];
    const uint8_t *p = (const uint8_t *)buf;
    for (uint32_t i = 0; i < count; i++) {
        uint8_t nonce[CHACHA20_NONCE_SIZE];
        dmcrypt_sector_nonce(lba + i, nonce);
        chacha20_xor(ctx->key, 0, nonce, p + (size_t)i * sec_sz, enc_sec, sec_sz);
        if (ctx->backing->write(ctx->backing, lba + i, 1, enc_sec) != 0) {
            memset(enc_sec, 0, sec_sz);
            return -1;
        }
    }
    memset(enc_sec, 0, sec_sz);
    return 0;
}

int dmcrypt_init_dev(dmcrypt_dev_t *ctx, block_device_t *backing, const uint8_t key[32]) {
    if (!ctx || !backing || !key) return -1;
    memset(ctx, 0, sizeof(*ctx));
    ctx->backing = backing;
    memcpy(ctx->key, key, 32);
    ctx->virt = *backing;
    strncpy(ctx->virt.name, "dmcrypt0", sizeof(ctx->virt.name) - 1);
    ctx->virt.priv = ctx;
    ctx->virt.read = dmcrypt_read;
    ctx->virt.write = dmcrypt_write;
    return 0;
}

int dmcrypt_derive_key(const char *passphrase, const uint8_t *salt, size_t salt_len,
                       uint32_t rounds, uint8_t out_key[32]) {
    if (!passphrase || !out_key) return -1;
    if (rounds == 0) rounds = 1024;
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    if (salt && salt_len > 0) sha256_update(&ctx, salt, salt_len);
    sha256_update(&ctx, (const uint8_t *)passphrase, strlen(passphrase));
    sha256_final(&ctx, out_key);
    for (uint32_t r = 1; r < rounds; r++) {
        sha256_init(&ctx);
        sha256_update(&ctx, out_key, 32);
        sha256_update(&ctx, (const uint8_t *)&r, sizeof(r));
        sha256_final(&ctx, out_key);
    }
    return 0;
}

int dmcrypt_self_test(void) {
    static const uint8_t salt[8] = { 'M', 'y', 'O', 'S', 'S', 'a', 'l', 't' };
    uint8_t k1[32], k2[32], nonce[CHACHA20_NONCE_SIZE];
    dmcrypt_derive_key("correct-pass", salt, sizeof(salt), 64, k1);
    dmcrypt_derive_key("wrong-pass",   salt, sizeof(salt), 64, k2);
    dmcrypt_sector_nonce(42, nonce);

    uint8_t plain[64], ct[64], pt[64], bad[64];
    for (int i = 0; i < 64; i++) plain[i] = (uint8_t)(i ^ 0x5Au);
    chacha20_xor(k1, 0, nonce, plain, ct, sizeof(plain));
    chacha20_xor(k1, 0, nonce, ct, pt, sizeof(plain));
    chacha20_xor(k2, 0, nonce, ct, bad, sizeof(plain));

    if (memcmp(plain, pt, sizeof(plain)) != 0) return -1;
    if (memcmp(plain, ct, sizeof(plain)) == 0) return -1;
    if (memcmp(plain, bad, sizeof(plain)) == 0) return -1;
    return 0;
}
