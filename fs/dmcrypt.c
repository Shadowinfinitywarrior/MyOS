#include "dmcrypt.h"
#include "../lib/crypto.h"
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
