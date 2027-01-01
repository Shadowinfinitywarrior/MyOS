#ifndef QUOTA_H
#define QUOTA_H

#include "../include/types.h"

#define QUOTA_MAX_ENTRIES 32
#define QUOTA_TYPE_UID    0
#define QUOTA_TYPE_GID    1
#define QUOTA_EDQUOT      122

typedef struct fs_quota {
    uint8_t  used;
    uint8_t  type;
    uint32_t id;
    uint64_t blk_soft;
    uint64_t blk_hard;
    uint64_t blk_cur;
    uint64_t ino_soft;
    uint64_t ino_hard;
    uint64_t ino_cur;
    uint64_t grace_until;
} fs_quota_t;

void quota_init(void);
int  quota_set_limits(uint8_t type, uint32_t id, uint64_t blk_soft, uint64_t blk_hard,
                      uint64_t ino_soft, uint64_t ino_hard, uint64_t grace_ticks);
int  quota_alloc_blocks(uint8_t type, uint32_t id, uint64_t blocks, uint64_t now_tick);
void quota_free_blocks(uint8_t type, uint32_t id, uint64_t blocks);
int  quota_alloc_inode(uint8_t type, uint32_t id, uint64_t now_tick);
void quota_free_inode(uint8_t type, uint32_t id);
const fs_quota_t *quota_get(uint8_t type, uint32_t id);

#endif
