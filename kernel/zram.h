#ifndef MYOS_ZRAM_H
#define MYOS_ZRAM_H

#include "../include/types.h"

#define ZRAM_PAGE_SIZE 4096U
#define ZRAM_MAX_SLOTS 256U

void zram_init(void);
size_t zram_compress_page(const uint8_t *src, uint8_t *dst, size_t dst_cap);
int zram_decompress_page(const uint8_t *src, size_t src_len, uint8_t *dst);
int zram_store_page(uint32_t slot, const uint8_t *page);
int zram_load_page(uint32_t slot, uint8_t *page);
void zram_free_page(uint32_t slot);
uint32_t zram_used_slots(void);
uint64_t zram_compressed_bytes(void);

#endif
