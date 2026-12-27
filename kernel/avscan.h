#ifndef MYOS_AVSCAN_H
#define MYOS_AVSCAN_H

#include "../include/types.h"

#define AV_MAX_BLOCKLIST 32U

void av_init(void);
int  av_add_block_hash(const uint8_t hash[32]);
int  av_scan_elf(const uint8_t *data, size_t len, const char *name);

#endif
