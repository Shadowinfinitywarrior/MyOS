#include "ext2.h"
#include "bcache.h"
#include "../kernel/heap.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../include/errno.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"
#pragma GCC diagnostic ignored "-Waddress-of-packed-member"

#define EXT2_ROOT_INO       2
#define EXT2_S_IFMT         0xF000
#define EXT2_S_IFDIR        0x4000
#define EXT2_S_IFREG        0x8000
#define EXT2_MAX_BLOCK_SIZE 8192

typedef struct ext2_vnode_data {
    ext2_fs_t *fs;
    uint32_t   ino;
} ext2_vnode_data_t;

static vfs_node_t *ext2_make_vnode(ext2_fs_t *fs, uint32_t ino,
                                   const char *name, const ext2_inode_t *in,
                                   vfs_node_t *parent);

static int ext2_read_block(ext2_fs_t *fs, uint32_t block, void *buf) {
    if (!fs || !fs->dev || !buf) return -1;
    if (block == 0) {
        memset(buf, 0, fs->block_size);
        return 0;
    }
    return bcache_read(fs->dev, (uint64_t)block * fs->sectors_per_block,
                       fs->sectors_per_block, buf);
}

static int ext2_write_block(ext2_fs_t *fs, uint32_t block, const void *buf) {
    if (!fs || !fs->dev || !buf || block == 0) return -1;
    return bcache_write(fs->dev, (uint64_t)block * fs->sectors_per_block,
                        fs->sectors_per_block, buf);
}

static int ext2_read_inode(ext2_fs_t *fs, uint32_t ino, ext2_inode_t *out) {
    if (!fs || !out || ino == 0 || ino > fs->sb.total_inodes) return -1;
    uint32_t group = (ino - 1) / fs->sb.inodes_per_group;
    uint32_t idx   = (ino - 1) % fs->sb.inodes_per_group;
    if (group >= fs->groups) return -1;

    uint32_t ino_sz = fs->inode_size;
    uint32_t byte_off = idx * ino_sz;
    uint32_t blk_off  = byte_off / fs->block_size;
    uint32_t in_blk   = byte_off % fs->block_size;

    uint8_t *blk = (uint8_t *)kmalloc(fs->block_size);
    if (!blk) return -1;
    int rc = ext2_read_block(fs, fs->gd[group].inode_table + blk_off, blk);
    if (rc == 0) {
        memcpy(out, blk + in_blk, sizeof(ext2_inode_t));
    }
    kfree(blk);
    return rc;
}

static int ext2_write_inode(ext2_fs_t *fs, uint32_t ino, const ext2_inode_t *in) {
    if (!fs || !in || ino == 0 || ino > fs->sb.total_inodes) return -1;
    uint32_t group = (ino - 1) / fs->sb.inodes_per_group;
    uint32_t idx   = (ino - 1) % fs->sb.inodes_per_group;
    if (group >= fs->groups) return -1;

    uint32_t ino_sz = fs->inode_size;
    uint32_t byte_off = idx * ino_sz;
    uint32_t blk_off  = byte_off / fs->block_size;
    uint32_t in_blk   = byte_off % fs->block_size;

    uint8_t *blk = (uint8_t *)kmalloc(fs->block_size);
    if (!blk) return -1;
    int rc = ext2_read_block(fs, fs->gd[group].inode_table + blk_off, blk);
    if (rc == 0) {
        memcpy(blk + in_blk, in, sizeof(ext2_inode_t));
        rc = ext2_write_block(fs, fs->gd[group].inode_table + blk_off, blk);
    }
    kfree(blk);
    return rc;
}

static uint32_t ext2_get_file_block(ext2_fs_t *fs, const ext2_inode_t *in,
                                    uint32_t logical_blk) {
    if (logical_blk < 12) {
        return in->direct[logical_blk];
    }
    uint32_t ptrs = fs->block_size / sizeof(uint32_t);
    logical_blk -= 12;

    if (logical_blk < ptrs) {
        if (!in->indirect) return 0;
        uint32_t *buf = (uint32_t *)kmalloc(fs->block_size);
        if (!buf) return 0;
        uint32_t res = 0;
        if (ext2_read_block(fs, in->indirect, buf) == 0) {
            res = buf[logical_blk];
        }
        kfree(buf);
        return res;
    }

    logical_blk -= ptrs;
    if (logical_blk < ptrs * ptrs) {
        if (!in->double_indirect) return 0;
        uint32_t *buf = (uint32_t *)kmalloc(fs->block_size);
        if (!buf) return 0;
        uint32_t res = 0;
        if (ext2_read_block(fs, in->double_indirect, buf) == 0) {
            uint32_t l1 = buf[logical_blk / ptrs];
            if (l1 && ext2_read_block(fs, l1, buf) == 0) {
                res = buf[logical_blk % ptrs];
            }
        }
        kfree(buf);
        return res;
    }
    return 0;
}

static int ext2_alloc_block(ext2_fs_t *fs, uint32_t *out_blk) {
    uint8_t *bm = (uint8_t *)kmalloc(fs->block_size);
    if (!bm) return -1;

    for (uint32_t g = 0; g < fs->groups; g++) {
        if (fs->gd[g].free_blocks == 0) continue;
        if (ext2_read_block(fs, fs->gd[g].block_bitmap, bm) != 0) continue;
        uint32_t max_b = fs->sb.blocks_per_group;
        for (uint32_t i = 0; i < max_b && (i / 8) < fs->block_size; i++) {
            if (!(bm[i / 8] & (1U << (i % 8)))) {
                bm[i / 8] |= (uint8_t)(1U << (i % 8));
                if (ext2_write_block(fs, fs->gd[g].block_bitmap, bm) != 0) {
                    kfree(bm);
                    return -1;
                }
                fs->gd[g].free_blocks--;
                if (fs->sb.free_blocks > 0) fs->sb.free_blocks--;
                *out_blk = fs->sb.first_data_block + g * fs->sb.blocks_per_group + i;
                kfree(bm);
                return 0;
            }
        }
    }
    kfree(bm);
    return -1;
}

static int ext2_vnode_read(vfs_node_t *node, uint64_t offset, uint32_t size, void *buf) {
    if (!node || !buf || !node->private_data) return -1;
    ext2_vnode_data_t *vd = (ext2_vnode_data_t *)node->private_data;
    ext2_fs_t *fs = vd->fs;

    ext2_inode_t in;
    if (ext2_read_inode(fs, vd->ino, &in) != 0) return -1;
    if (offset >= in.size) return 0;
    if (offset + size > in.size) size = (uint32_t)(in.size - offset);

    uint8_t *blk = (uint8_t *)kmalloc(fs->block_size);
    if (!blk) return -1;

    uint32_t done = 0;
    uint8_t *dst = (uint8_t *)buf;
    while (done < size) {
        uint32_t lblk = (uint32_t)((offset + done) / fs->block_size);
        uint32_t boff = (uint32_t)((offset + done) % fs->block_size);
        uint32_t chunk = fs->block_size - boff;
        if (chunk > size - done) chunk = size - done;

        uint32_t pblk = ext2_get_file_block(fs, &in, lblk);
        if (ext2_read_block(fs, pblk, blk) != 0) {
            kfree(blk);
            return done > 0 ? (int)done : -1;
        }
        memcpy(dst + done, blk + boff, chunk);
        done += chunk;
    }

    kfree(blk);
    return (int)done;
}

static int ext2_vnode_write(vfs_node_t *node, uint64_t offset, uint32_t size, const void *buf) {
    if (!node || !buf || !node->private_data) return -1;
    ext2_vnode_data_t *vd = (ext2_vnode_data_t *)node->private_data;
    ext2_fs_t *fs = vd->fs;

    ext2_inode_t in;
    if (ext2_read_inode(fs, vd->ino, &in) != 0) return -1;

    uint8_t *blk = (uint8_t *)kmalloc(fs->block_size);
    if (!blk) return -1;

    uint32_t done = 0;
    const uint8_t *src = (const uint8_t *)buf;
    while (done < size) {
        uint32_t lblk = (uint32_t)((offset + done) / fs->block_size);
        if (lblk >= 12) break; /* direct blocks for writable files */
        uint32_t boff = (uint32_t)((offset + done) % fs->block_size);
        uint32_t chunk = fs->block_size - boff;
        if (chunk > size - done) chunk = size - done;

        if (in.direct[lblk] == 0) {
            uint32_t nb = 0;
            if (ext2_alloc_block(fs, &nb) != 0) break;
            in.direct[lblk] = nb;
            in.blocks += fs->sectors_per_block;
            memset(blk, 0, fs->block_size);
        } else if (ext2_read_block(fs, in.direct[lblk], blk) != 0) {
            break;
        }
        memcpy(blk + boff, src + done, chunk);
        if (ext2_write_block(fs, in.direct[lblk], blk) != 0) break;
        done += chunk;
    }

    if (offset + done > in.size) {
        in.size = (uint32_t)(offset + done);
        node->length = in.size;
    }
    ext2_write_inode(fs, vd->ino, &in);
    kfree(blk);
    return (int)done;
}

static vfs_node_t *ext2_vnode_finddir(vfs_node_t *node, const char *name) {
    if (!node || !name || !node->private_data) return NULL;
    ext2_vnode_data_t *vd = (ext2_vnode_data_t *)node->private_data;
    ext2_fs_t *fs = vd->fs;

    ext2_inode_t dir;
    if (ext2_read_inode(fs, vd->ino, &dir) != 0) return NULL;
    if ((dir.mode & EXT2_S_IFMT) != EXT2_S_IFDIR) return NULL;

    uint8_t *blk = (uint8_t *)kmalloc(fs->block_size);
    if (!blk) return NULL;

    size_t target_len = strlen(name);
    uint32_t total_blocks = (dir.size + fs->block_size - 1) / fs->block_size;
    for (uint32_t b = 0; b < total_blocks; b++) {
        uint32_t pblk = ext2_get_file_block(fs, &dir, b);
        if (!pblk || ext2_read_block(fs, pblk, blk) != 0) continue;

        uint32_t off = 0;
        while (off + sizeof(ext2_dir_entry_t) <= fs->block_size) {
            ext2_dir_entry_t *de = (ext2_dir_entry_t *)(blk + off);
            if (de->rec_len < 8 || off + de->rec_len > fs->block_size) break;
            if (de->inode != 0 && de->name_len == target_len &&
                strncmp(de->name, name, de->name_len) == 0) {
                uint32_t child_ino = de->inode;
                kfree(blk);
                ext2_inode_t child_in;
                if (ext2_read_inode(fs, child_ino, &child_in) != 0) return NULL;
                return ext2_make_vnode(fs, child_ino, name, &child_in, node);
            }
            off += de->rec_len;
        }
    }

    kfree(blk);
    return NULL;
}

static vfs_node_t *ext2_vnode_readdir(vfs_node_t *node, uint32_t index) {
    if (!node || !node->private_data) return NULL;
    ext2_vnode_data_t *vd = (ext2_vnode_data_t *)node->private_data;
    ext2_fs_t *fs = vd->fs;

    ext2_inode_t dir;
    if (ext2_read_inode(fs, vd->ino, &dir) != 0) return NULL;
    if ((dir.mode & EXT2_S_IFMT) != EXT2_S_IFDIR) return NULL;

    uint8_t *blk = (uint8_t *)kmalloc(fs->block_size);
    if (!blk) return NULL;

    uint32_t seen = 0;
    uint32_t total_blocks = (dir.size + fs->block_size - 1) / fs->block_size;
    for (uint32_t b = 0; b < total_blocks; b++) {
        uint32_t pblk = ext2_get_file_block(fs, &dir, b);
        if (!pblk || ext2_read_block(fs, pblk, blk) != 0) continue;

        uint32_t off = 0;
        while (off + sizeof(ext2_dir_entry_t) <= fs->block_size) {
            ext2_dir_entry_t *de = (ext2_dir_entry_t *)(blk + off);
            if (de->rec_len < 8 || off + de->rec_len > fs->block_size) break;
            if (de->inode != 0 && de->name_len > 0) {
                if (seen == index) {
                    char ename[VFS_NAME_MAX];
                    uint32_t nlen = de->name_len < VFS_NAME_MAX - 1 ? de->name_len : VFS_NAME_MAX - 1;
                    memcpy(ename, de->name, nlen);
                    ename[nlen] = '\0';
                    uint32_t child_ino = de->inode;
                    kfree(blk);
                    ext2_inode_t child_in;
                    if (ext2_read_inode(fs, child_ino, &child_in) != 0) return NULL;
                    return ext2_make_vnode(fs, child_ino, ename, &child_in, node);
                }
                seen++;
            }
            off += de->rec_len;
        }
    }

    kfree(blk);
    return NULL;
}

static int ext2_vnode_sync(vfs_node_t *node) {
    if (!node || !node->private_data) return -1;
    ext2_vnode_data_t *vd = (ext2_vnode_data_t *)node->private_data;
    return bcache_sync(vd->fs->dev);
}

static vfs_node_t *ext2_make_vnode(ext2_fs_t *fs, uint32_t ino,
                                   const char *name, const ext2_inode_t *in,
                                   vfs_node_t *parent) {
    vfs_node_t *vn = (vfs_node_t *)kzalloc(sizeof(vfs_node_t));
    ext2_vnode_data_t *vd = (ext2_vnode_data_t *)kzalloc(sizeof(ext2_vnode_data_t));
    if (!vn || !vd) {
        if (vn) kfree(vn);
        if (vd) kfree(vd);
        return NULL;
    }
    vd->fs = fs;
    vd->ino = ino;

    strncpy(vn->name, name ? name : "", VFS_NAME_MAX - 1);
    vn->inode = ino;
    vn->length = in->size;
    vn->mode = in->mode;
    vn->uid = in->uid;
    vn->gid = in->gid;
    vn->atime = in->atime;
    vn->mtime = in->mtime;
    vn->ctime = in->ctime;
    vn->parent = parent;
    vn->private_data = vd;

    if ((in->mode & EXT2_S_IFMT) == EXT2_S_IFDIR) {
        vn->flags = VFS_DIRECTORY;
        vn->finddir = ext2_vnode_finddir;
        vn->readdir = ext2_vnode_readdir;
    } else {
        vn->flags = VFS_FILE;
        vn->read = ext2_vnode_read;
        vn->write = ext2_vnode_write;
    }
    vn->sync = ext2_vnode_sync;
    return vn;
}

const char *ext2_probe(block_device_t *dev) {
    if (!dev || dev->total_sectors < 4) return NULL;
    uint8_t sb_buf[1024];
    if (bcache_read(dev, 2, 2, sb_buf) != 0) return NULL;
    ext2_super_block_t sb;
    memcpy(&sb, sb_buf, sizeof(sb));
    if (sb.magic != EXT2_MAGIC) return NULL;
    if (sb.log_block_size > 3 || sb.inodes_per_group == 0 || sb.blocks_per_group == 0) {
        return NULL;
    }
    return "ext2";
}

vfs_node_t *ext2_mount(block_device_t *dev) {
    if (!dev || !ext2_probe(dev)) return NULL;
    uint8_t sb_buf[1024];
    if (bcache_read(dev, 2, 2, sb_buf) != 0) return NULL;

    ext2_fs_t *fs = (ext2_fs_t *)kzalloc(sizeof(ext2_fs_t));
    if (!fs) return NULL;
    fs->dev = dev;
    memcpy(&fs->sb, sb_buf, sizeof(ext2_super_block_t));
    fs->block_size = 1024U << fs->sb.log_block_size;
    if (fs->block_size > EXT2_MAX_BLOCK_SIZE) {
        kfree(fs);
        return NULL;
    }
    fs->sectors_per_block = fs->block_size / 512;
    fs->inode_size = (fs->sb.rev_level >= 1 && fs->sb.inode_size >= 128)
                     ? fs->sb.inode_size : 128;
    fs->groups = (fs->sb.total_blocks + fs->sb.blocks_per_group - 1) /
                 fs->sb.blocks_per_group;
    if (fs->groups == 0) fs->groups = 1;
    spinlock_init(&fs->lock);

    uint32_t gdt_bytes = fs->groups * (uint32_t)sizeof(ext2_group_desc_t);
    uint32_t gdt_blocks = (gdt_bytes + fs->block_size - 1) / fs->block_size;
    fs->gd = (ext2_group_desc_t *)kzalloc((size_t)gdt_blocks * fs->block_size);
    if (!fs->gd) {
        kfree(fs);
        return NULL;
    }
    uint32_t gdt_start_block = (fs->block_size == 1024) ? 2 : 1;
    for (uint32_t i = 0; i < gdt_blocks; i++) {
        if (ext2_read_block(fs, gdt_start_block + i,
                            (uint8_t *)fs->gd + i * fs->block_size) != 0) {
            kfree(fs->gd);
            kfree(fs);
            return NULL;
        }
    }

    ext2_inode_t root_in;
    if (ext2_read_inode(fs, EXT2_ROOT_INO, &root_in) != 0) {
        kfree(fs->gd);
        kfree(fs);
        return NULL;
    }

    kprintf("[EXT2] mounted %s: %u blocks (%u B/blk), %u group(s)\n",
            dev->name, fs->sb.total_blocks, fs->block_size, fs->groups);
    return ext2_make_vnode(fs, EXT2_ROOT_INO, "/", &root_in, NULL);
}

int ext2_statfs(vfs_node_t *node, ext2_statfs_t *out) {
    if (!node || !out || !node->private_data) return -1;
    ext2_vnode_data_t *vd = (ext2_vnode_data_t *)node->private_data;
    ext2_fs_t *fs = vd->fs;
    out->total_blocks = fs->sb.total_blocks;
    out->free_blocks  = fs->sb.free_blocks;
    out->total_inodes = fs->sb.total_inodes;
    out->free_inodes  = fs->sb.free_inodes;
    out->block_size   = fs->block_size;
    return 0;
}

int ext2_fsck(vfs_node_t *root, bool repair) {
    (void)repair;
    if (!root || !root->private_data) return -1;
    ext2_vnode_data_t *vd = (ext2_vnode_data_t *)root->private_data;
    ext2_fs_t *fs = vd->fs;
    if (fs->sb.magic != EXT2_MAGIC) return -1;
    ext2_inode_t in;
    if (ext2_read_inode(fs, EXT2_ROOT_INO, &in) != 0) return -1;
    if ((in.mode & EXT2_S_IFMT) != EXT2_S_IFDIR) return -1;
    return 0;
}
