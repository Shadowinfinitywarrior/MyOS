#ifndef MYOS_FSNOTIFY_H
#define MYOS_FSNOTIFY_H

#include "../include/types.h"

#define FSNOTIFY_CREATE 0x01U
#define FSNOTIFY_MODIFY 0x02U
#define FSNOTIFY_DELETE 0x04U

#define FSNOTIFY_MAX_WATCHES 16U
#define FSNOTIFY_MAX_EVENTS  32U
#define XATTR_MAX_ENTRIES    32U

typedef struct {
    uint32_t wd;
    uint32_t mask;
    char     path[64];
} fsnotify_event_t;

void fsnotify_init(void);
int  fsnotify_watch(const char *prefix, uint32_t mask);
void fsnotify_emit(const char *path, uint32_t mask);
int  fsnotify_poll(fsnotify_event_t *out);

int vfs_setxattr(const char *path, const char *name, const void *val, size_t len);
int vfs_getxattr(const char *path, const char *name, void *out, size_t max_len);
int vfs_removexattr(const char *path, const char *name);

#endif
