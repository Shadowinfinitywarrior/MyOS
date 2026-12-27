#include "quota.h"
#include "../include/errno.h"
#include "../lib/string.h"

static fs_quota_t g_quotas[QUOTA_MAX_ENTRIES];
static uint64_t g_grace_ticks = 1000;

void quota_init(void) {
    memset(g_quotas, 0, sizeof(g_quotas));
    g_grace_ticks = 1000;
}

static fs_quota_t *find_or_alloc(uint8_t type, uint32_t id, int create) {
    for (int i = 0; i < QUOTA_MAX_ENTRIES; i++) {
        if (g_quotas[i].used && g_quotas[i].type == type && g_quotas[i].id == id) {
            return &g_quotas[i];
        }
    }
    if (!create) return NULL;
    for (int i = 0; i < QUOTA_MAX_ENTRIES; i++) {
        if (!g_quotas[i].used) {
            memset(&g_quotas[i], 0, sizeof(fs_quota_t));
            g_quotas[i].used = 1;
            g_quotas[i].type = type;
            g_quotas[i].id = id;
            return &g_quotas[i];
        }
    }
    return NULL;
}

int quota_set_limits(uint8_t type, uint32_t id, uint64_t blk_soft, uint64_t blk_hard,
                     uint64_t ino_soft, uint64_t ino_hard, uint64_t grace_ticks) {
    if (blk_hard && blk_soft > blk_hard) return -EINVAL;
    if (ino_hard && ino_soft > ino_hard) return -EINVAL;
    fs_quota_t *q = find_or_alloc(type, id, 1);
    if (!q) return -ENOSPC;
    q->blk_soft = blk_soft;
    q->blk_hard = blk_hard;
    q->ino_soft = ino_soft;
    q->ino_hard = ino_hard;
    if (grace_ticks) g_grace_ticks = grace_ticks;
    return 0;
}

int quota_alloc_blocks(uint8_t type, uint32_t id, uint64_t blocks, uint64_t now_tick) {
    fs_quota_t *q = find_or_alloc(type, id, 0);
    if (!q) return 0;
    uint64_t next = q->blk_cur + blocks;
    if (q->blk_hard && next > q->blk_hard) return -QUOTA_EDQUOT;
    if (q->blk_soft && next > q->blk_soft) {
        if (q->grace_until == 0) {
            q->grace_until = now_tick + g_grace_ticks;
        } else if (now_tick >= q->grace_until) {
            return -QUOTA_EDQUOT;
        }
    }
    q->blk_cur = next;
    return 0;
}

void quota_free_blocks(uint8_t type, uint32_t id, uint64_t blocks) {
    fs_quota_t *q = find_or_alloc(type, id, 0);
    if (!q) return;
    q->blk_cur = (q->blk_cur > blocks) ? (q->blk_cur - blocks) : 0;
    if (q->blk_cur <= q->blk_soft) q->grace_until = 0;
}

int quota_alloc_inode(uint8_t type, uint32_t id, uint64_t now_tick) {
    (void)now_tick;
    fs_quota_t *q = find_or_alloc(type, id, 0);
    if (!q) return 0;
    if (q->ino_hard && q->ino_cur + 1 > q->ino_hard) return -QUOTA_EDQUOT;
    q->ino_cur++;
    return 0;
}

void quota_free_inode(uint8_t type, uint32_t id) {
    fs_quota_t *q = find_or_alloc(type, id, 0);
    if (!q) return;
    if (q->ino_cur > 0) q->ino_cur--;
}

const fs_quota_t *quota_get(uint8_t type, uint32_t id) {
    return find_or_alloc(type, id, 0);
}
