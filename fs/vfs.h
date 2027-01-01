#ifndef VFS_H
#define VFS_H

#include "../include/types.h"
#include "../include/spinlock.h"

#define VFS_NAME_MAX 256
#define VFS_DCACHE_SIZE 256
#define MAX_MOUNTS 32
#define VFS_MAX_OPEN_FILES 256

#define O_RDONLY    0x0000
#define O_WRONLY    0x0001
#define O_RDWR      0x0002
#define O_CREAT     0x0040
#define O_TRUNC     0x0200
#define O_APPEND     0x0400

#define MS_RDONLY   0x0001
#define MS_NOSUID   0x0002
#define MS_NODEV    0x0004

/* POSIX mode bits (E11) */
#define S_IFMT   0xF000
#define S_IFSOCK 0xC000
#define S_IFLNK  0xA000
#define S_IFREG  0x8000
#define S_IFBLK  0x6000
#define S_IFDIR  0x4000
#define S_IFCHR  0x2000
#define S_IFIFO  0x1000
#define S_ISUID  0x0800
#define S_ISGID  0x0400
#define S_ISVTX  0x0200
#define S_IRWXU  0x01C0
#define S_IRUSR  0x0100
#define S_IWUSR  0x0080
#define S_IXUSR  0x0040
#define S_IRWXG  0x0038
#define S_IRGRP  0x0020
#define S_IWGRP  0x0010
#define S_IXGRP  0x0008
#define S_IRWXO  0x0007
#define S_IROTH  0x0004
#define S_IWOTH  0x0002
#define S_IXOTH  0x0001
#define S_DEF_DIR_MODE (S_IFDIR | 0755)
#define S_DEF_FILE_MODE (S_IFREG | 0644)

/* access() masks */
#define VFS_ACCESS_READ_OK  4
#define VFS_ACCESS_WRITE_OK 2
#define VFS_ACCESS_EXEC_OK  1

typedef struct vfs_node vfs_node_t;
typedef struct vfs_dentry vfs_dentry_t;
struct block_device;

typedef int (*read_fn)(vfs_node_t *node, uint64_t offset, uint32_t size, void *buf);
typedef int (*write_fn)(vfs_node_t *node, uint64_t offset, uint32_t size, const void *buf);
typedef vfs_node_t *(*finddir_fn)(vfs_node_t *node, const char *name);
typedef vfs_node_t *(*readdir_fn)(vfs_node_t *node, uint32_t index);

typedef struct file {
    vfs_node_t *node;
    uint64_t offset;
    uint32_t flags;
    uint32_t refcount;
    spinlock_t lock;
} file_t;

typedef struct {
    file_t *files[VFS_MAX_OPEN_FILES];
    spinlock_t lock;
} fd_table_t;

typedef struct mount {
    char mount_point[256];
    vfs_node_t *root;
    void *fs_info;
    uint32_t flags;
    struct block_device *bdev;      /* backing device, NULL for memory FS */
    struct mount *next;
} mount_t;

struct vfs_node {
    char name[VFS_NAME_MAX];
    uint32_t flags;
    uint64_t length;
    uint32_t inode;
    void *private_data;
    vfs_node_t *parent;
    vfs_node_t *mount;
    read_fn read;
    write_fn write;
    finddir_fn finddir;
    readdir_fn readdir;
    int (*open)(vfs_node_t *node, uint32_t flags);
    int (*close)(vfs_node_t *node);
    int (*mkdir)(vfs_node_t *node, const char *name, uint32_t mode);
    int (*create)(vfs_node_t *node, const char *name, uint32_t mode);
    int (*unlink)(vfs_node_t *node, const char *name);
    int (*ioctl)(vfs_node_t *node, uint64_t request, void *arg);
    int (*poll)(vfs_node_t *node, int events);
    /* E11-E14 */
    uint32_t mode;                  /* POSIX type + permission bits */
    uint16_t uid;
    uint16_t gid;
    uint32_t atime, mtime, ctime;   /* unix seconds */
    int (*readlink)(vfs_node_t *node, char *buf, uint32_t size);
    int (*symlink)(vfs_node_t *dir, const char *name, const char *target);
    int (*link)(vfs_node_t *dir, const char *name, vfs_node_t *target);
    int (*truncate)(vfs_node_t *node, uint64_t length);
    int (*sync)(vfs_node_t *node);  /* fsync: flush this file's dirty blocks */
    /* flock state (E14), guarded by vfs_lock */
    int flock_shared;
    int flock_excl_pid;
};

#define VFS_FILE 0x01
#define VFS_DIRECTORY 0x02

struct vfs_dentry {
    char name[VFS_NAME_MAX];
    vfs_node_t *node;
    struct vfs_dentry *next;
    struct vfs_dentry *prev;
};

void vfs_init(void);
void vfs_set_root(vfs_node_t *root);
vfs_node_t *vfs_resolve_path(const char *path);
vfs_node_t *vfs_finddir(vfs_node_t *node, const char *name);
int vfs_read(vfs_node_t *node, uint64_t offset, uint32_t size, void *buf);
int vfs_write(vfs_node_t *node, uint64_t offset, uint32_t size, const void *buf);
void vfs_dcache_add(const char *path, vfs_node_t *node);
vfs_node_t *vfs_dcache_lookup(const char *path);

/* Extended Mount & File Operations */
int vfs_mount(const char *source, const char *target, const char *fstype, uint32_t flags);
int vfs_umount(const char *target);
file_t *vfs_open(const char *path, uint32_t flags);
int vfs_close(file_t *file);

/* E11: permissions and identity */
void vfs_set_umask(uint32_t mask);
uint32_t vfs_get_umask(void);
void vfs_set_uid(uint32_t uid);
uint32_t vfs_get_uid(void);
int vfs_permission(vfs_node_t *node, uint32_t mask);
int vfs_chmod(vfs_node_t *node, uint32_t mode);
int vfs_chown(vfs_node_t *node, uint16_t uid, uint16_t gid);

/* E12: links */
int vfs_symlink(const char *path, const char *target);
long vfs_readlink(const char *path, char *buf, uint32_t size);
int vfs_link(const char *oldpath, const char *newpath);
vfs_node_t *vfs_follow_symlink(vfs_node_t *node);

/* E14: locking and sync */
int vfs_flock(vfs_node_t *node, int operation, int pid);
int vfs_fsync(vfs_node_t *node);
int vfs_sync_all(void);

/* Mount list iteration (for storage device enumeration) */
const mount_t *vfs_first_mount(void);
const mount_t *vfs_next_mount(const mount_t *m);

#endif