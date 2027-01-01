#include "snapshot.h"
#include "../include/errno.h"
#include "../lib/string.h"

static cow_snapshot_t g_snaps[SNAPSHOT_MAX];

void snapshot_init(void) {
    memset(g_snaps, 0, sizeof(g_snaps));
}

int snapshot_create(const char *name, block_device_t *base, int parent_id, int read_only) {
    if (!name || !base) return -EINVAL;
    for (int i = 0; i < SNAPSHOT_MAX; i++) {
        if (!g_snaps[i].used) {
            memset(&g_snaps[i], 0, sizeof(cow_snapshot_t));
            g_snaps[i].used = 1;
            g_snaps[i].read_only = read_only ? 1U : 0U;
            strncpy(g_snaps[i].name, name, sizeof(g_snaps[i].name) - 1);
            g_snaps[i].base = base;
            g_snaps[i].parent_id = parent_id;
            return i;
        }
    }
    return -ENOSPC;
}

int snapshot_read(int snap_id, uint64_t lba, void *buf) {
    if (snap_id < 0 || snap_id >= SNAPSHOT_MAX || !g_snaps[snap_id].used || !buf) return -EINVAL;
    int cur = snap_id;
    while (cur >= 0 && cur < SNAPSHOT_MAX && g_snaps[cur].used) {
        cow_snapshot_t *s = &g_snaps[cur];
        for (int i = 0; i < SNAPSHOT_MAX_DELTAS; i++) {
            if (s->deltas[i].used && s->deltas[i].lba == lba) {
                memcpy(buf, s->deltas[i].data, SNAPSHOT_BLK_SIZE);
                return 0;
            }
        }
        cur = s->parent_id;
    }
    block_device_t *base = g_snaps[snap_id].base;
    if (!base || !base->read) return -EIO;
    return base->read(base, lba, 1, buf);
}

int snapshot_write(int snap_id, uint64_t lba, const void *buf) {
    if (snap_id < 0 || snap_id >= SNAPSHOT_MAX || !g_snaps[snap_id].used || !buf) return -EINVAL;
    cow_snapshot_t *s = &g_snaps[snap_id];
    if (s->read_only) return -EROFS;

    for (int i = 0; i < SNAPSHOT_MAX_DELTAS; i++) {
        if (s->deltas[i].used && s->deltas[i].lba == lba) {
            memcpy(s->deltas[i].data, buf, SNAPSHOT_BLK_SIZE);
            return 0;
        }
    }
    for (int i = 0; i < SNAPSHOT_MAX_DELTAS; i++) {
        if (!s->deltas[i].used) {
            s->deltas[i].used = 1;
            s->deltas[i].lba = lba;
            memcpy(s->deltas[i].data, buf, SNAPSHOT_BLK_SIZE);
            s->delta_count++;
            return 0;
        }
    }
    return -ENOSPC;
}

int snapshot_rollback(int snap_id) {
    if (snap_id < 0 || snap_id >= SNAPSHOT_MAX || !g_snaps[snap_id].used) return -EINVAL;
    cow_snapshot_t *s = &g_snaps[snap_id];
    if (!s->base || !s->base->write) return -EIO;
    for (int i = 0; i < SNAPSHOT_MAX_DELTAS; i++) {
        if (s->deltas[i].used) {
            if (s->base->write(s->base, s->deltas[i].lba, 1, s->deltas[i].data) != 0) return -EIO;
        }
    }
    return 0;
}

int snapshot_delete(int snap_id) {
    if (snap_id < 0 || snap_id >= SNAPSHOT_MAX || !g_snaps[snap_id].used) return -EINVAL;
    memset(&g_snaps[snap_id], 0, sizeof(cow_snapshot_t));
    return 0;
}

const cow_snapshot_t *snapshot_get(int snap_id) {
    if (snap_id < 0 || snap_id >= SNAPSHOT_MAX || !g_snaps[snap_id].used) return NULL;
    return &g_snaps[snap_id];
}
