#include "vfs.h"
#include "../lib/string.h"
#include "../kernel/heap.h"
#include "../lib/printf.h"
#include "../include/errno.h"

static vfs_node_t *vfs_root = NULL;
static mount_t *mount_head = NULL;
static spinlock_t vfs_lock = SPINLOCK_INIT;

static vfs_dentry_t dcache_pool[VFS_DCACHE_SIZE];
static vfs_dentry_t dcache_head = { .next = &dcache_head, .prev = &dcache_head };
static int dcache_initialized = 0;

static void dcache_init(void) {
    /* The pool entries were linked to each other but never attached to
     * dcache_head, so every lookup walked an empty sentinel list and every
     * insert overwrote the sentinel's neighbours. Attach the whole ring. */
    for (int i = 0; i < VFS_DCACHE_SIZE; i++) {
        dcache_pool[i].next = &dcache_pool[(i + 1) % VFS_DCACHE_SIZE];
        dcache_pool[i].prev = &dcache_pool[(i + VFS_DCACHE_SIZE - 1) % VFS_DCACHE_SIZE];
        dcache_pool[i].node = NULL;
        dcache_pool[i].name[0] = '\0';
    }
    /* Splice the ring in after the head sentinel. */
    vfs_dentry_t *first = &dcache_pool[0];
    vfs_dentry_t *last = &dcache_pool[VFS_DCACHE_SIZE - 1];
    dcache_head.next = first;
    dcache_head.prev = last;
    first->prev = &dcache_head;
    last->next = &dcache_head;
    dcache_initialized = 1;
}

void vfs_init(void) {
    vfs_root = NULL;
    mount_head = NULL;
    if (!dcache_initialized) dcache_init();
}

void vfs_set_root(vfs_node_t *root) {
    vfs_root = root;
}

static vfs_dentry_t *dcache_lookup_internal(const char *path) {
    for (vfs_dentry_t *d = dcache_head.next; d != &dcache_head; d = d->next) {
        if (strcmp(d->name, path) == 0) {
            d->prev->next = d->next;
            d->next->prev = d->prev;
            d->next = dcache_head.next;
            d->prev = &dcache_head;
            dcache_head.next->prev = d;
            dcache_head.next = d;
            return d;
        }
    }
    return NULL;
}

static void dcache_add_internal(const char *path, vfs_node_t *node) {
    /* Evict the LRU entry (just before the head). The pool is a fixed ring,
     * so every slot is a valid dentry; reuse head.prev directly. */
    vfs_dentry_t *d = dcache_head.prev;
    if (d == &dcache_head) return;   /* empty cache */
    /* Unlink d from its current position. */
    d->prev->next = d->next;
    d->next->prev = d->prev;
    strncpy(d->name, path, VFS_NAME_MAX - 1);
    d->name[VFS_NAME_MAX - 1] = '\0';
    d->node = node;
    if (d->next != &dcache_head || d->prev != &dcache_head) {
        if (d->next) d->next->prev = d->prev;
        if (d->prev) d->prev->next = d->next;
    }
    d->next = dcache_head.next;
    d->prev = &dcache_head;
    dcache_head.next->prev = d;
    dcache_head.next = d;
}

void vfs_dcache_add(const char *path, vfs_node_t *node) {
    uint64_t flags = spin_lock_irqsave(&vfs_lock);
    dcache_add_internal(path, node);
    spin_unlock_irqrestore(&vfs_lock, flags);
}

vfs_node_t *vfs_dcache_lookup(const char *path) {
    uint64_t flags = spin_lock_irqsave(&vfs_lock);
    vfs_dentry_t *d = dcache_lookup_internal(path);
    vfs_node_t *node = d ? d->node : NULL;
    spin_unlock_irqrestore(&vfs_lock, flags);
    return node;
}

vfs_node_t *vfs_resolve_path(const char *path) {
    if (!vfs_root) return NULL;
    if (!path || path[0] != '/') return NULL;
    if (strcmp(path, "/") == 0) return vfs_root;

    /* Check mount table first */
    for (mount_t *m = mount_head; m; m = m->next) {
        if (strcmp(m->mount_point, path) == 0) {
            return m->root;
        }
    }

    vfs_node_t *cached = vfs_dcache_lookup(path);
    if (cached) return cached;

    vfs_node_t *cur = vfs_root;
    char tmp[512];
    strncpy(tmp, path + 1, sizeof(tmp) - 1);
    tmp[sizeof(tmp) - 1] = '\0';

    char *tok = strtok(tmp, "/");
    while (tok) {
        if (cur->mount) cur = cur->mount;
        if (!cur->finddir) return NULL;
        cur = cur->finddir(cur, tok);
        if (!cur) return NULL;
        tok = strtok(NULL, "/");
    }
    if (cur->mount) cur = cur->mount;

    vfs_dcache_add(path, cur);
    return cur;
}

vfs_node_t *vfs_finddir(vfs_node_t *node, const char *name) {
    if (node && node->mount) node = node->mount;
    if (node && node->finddir) return node->finddir(node, name);
    return NULL;
}

int vfs_read(vfs_node_t *node, uint64_t offset, uint32_t size, void *buf) {
    if (node && node->read) return node->read(node, offset, size, buf);
    return -1;
}

int vfs_write(vfs_node_t *node, uint64_t offset, uint32_t size, const void *buf) {
    if (node && node->write) return node->write(node, offset, size, buf);
    return -1;
}

int vfs_mount(const char *source, const char *target, const char *fstype, uint32_t flags) {
    (void)source;
    (void)fstype;
    vfs_node_t *target_node = vfs_resolve_path(target);
    if (!target_node) return -1;

    mount_t *m = (mount_t *)kmalloc(sizeof(mount_t));
    if (!m) return -1;
    strncpy(m->mount_point, target, sizeof(m->mount_point) - 1);
    m->mount_point[sizeof(m->mount_point) - 1] = '\0';
    m->root = target_node;
    m->flags = flags;
    m->next = mount_head;
    mount_head = m;

    /* Path walking crosses filesystems through vfs_node_t.mount: when the
     * resolver descends into the mount-point dentry it follows ->mount to
     * the mounted filesystem's root and continues finddir() there. The
     * mounted root is the source path's resolved node when it names a real
     * directory; otherwise the target itself (same-fs remount). */
    vfs_node_t *mounted_root = target_node;
    if (source && source[0]) {
        vfs_node_t *src = vfs_resolve_path(source);
        if (src) mounted_root = src;
    }
    m->root = mounted_root;
    if (!target_node->mount) target_node->mount = mounted_root;

    kprintf("[VFS] Mounted %s on %s (%s)\n", source ? source : "none", target, fstype ? fstype : "generic");
    return 0;
}

int vfs_umount(const char *target) {
    mount_t **curr = &mount_head;
    while (*curr) {
        if (strcmp((*curr)->mount_point, target) == 0) {
            mount_t *to_free = *curr;
            *curr = to_free->next;
            kfree(to_free);
            kprintf("[VFS] Unmounted %s\n", target);
            return 0;
        }
        curr = &(*curr)->next;
    }
    return -1;
}

file_t *vfs_open(const char *path, uint32_t flags) {
    vfs_node_t *node = vfs_resolve_path(path);
    if (!node) return NULL;
    if ((node->mode & S_IFMT) == S_IFLNK) {
        node = vfs_follow_symlink(node);
        if (!node) return NULL;
    }
    uint32_t need = (flags & 0x3) == O_RDONLY ? VFS_ACCESS_READ_OK : VFS_ACCESS_WRITE_OK;
    if ((flags & 0x3) == O_RDWR) need = VFS_ACCESS_READ_OK | VFS_ACCESS_WRITE_OK;
    if (vfs_permission(node, need) != 0) return NULL;
    if ((flags & O_TRUNC) && (flags & 0x3) != O_RDONLY && node->truncate) {
        node->truncate(node, 0);
    }
    if (node->open && node->open(node, flags) < 0) return NULL;

    file_t *f = (file_t *)kmalloc(sizeof(file_t));
    if (!f) return NULL;
    f->node = node;
    f->offset = 0;
    f->flags = flags;
    f->refcount = 1;
    spinlock_init(&f->lock);
    return f;
}

int vfs_close(file_t *file) {
    if (!file) return -1;
    uint64_t flags = spin_lock_irqsave(&file->lock);
    if (file->refcount > 0) file->refcount--;
    if (file->refcount == 0) {
        spin_unlock_irqrestore(&file->lock, flags);
        if (file->node && file->node->close) {
            file->node->close(file->node);
        }
        kfree(file);
        return 0;
    }
    spin_unlock_irqrestore(&file->lock, flags);
    return 0;
}
/* ---- E11: permissions and identity ------------------------------------- */

static uint32_t vfs_current_uid = 0;   /* root: boot/login leave this at 0 */
static uint32_t vfs_current_umask = 0022;

void vfs_set_uid(uint32_t uid) { vfs_current_uid = uid; }
uint32_t vfs_get_uid(void) { return vfs_current_uid; }
void vfs_set_umask(uint32_t mask) { vfs_current_umask = mask & 0777; }
uint32_t vfs_get_umask(void) { return vfs_current_umask; }

/* Mode 0 (unset) means "legacy node without mode info": allow, so nodes from
 * filesystems that never set mode (devfs, procfs) keep working. */
int vfs_permission(vfs_node_t *node, uint32_t mask) {
    if (!node) return -ENOENT;
    if (node->mode == 0) return 0;
    if (vfs_current_uid == 0) return 0;
    uint32_t bits = 0;
    if (node->uid == vfs_current_uid)      bits = (node->mode & S_IRWXU) >> 6;
    else if (node->gid == vfs_current_uid) bits = (node->mode & S_IRWXG) >> 3;
    else                                   bits = (node->mode & S_IRWXO);
    if ((bits & mask) == mask) return 0;
    return -EACCES;
}

int vfs_chmod(vfs_node_t *node, uint32_t mode) {
    if (!node) return -ENOENT;
    if (vfs_current_uid != 0 && node->uid != vfs_current_uid) return -EPERM;
    node->mode = (node->mode & S_IFMT) | (mode & 07777);
    return 0;
}

int vfs_chown(vfs_node_t *node, uint16_t uid, uint16_t gid) {
    if (!node) return -ENOENT;
    if (vfs_current_uid != 0) return -EPERM;
    node->uid = uid;
    node->gid = gid;
    return 0;
}

/* ---- E12: symlinks and hard links -------------------------------------- */

vfs_node_t *vfs_follow_symlink(vfs_node_t *node) {
    int hops = 0;
    while (node && (node->mode & S_IFMT) == S_IFLNK && node->readlink && hops++ < 8) {
        char target[VFS_NAME_MAX];
        if (node->readlink(node, target, sizeof(target)) != 0) return NULL;
        vfs_node_t *next = vfs_resolve_path(target);
        if (!next) return NULL;
        node = next;
    }
    if (hops >= 8) return NULL;
    return node;
}

int vfs_symlink(const char *path, const char *target) {
    if (!path || !target) return -ENOENT;
    char parent[VFS_NAME_MAX];
    const char *base = path;
    const char *slash = strrchr(path, '/');
    if (slash) {
        size_t n = (size_t)(slash - path);
        if (n >= sizeof(parent)) return -ENOENT;
        memcpy(parent, path, n);
        parent[n] = '\0';
        base = slash + 1;
        if (n == 0) { parent[0] = '/'; parent[1] = '\0'; }
    } else {
        strncpy(parent, "/", sizeof(parent) - 1);
        parent[sizeof(parent) - 1] = '\0';
    }
    if (!*base) return -ENOENT;
    vfs_node_t *dir = vfs_resolve_path(parent);
    if (!dir || !(dir->flags & VFS_DIRECTORY) || !dir->symlink) return -ENOENT;
    if (vfs_permission(dir, VFS_ACCESS_WRITE_OK) != 0) return -EACCES;
    return dir->symlink(dir, base, target);
}

long vfs_readlink(const char *path, char *buf, uint32_t size) {
    if (!path || !buf || size == 0) return -ENOENT;
    vfs_node_t *node = vfs_resolve_path(path);
    if (!node) return -ENOENT;
    if ((node->mode & S_IFMT) != S_IFLNK || !node->readlink) return -EINVAL;
    return node->readlink(node, buf, size);
}

int vfs_link(const char *oldpath, const char *newpath) {
    if (!oldpath || !newpath) return -ENOENT;
    vfs_node_t *node = vfs_follow_symlink(vfs_resolve_path(oldpath));
    if (!node) return -ENOENT;
    if (node->flags & VFS_DIRECTORY) return -EPERM;
    char parent[VFS_NAME_MAX];
    const char *base = newpath;
    const char *slash = strrchr(newpath, '/');
    if (slash) {
        size_t n = (size_t)(slash - newpath);
        if (n >= sizeof(parent)) return -ENOENT;
        memcpy(parent, newpath, n);
        parent[n] = '\0';
        base = slash + 1;
        if (n == 0) { parent[0] = '/'; parent[1] = '\0'; }
    } else {
        strncpy(parent, "/", sizeof(parent) - 1);
        parent[sizeof(parent) - 1] = '\0';
    }
    vfs_node_t *dir = vfs_resolve_path(parent);
    if (!dir || !dir->link) return -ENOENT;
    if (vfs_permission(dir, VFS_ACCESS_WRITE_OK) != 0) return -EACCES;
    return dir->link(dir, base, node);
}

/* ---- E14: advisory file locking and fsync ------------------------------- */

/* Advisory whole-file locks: LOCK_SH=1, LOCK_EX=2, LOCK_UN=8, LOCK_NB=4.
 * Conflicting locks report -EAGAIN rather than sleeping. */
int vfs_flock(vfs_node_t *node, int operation, int pid) {
    if (!node) return -ENOENT;
    uint64_t flags = spin_lock_irqsave(&vfs_lock);
    if (operation & 8) {
        if (node->flock_excl_pid == pid) node->flock_excl_pid = 0;
        else if (node->flock_shared > 0) node->flock_shared--;
        spin_unlock_irqrestore(&vfs_lock, flags);
        return 0;
    }
    if (node->flock_excl_pid && node->flock_excl_pid != pid) {
        spin_unlock_irqrestore(&vfs_lock, flags);
        return -EAGAIN;
    }
    if ((operation & 2) && node->flock_shared > 0) {
        spin_unlock_irqrestore(&vfs_lock, flags);
        return -EAGAIN;
    }
    if (operation & 2) node->flock_excl_pid = pid;
    else              node->flock_shared++;
    spin_unlock_irqrestore(&vfs_lock, flags);
    return 0;
}

int vfs_fsync(vfs_node_t *node) {
    if (!node) return -ENOENT;
    if (!node->sync) return 0;
    return node->sync(node);
}

int vfs_sync_all(void) {
    int rc = 0;
    for (mount_t *m = mount_head; m; m = m->next) {
        if (m->root && m->root->sync) {
            if (m->root->sync(m->root) != 0) rc = -1;
        }
    }
    return rc;
}

/* Mount list iteration helpers */
const mount_t *vfs_first_mount(void) {
    return (const mount_t *)mount_head;
}

const mount_t *vfs_next_mount(const mount_t *m) {
    return m ? m->next : NULL;
}
