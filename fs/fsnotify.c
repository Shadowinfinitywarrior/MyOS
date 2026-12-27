#include "fsnotify.h"
#include "../include/errno.h"
#include "../include/spinlock.h"
#include "../lib/string.h"

typedef struct {
    uint8_t  used;
    uint32_t mask;
    char     prefix[64];
} fs_watch_t;

typedef struct {
    uint8_t  used;
    uint32_t len;
    char     path[64];
    char     name[32];
    uint8_t  val[128];
} fs_xattr_t;

static spinlock_t fsn_lock = SPINLOCK_INIT;
static fs_watch_t watches[FSNOTIFY_MAX_WATCHES];
static fsnotify_event_t ev_ring[FSNOTIFY_MAX_EVENTS];
static uint32_t ev_head = 0, ev_tail = 0, ev_count = 0;
static fs_xattr_t xattrs[XATTR_MAX_ENTRIES];

void fsnotify_init(void) {
    uint64_t flags = spin_lock_irqsave(&fsn_lock);
    memset(watches, 0, sizeof(watches));
    memset(ev_ring, 0, sizeof(ev_ring));
    memset(xattrs, 0, sizeof(xattrs));
    ev_head = ev_tail = ev_count = 0;
    spin_unlock_irqrestore(&fsn_lock, flags);
}

int fsnotify_watch(const char *prefix, uint32_t mask) {
    if (!prefix || !prefix[0]) return -EINVAL;
    uint64_t flags = spin_lock_irqsave(&fsn_lock);
    for (int i = 0; i < (int)FSNOTIFY_MAX_WATCHES; i++) {
        if (!watches[i].used) {
            watches[i].used = 1;
            watches[i].mask = mask;
            strncpy(watches[i].prefix, prefix, sizeof(watches[i].prefix) - 1);
            watches[i].prefix[sizeof(watches[i].prefix) - 1] = '\0';
            spin_unlock_irqrestore(&fsn_lock, flags);
            return i + 1;
        }
    }
    spin_unlock_irqrestore(&fsn_lock, flags);
    return -ENOSPC;
}

void fsnotify_emit(const char *path, uint32_t mask) {
    if (!path) return;
    uint64_t flags = spin_lock_irqsave(&fsn_lock);
    for (uint32_t i = 0; i < FSNOTIFY_MAX_WATCHES; i++) {
        if (!watches[i].used || !(watches[i].mask & mask)) continue;
        size_t plen = strlen(watches[i].prefix);
        if (strncmp(path, watches[i].prefix, plen) != 0) continue;
        if (ev_count < FSNOTIFY_MAX_EVENTS) {
            fsnotify_event_t *e = &ev_ring[ev_tail];
            e->wd = i + 1U;
            e->mask = mask;
            strncpy(e->path, path, sizeof(e->path) - 1);
            e->path[sizeof(e->path) - 1] = '\0';
            ev_tail = (ev_tail + 1U) % FSNOTIFY_MAX_EVENTS;
            ev_count++;
        }
    }
    spin_unlock_irqrestore(&fsn_lock, flags);
}

int fsnotify_poll(fsnotify_event_t *out) {
    if (!out) return -EINVAL;
    uint64_t flags = spin_lock_irqsave(&fsn_lock);
    if (ev_count == 0) {
        spin_unlock_irqrestore(&fsn_lock, flags);
        return 0;
    }
    *out = ev_ring[ev_head];
    ev_head = (ev_head + 1U) % FSNOTIFY_MAX_EVENTS;
    ev_count--;
    spin_unlock_irqrestore(&fsn_lock, flags);
    return 1;
}

int vfs_setxattr(const char *path, const char *name, const void *val, size_t len) {
    if (!path || !name || !val || len == 0 || len > 128) return -EINVAL;
    uint64_t flags = spin_lock_irqsave(&fsn_lock);
    int slot = -1, free_slot = -1;
    for (int i = 0; i < (int)XATTR_MAX_ENTRIES; i++) {
        if (xattrs[i].used) {
            if (strcmp(xattrs[i].path, path) == 0 && strcmp(xattrs[i].name, name) == 0) {
                slot = i;
                break;
            }
        } else if (free_slot < 0) {
            free_slot = i;
        }
    }
    if (slot < 0) slot = free_slot;
    if (slot < 0) {
        spin_unlock_irqrestore(&fsn_lock, flags);
        return -ENOSPC;
    }
    xattrs[slot].used = 1;
    xattrs[slot].len = (uint32_t)len;
    strncpy(xattrs[slot].path, path, sizeof(xattrs[slot].path) - 1);
    xattrs[slot].path[sizeof(xattrs[slot].path) - 1] = '\0';
    strncpy(xattrs[slot].name, name, sizeof(xattrs[slot].name) - 1);
    xattrs[slot].name[sizeof(xattrs[slot].name) - 1] = '\0';
    memcpy(xattrs[slot].val, val, len);
    spin_unlock_irqrestore(&fsn_lock, flags);
    return 0;
}

int vfs_getxattr(const char *path, const char *name, void *out, size_t max_len) {
    if (!path || !name || !out) return -EINVAL;
    uint64_t flags = spin_lock_irqsave(&fsn_lock);
    for (int i = 0; i < (int)XATTR_MAX_ENTRIES; i++) {
        if (xattrs[i].used && strcmp(xattrs[i].path, path) == 0 &&
            strcmp(xattrs[i].name, name) == 0) {
            if (max_len < xattrs[i].len) {
                spin_unlock_irqrestore(&fsn_lock, flags);
                return -ERANGE;
            }
            memcpy(out, xattrs[i].val, xattrs[i].len);
            int n = (int)xattrs[i].len;
            spin_unlock_irqrestore(&fsn_lock, flags);
            return n;
        }
    }
    spin_unlock_irqrestore(&fsn_lock, flags);
    return -ENOENT;
}

int vfs_removexattr(const char *path, const char *name) {
    if (!path || !name) return -EINVAL;
    uint64_t flags = spin_lock_irqsave(&fsn_lock);
    for (int i = 0; i < (int)XATTR_MAX_ENTRIES; i++) {
        if (xattrs[i].used && strcmp(xattrs[i].path, path) == 0 &&
            strcmp(xattrs[i].name, name) == 0) {
            memset(&xattrs[i], 0, sizeof(xattrs[i]));
            spin_unlock_irqrestore(&fsn_lock, flags);
            return 0;
        }
    }
    spin_unlock_irqrestore(&fsn_lock, flags);
    return -ENOENT;
}
