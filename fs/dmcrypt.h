#ifndef MYOS_DMCRYPT_H
#define MYOS_DMCRYPT_H

#include "../include/types.h"
#include "../include/blkdev.h"

typedef struct {
    block_device_t *backing;
    uint8_t key[32];
    block_device_t virt;
} dmcrypt_dev_t;

int dmcrypt_init_dev(dmcrypt_dev_t *ctx, block_device_t *backing, const uint8_t key[32]);
int dmcrypt_read(block_device_t *dev, uint64_t lba, uint32_t count, void *buf);
int dmcrypt_write(block_device_t *dev, uint64_t lba, uint32_t count, const void *buf);

#endif
