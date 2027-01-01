#ifndef RAMFS_H
#define RAMFS_H

#include "../include/types.h"
#include "vfs.h"
/* Node layout shared with the VFS children-list linkers: devfs mounts its
 * root as a ramfs-sized node so ramfs_add_child's link writes stay in
 * bounds (a bare vfs_node_t overflows the heap block). */
typedef struct ramfs_node {
    vfs_node_t vfs;
    uint8_t *data;
    uint64_t size;
    uint64_t capacity;
    struct ramfs_node *children;
    struct ramfs_node *next;
    struct ramfs_node *parent;
    uint32_t uid;
    uint32_t gid;
    uint32_t mode;
    uint64_t atime;
    uint64_t mtime;
    uint64_t ctime;
} ramfs_node_t;

vfs_node_t *ramfs_init(void);
void ramfs_mount_dev(vfs_node_t *root, vfs_node_t *dev);
vfs_node_t *ramfs_create_file(vfs_node_t *parent, const char *name);
vfs_node_t *ramfs_create_dir(vfs_node_t *parent, const char *name);
int ramfs_read(vfs_node_t *node, uint64_t offset, uint32_t size, void *buf);
int ramfs_write(vfs_node_t *node, uint64_t offset, uint32_t size, const void *buf);
vfs_node_t *ramfs_finddir(vfs_node_t *node, const char *name);
int ramfs_stat(vfs_node_t *node, void *stat_buf);
int ramfs_create(const char *path, uint32_t mode);
vfs_node_t *ramfs_find(vfs_node_t *root, const char *path);
vfs_node_t *ramfs_readdir(vfs_node_t *node, uint32_t index);
int ramfs_mkdir(vfs_node_t *node, const char *name, uint32_t mode);

#endif