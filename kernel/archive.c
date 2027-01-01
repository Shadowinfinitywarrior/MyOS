#include "archive.h"
#include "heap.h"
#include "../fs/vfs.h"
#include "../lib/string.h"
#include "../lib/printf.h"

/* Reused helpers exported from kernel/pkg.c (no duplication of inflate/CRC32) */
extern uint32_t    pkg_crc32(const uint8_t *data, uint32_t len);
extern int         pkg_inflate_raw(const uint8_t *src, uint32_t src_len,
                                   uint32_t hint_out_len,
                                   uint8_t **dst_out, uint32_t *dst_len);
extern int         pkg_gzip_decompress(const uint8_t *src, uint32_t src_len,
                                       uint8_t **dst_out, uint32_t *dst_len);
extern void        pkg_ensure_dir(const char *path);
extern vfs_node_t *pkg_vfs_create_file(vfs_node_t *dir, const char *name, uint32_t mode);
extern void        pkg_vfs_set_length(vfs_node_t *file, uint32_t len);

#define ARCHIVE_MAX_FILE_BYTES (8U * 1024U * 1024U)
#define ARCHIVE_MAX_ENTRIES    512
#define ARCHIVE_PATH_MAX       256
#define ARCHIVE_MAX_DEPTH      16

#define LZ_HASH_BITS 12
#define LZ_HASH_SIZE (1U << LZ_HASH_BITS)
#define LZ_WIN_SIZE  8192U
#define LZ_WIN_MASK  (LZ_WIN_SIZE - 1U)
#define LZ_MAX_CHAIN 16
#define LZ_MIN_MATCH 3U
#define LZ_MAX_MATCH 258U

#define ZIP_SIG_LOCAL 0x04034B50U
#define ZIP_SIG_CD    0x02014B50U
#define ZIP_SIG_EOCD  0x06054B50U

#define RLE_MAGIC_0 'M'
#define RLE_MAGIC_1 'Y'
#define RLE_MAGIC_2 'R'
#define RLE_MAGIC_3 '1'

typedef struct {
    char name[100];
    char mode[8];
    char uid[8];
    char gid[8];
    char size[12];
    char mtime[12];
    char chksum[8];
    char typeflag;
    char linkname[100];
    char magic[6];
    char version[2];
    char uname[32];
    char gname[32];
    char devmajor[8];
    char devminor[8];
    char prefix[155];
    char pad[12];
} PACKED arc_tar_hdr_t;

_Static_assert(sizeof(arc_tar_hdr_t) == 512, "arc_tar_hdr_t must be 512 bytes");

/* --- Dynamic bounded byte buffer --- */
typedef struct {
    uint8_t *data;
    uint32_t len;
    uint32_t cap;
} abuf_t;

static void abuf_free(abuf_t *b) {
    if (b->data) kfree(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static int abuf_reserve(abuf_t *b, uint32_t add) {
    if (add > ARCHIVE_MAX_FILE_BYTES || b->len > ARCHIVE_MAX_FILE_BYTES - add) {
        return -1;
    }
    uint32_t need = b->len + add;
    if (need <= b->cap) return 0;

    uint32_t new_cap = b->cap ? b->cap : 256U;
    while (new_cap < need) {
        if (new_cap >= ARCHIVE_MAX_FILE_BYTES / 2U) {
            new_cap = ARCHIVE_MAX_FILE_BYTES;
            break;
        }
        new_cap *= 2U;
    }
    if (new_cap < need) return -1;

    uint8_t *nd = (uint8_t *)kmalloc(new_cap);
    if (!nd) return -1;
    if (b->data && b->len > 0) memcpy(nd, b->data, b->len);
    if (b->data) kfree(b->data);
    b->data = nd;
    b->cap = new_cap;
    return 0;
}

static int abuf_push_byte(abuf_t *b, uint8_t v) {
    if (abuf_reserve(b, 1) != 0) return -1;
    b->data[b->len++] = v;
    return 0;
}

static int abuf_push_bytes(abuf_t *b, const void *src, uint32_t n) {
    if (n == 0) return 0;
    if (abuf_reserve(b, n) != 0) return -1;
    memcpy(b->data + b->len, src, n);
    b->len += n;
    return 0;
}

static int abuf_push_zeros(abuf_t *b, uint32_t n) {
    if (n == 0) return 0;
    if (abuf_reserve(b, n) != 0) return -1;
    memset(b->data + b->len, 0, n);
    b->len += n;
    return 0;
}

static int abuf_push_le16(abuf_t *b, uint16_t v) {
    uint8_t tmp[2];
    tmp[0] = (uint8_t)(v & 0xFFU);
    tmp[1] = (uint8_t)((v >> 8) & 0xFFU);
    return abuf_push_bytes(b, tmp, 2);
}

static int abuf_push_le32(abuf_t *b, uint32_t v) {
    uint8_t tmp[4];
    tmp[0] = (uint8_t)(v & 0xFFU);
    tmp[1] = (uint8_t)((v >> 8) & 0xFFU);
    tmp[2] = (uint8_t)((v >> 16) & 0xFFU);
    tmp[3] = (uint8_t)((v >> 24) & 0xFFU);
    return abuf_push_bytes(b, tmp, 4);
}

static uint16_t rd_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static void arc_set_msg(char *msg_buf, size_t msg_cap, const char *fmt, ...) {
    if (!msg_buf || msg_cap == 0 || !fmt) return;
    size_t pos = 0;
    __builtin_va_list args;
    __builtin_va_start(args, fmt);
    while (*fmt && pos + 1 < msg_cap) {
        if (*fmt != '%') {
            msg_buf[pos++] = *fmt++;
            continue;
        }
        fmt++;
        if (*fmt == 's') {
            const char *s = __builtin_va_arg(args, const char *);
            if (!s) s = "(null)";
            while (*s && pos + 1 < msg_cap) msg_buf[pos++] = *s++;
        } else if (*fmt == 'u') {
            uint32_t v = __builtin_va_arg(args, uint32_t);
            char tmp[16];
            int i = 0;
            if (v == 0) tmp[i++] = '0';
            while (v > 0 && i < 16) { tmp[i++] = (char)('0' + (v % 10U)); v /= 10U; }
            while (i > 0 && pos + 1 < msg_cap) msg_buf[pos++] = tmp[--i];
        } else if (*fmt == 'd') {
            int32_t v = __builtin_va_arg(args, int32_t);
            uint32_t uv;
            if (v < 0) {
                if (pos + 1 < msg_cap) msg_buf[pos++] = '-';
                uv = (uint32_t)(-(v + 1)) + 1U;
            } else {
                uv = (uint32_t)v;
            }
            char tmp[16];
            int i = 0;
            if (uv == 0) tmp[i++] = '0';
            while (uv > 0 && i < 16) { tmp[i++] = (char)('0' + (uv % 10U)); uv /= 10U; }
            while (i > 0 && pos + 1 < msg_cap) msg_buf[pos++] = tmp[--i];
        } else if (*fmt == '%') {
            msg_buf[pos++] = '%';
        } else if (*fmt == '\0') {
            break;
        } else {
            msg_buf[pos++] = *fmt;
        }
        fmt++;
    }
    __builtin_va_end(args);
    msg_buf[pos] = '\0';
}

static bool ends_with_ci(const char *s, const char *suffix) {
    if (!s || !suffix) return false;
    size_t slen = strlen(s);
    size_t xlen = strlen(suffix);
    if (xlen > slen) return false;
    return strncasecmp(s + (slen - xlen), suffix, xlen) == 0;
}

static const char *path_basename(const char *path) {
    if (!path) return "";
    const char *s = strrchr(path, '/');
    return s ? (s + 1) : path;
}

static void copy_name_trunc(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static int join_path(char *out, size_t cap, const char *dir, const char *rel) {
    if (!out || cap < 2 || !dir || !rel) return -1;
    while (*rel == '/') rel++;
    size_t dlen = strlen(dir);
    while (dlen > 1 && dir[dlen - 1] == '/') dlen--;
    size_t rlen = strlen(rel);
    bool need_slash = !(dlen == 1 && dir[0] == '/');
    if (rlen == 0) {
        if (dlen + 1 > cap) return -1;
        memcpy(out, dir, dlen);
        out[dlen] = '\0';
        return 0;
    }
    if (dlen + (need_slash ? 1U : 0U) + rlen + 1U > cap) return -1;
    memcpy(out, dir, dlen);
    size_t pos = dlen;
    if (need_slash) out[pos++] = '/';
    memcpy(out + pos, rel, rlen);
    out[pos + rlen] = '\0';
    return 0;
}

/* Normalize an archive relative path: converts '\' to '/', strips leading
 * "./", "/", trailing "/", and rejects any ".." segment. Output has NO leading
 * slash ("" means archive root). Returns 0 on success, -1 on traversal/overflow. */
static int normalize_rel_path(const char *raw, char *out, size_t cap) {
    if (!raw || !out || cap < 2) return -1;
    size_t opos = 0;
    out[0] = '\0';

    const char *p = raw;
    while (*p) {
        while (*p == '/' || *p == '\\') p++;
        if (!*p) break;

        const char *start = p;
        while (*p && *p != '/' && *p != '\\') p++;
        size_t slen = (size_t)(p - start);

        if (slen == 1 && start[0] == '.') continue;
        if (slen == 2 && start[0] == '.' && start[1] == '.') return -1;

        if (opos > 0) {
            if (opos + 1 >= cap) return -1;
            out[opos++] = '/';
        }
        if (opos + slen >= cap) return -1;
        memcpy(out + opos, start, slen);
        opos += slen;
        out[opos] = '\0';
    }
    return 0;
}

/* --- VFS file read / write helpers --- */
static int vfs_read_all(const char *path, uint8_t **data_out, uint32_t *len_out) {
    if (!path || !data_out || !len_out) return -1;
    vfs_node_t *node = vfs_resolve_path(path);
    if (!node || !(node->flags & VFS_FILE) || !node->read) return -1;
    if (node->length > ARCHIVE_MAX_FILE_BYTES) return -1;

    uint32_t len = (uint32_t)node->length;
    uint8_t *buf = (uint8_t *)kmalloc(len > 0 ? len : 1U);
    if (!buf) return -1;

    uint32_t off = 0;
    while (off < len) {
        int r = node->read(node, off, len - off, buf + off);
        if (r <= 0) {
            kfree(buf);
            return -1;
        }
        off += (uint32_t)r;
    }
    *data_out = buf;
    *len_out = len;
    return 0;
}

static int vfs_write_all(const char *path, const uint8_t *data, uint32_t len, uint32_t mode) {
    if (!path || !path[0]) return -1;
    if (len > ARCHIVE_MAX_FILE_BYTES) return -1;

    char parent[ARCHIVE_PATH_MAX];
    const char *slash = strrchr(path, '/');
    const char *base = NULL;
    if (!slash) {
        return -1;
    } else if (slash == path) {
        parent[0] = '/';
        parent[1] = '\0';
        base = slash + 1;
    } else {
        size_t plen = (size_t)(slash - path);
        if (plen >= sizeof(parent)) return -1;
        memcpy(parent, path, plen);
        parent[plen] = '\0';
        base = slash + 1;
        pkg_ensure_dir(parent);
    }
    if (!base || !base[0]) return -1;

    vfs_node_t *dir = vfs_resolve_path(parent);
    if (!dir) return -1;
    vfs_node_t *file = pkg_vfs_create_file(dir, base, mode ? mode : 0644);
    if (!file || !file->write) return -1;

    uint32_t off = 0;
    while (off < len) {
        int w = file->write(file, off, len - off, data + off);
        if (w <= 0) return -1;
        off += (uint32_t)w;
    }
    pkg_vfs_set_length(file, len);
    return 0;
}

/* --- Non-recursive directory tree walker (heap work stack) --- */
typedef struct {
    char abs_path[ARCHIVE_PATH_MAX];
    char arc_path[ARCHIVE_PATH_MAX];
    uint8_t is_dir;
    uint8_t depth;
} walk_item_t;

static int collect_tree(const char *src_path, walk_item_t **out_items, int *out_count) {
    char norm_src[ARCHIVE_PATH_MAX];
    if (!src_path || !src_path[0]) return -1;
    copy_name_trunc(norm_src, sizeof(norm_src), src_path);
    size_t slen = strlen(norm_src);
    while (slen > 1 && norm_src[slen - 1] == '/') norm_src[--slen] = '\0';

    vfs_node_t *root = vfs_resolve_path(norm_src);
    if (!root) return -1;

    walk_item_t *stack = (walk_item_t *)kmalloc(sizeof(walk_item_t) * ARCHIVE_MAX_ENTRIES);
    walk_item_t *list  = (walk_item_t *)kmalloc(sizeof(walk_item_t) * ARCHIVE_MAX_ENTRIES);
    if (!stack || !list) {
        if (stack) kfree(stack);
        if (list) kfree(list);
        return -1;
    }

    int sp = 0;
    int count = 0;
    const char *base = path_basename(norm_src);
    copy_name_trunc(stack[sp].abs_path, ARCHIVE_PATH_MAX, norm_src);
    if (base[0] == '\0') {
        stack[sp].arc_path[0] = '\0';
    } else {
        copy_name_trunc(stack[sp].arc_path, ARCHIVE_PATH_MAX, base);
    }
    stack[sp].is_dir = (root->flags & VFS_DIRECTORY) ? 1 : 0;
    stack[sp].depth = 0;
    sp++;

    while (sp > 0) {
        walk_item_t cur = stack[--sp];
        if (count >= ARCHIVE_MAX_ENTRIES) {
            kfree(stack);
            kfree(list);
            return -1;
        }
        if (cur.arc_path[0] != '\0') {
            list[count++] = cur;
        }
        if (!cur.is_dir) continue;
        if (cur.depth >= ARCHIVE_MAX_DEPTH) continue;

        vfs_node_t *dir = vfs_resolve_path(cur.abs_path);
        if (!dir || !dir->readdir) continue;
        if (dir->mount) dir = dir->mount;

        for (uint32_t i = 0; i < 1024; i++) {
            vfs_node_t *ch = dir->readdir(dir, i);
            if (!ch) break;
            if (strcmp(ch->name, ".") == 0 || strcmp(ch->name, "..") == 0) continue;
            if (sp >= ARCHIVE_MAX_ENTRIES) break;

            walk_item_t next;
            if (join_path(next.abs_path, ARCHIVE_PATH_MAX, cur.abs_path, ch->name) != 0) continue;
            if (cur.arc_path[0] == '\0') {
                copy_name_trunc(next.arc_path, ARCHIVE_PATH_MAX, ch->name);
            } else if (join_path(next.arc_path, ARCHIVE_PATH_MAX, cur.arc_path, ch->name) != 0) {
                continue;
            }
            next.is_dir = (ch->flags & VFS_DIRECTORY) ? 1 : 0;
            next.depth = (uint8_t)(cur.depth + 1);
            stack[sp++] = next;
        }
    }

    kfree(stack);
    *out_items = list;
    *out_count = count;
    return 0;
}

/* --- RFC 1951 DEFLATE compressor (LZ77 + Fixed Huffman, stored fallback) --- */
static const uint16_t k_len_base[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};
static const uint8_t k_len_ext[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};
static const uint16_t k_dist_base[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
    8193, 12289, 16385, 24577
};
static const uint8_t k_dist_ext[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};

typedef struct {
    abuf_t  *out;
    uint32_t bitbuf;
    int      bitcnt;
    int      err;
} bitw_t;

static void bw_put(bitw_t *w, uint32_t val, int nbits) {
    if (w->err) return;
    w->bitbuf |= (val << w->bitcnt);
    w->bitcnt += nbits;
    while (w->bitcnt >= 8) {
        if (abuf_push_byte(w->out, (uint8_t)(w->bitbuf & 0xFFU)) != 0) {
            w->err = -1;
            return;
        }
        w->bitbuf >>= 8;
        w->bitcnt -= 8;
    }
}

static void bw_flush(bitw_t *w) {
    if (w->err) return;
    if (w->bitcnt > 0) {
        if (abuf_push_byte(w->out, (uint8_t)(w->bitbuf & 0xFFU)) != 0) {
            w->err = -1;
            return;
        }
        w->bitbuf = 0;
        w->bitcnt = 0;
    }
}

static uint32_t bit_rev(uint32_t code, int nbits) {
    uint32_t r = 0;
    for (int i = 0; i < nbits; i++) {
        r = (r << 1) | (code & 1U);
        code >>= 1;
    }
    return r;
}

static void bw_fixed_litlen(bitw_t *w, uint32_t sym) {
    if (sym <= 143U) {
        bw_put(w, bit_rev(0x30U + sym, 8), 8);
    } else if (sym <= 255U) {
        bw_put(w, bit_rev(0x190U + (sym - 144U), 9), 9);
    } else if (sym <= 279U) {
        bw_put(w, bit_rev(sym - 256U, 7), 7);
    } else {
        bw_put(w, bit_rev(0xC0U + (sym - 280U), 8), 8);
    }
}

static void bw_fixed_match(bitw_t *w, uint32_t mlen, uint32_t dist) {
    int li = 0;
    while (li < 28 && mlen >= k_len_base[li + 1]) li++;
    bw_fixed_litlen(w, (uint32_t)(257 + li));
    if (k_len_ext[li] > 0) {
        bw_put(w, mlen - k_len_base[li], k_len_ext[li]);
    }
    int di = 0;
    while (di < 29 && dist >= k_dist_base[di + 1]) di++;
    bw_put(w, bit_rev((uint32_t)di, 5), 5);
    if (k_dist_ext[di] > 0) {
        bw_put(w, dist - k_dist_base[di], k_dist_ext[di]);
    }
}

static uint32_t lz_hash3(const uint8_t *p) {
    uint32_t v = ((uint32_t)p[0] << 16) ^ ((uint32_t)p[1] << 8) ^ (uint32_t)p[2];
    return (v * 2654435761U) >> (32U - LZ_HASH_BITS);
}

static int deflate_write_stored(const uint8_t *src, uint32_t src_len, abuf_t *out) {
    uint32_t pos = 0;
    do {
        uint32_t chunk = src_len - pos;
        if (chunk > 65535U) chunk = 65535U;
        uint8_t bfinal = (pos + chunk >= src_len) ? 1U : 0U;
        uint16_t len = (uint16_t)chunk;
        uint16_t nlen = (uint16_t)(~len);
        if (abuf_push_byte(out, bfinal) != 0) return -1;
        if (abuf_push_le16(out, len) != 0) return -1;
        if (abuf_push_le16(out, nlen) != 0) return -1;
        if (chunk > 0 && abuf_push_bytes(out, src + pos, chunk) != 0) return -1;
        pos += chunk;
    } while (pos < src_len);
    return 0;
}

static int deflate_compress_mem(const uint8_t *src, uint32_t src_len, abuf_t *out) {
    memset(out, 0, sizeof(*out));
    if (src_len > ARCHIVE_MAX_FILE_BYTES) return -1;

    if (src_len == 0) {
        /* BFINAL=1, BTYPE=01 (fixed), EOB=256 (7 zero bits) */
        static const uint8_t empty_deflate[2] = { 0x03, 0x00 };
        return abuf_push_bytes(out, empty_deflate, 2);
    }

    uint32_t *head = (uint32_t *)kzalloc(sizeof(uint32_t) * LZ_HASH_SIZE);
    uint32_t *prev = (uint32_t *)kzalloc(sizeof(uint32_t) * LZ_WIN_SIZE);
    if (!head || !prev) {
        if (head) kfree(head);
        if (prev) kfree(prev);
        return deflate_write_stored(src, src_len, out);
    }

    bitw_t bw;
    bw.out = out;
    bw.bitbuf = 0;
    bw.bitcnt = 0;
    bw.err = 0;

    /* Single final fixed-Huffman block: BFINAL=1, BTYPE=01 */
    bw_put(&bw, 1U, 1);
    bw_put(&bw, 1U, 2);

    uint32_t pos = 0;
    while (pos < src_len && !bw.err) {
        uint32_t best_len = 0;
        uint32_t best_dist = 0;

        if (src_len - pos >= LZ_MIN_MATCH) {
            uint32_t h = lz_hash3(src + pos);
            uint32_t cand_p1 = head[h];
            uint32_t max_len = src_len - pos;
            if (max_len > LZ_MAX_MATCH) max_len = LZ_MAX_MATCH;

            int chain = LZ_MAX_CHAIN;
            while (cand_p1 != 0 && chain-- > 0) {
                uint32_t cand = cand_p1 - 1U;
                if (cand >= pos || (pos - cand) > LZ_WIN_SIZE) break;
                if (src[cand + best_len] == src[pos + best_len] &&
                    src[cand] == src[pos] && src[cand + 1] == src[pos + 1]) {
                    uint32_t ml = 0;
                    while (ml < max_len && src[cand + ml] == src[pos + ml]) ml++;
                    if (ml >= LZ_MIN_MATCH && ml > best_len) {
                        best_len = ml;
                        best_dist = pos - cand;
                        if (ml == max_len) break;
                    }
                }
                cand_p1 = prev[cand & LZ_WIN_MASK];
            }

            prev[pos & LZ_WIN_MASK] = head[h];
            head[h] = pos + 1U;
        }

        if (best_len >= LZ_MIN_MATCH) {
            bw_fixed_match(&bw, best_len, best_dist);
            uint32_t end = pos + best_len;
            pos++;
            while (pos < end) {
                if (src_len - pos >= LZ_MIN_MATCH) {
                    uint32_t h = lz_hash3(src + pos);
                    prev[pos & LZ_WIN_MASK] = head[h];
                    head[h] = pos + 1U;
                }
                pos++;
            }
        } else {
            bw_fixed_litlen(&bw, (uint32_t)src[pos]);
            pos++;
        }
    }

    bw_fixed_litlen(&bw, 256U); /* end-of-block */
    bw_flush(&bw);

    kfree(head);
    kfree(prev);

    if (bw.err) {
        abuf_free(out);
        return -1;
    }

    /* Fall back to stored blocks if fixed Huffman expanded incompressible data */
    uint32_t num_stored = (src_len + 65534U) / 65535U;
    uint32_t stored_est = src_len + num_stored * 5U;
    if (out->len > stored_est) {
        abuf_free(out);
        if (deflate_write_stored(src, src_len, out) != 0) {
            abuf_free(out);
            return -1;
        }
    }
    return 0;
}

/* --- GZIP (RFC 1952) --- */
static int gzip_compress_mem(const uint8_t *src, uint32_t src_len, abuf_t *out) {
    memset(out, 0, sizeof(*out));
    abuf_t defl;
    if (deflate_compress_mem(src, src_len, &defl) != 0) return -1;

    static const uint8_t hdr[10] = {
        0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03
    };
    uint32_t crc = pkg_crc32(src, src_len);

    int rc = 0;
    if (abuf_push_bytes(out, hdr, 10) != 0 ||
        abuf_push_bytes(out, defl.data, defl.len) != 0 ||
        abuf_push_le32(out, crc) != 0 ||
        abuf_push_le32(out, src_len) != 0) {
        abuf_free(out);
        rc = -1;
    }
    abuf_free(&defl);
    return rc;
}

/* --- RLE (PackBits with MYR1 8-byte header) --- */
static int rle_compress_mem(const uint8_t *src, uint32_t src_len, abuf_t *out) {
    memset(out, 0, sizeof(*out));
    if (src_len > ARCHIVE_MAX_FILE_BYTES) return -1;

    uint8_t hdr[8];
    hdr[0] = RLE_MAGIC_0;
    hdr[1] = RLE_MAGIC_1;
    hdr[2] = RLE_MAGIC_2;
    hdr[3] = RLE_MAGIC_3;
    hdr[4] = (uint8_t)(src_len & 0xFFU);
    hdr[5] = (uint8_t)((src_len >> 8) & 0xFFU);
    hdr[6] = (uint8_t)((src_len >> 16) & 0xFFU);
    hdr[7] = (uint8_t)((src_len >> 24) & 0xFFU);
    if (abuf_push_bytes(out, hdr, 8) != 0) return -1;

    uint32_t pos = 0;
    while (pos < src_len) {
        /* Check for identical byte run of length >= 3 */
        uint32_t run = 1;
        while (pos + run < src_len && run < 128U && src[pos + run] == src[pos]) {
            run++;
        }
        if (run >= 3U) {
            uint8_t ctrl = (uint8_t)(257U - run);
            if (abuf_push_byte(out, ctrl) != 0 ||
                abuf_push_byte(out, src[pos]) != 0) {
                abuf_free(out);
                return -1;
            }
            pos += run;
            continue;
        }

        /* Literal run until next run of >= 3 or 128 bytes */
        uint32_t lit_start = pos;
        uint32_t lit_len = 0;
        while (pos < src_len && lit_len < 128U) {
            uint32_t ahead = 1;
            while (pos + ahead < src_len && ahead < 3U && src[pos + ahead] == src[pos]) {
                ahead++;
            }
            if (ahead >= 3U) break;
            pos++;
            lit_len++;
        }
        if (lit_len > 0) {
            uint8_t ctrl = (uint8_t)(lit_len - 1U);
            if (abuf_push_byte(out, ctrl) != 0 ||
                abuf_push_bytes(out, src + lit_start, lit_len) != 0) {
                abuf_free(out);
                return -1;
            }
        }
    }
    return 0;
}

static int rle_decompress_mem(const uint8_t *src, uint32_t src_len,
                              uint8_t **dst_out, uint32_t *dst_len) {
    if (!src || !dst_out || !dst_len || src_len < 8U) return -1;
    if (src[0] != RLE_MAGIC_0 || src[1] != RLE_MAGIC_1 ||
        src[2] != RLE_MAGIC_2 || src[3] != RLE_MAGIC_3) {
        return -1;
    }
    uint32_t orig_len = rd_le32(src + 4);
    if (orig_len > ARCHIVE_MAX_FILE_BYTES) return -1;

    uint8_t *out = (uint8_t *)kmalloc(orig_len > 0 ? orig_len : 1U);
    if (!out) return -1;

    uint32_t ip = 8;
    uint32_t op = 0;
    while (ip < src_len && op < orig_len) {
        uint8_t ctrl = src[ip++];
        if (ctrl == 128U) {
            continue; /* NOP */
        } else if (ctrl < 128U) {
            uint32_t count = (uint32_t)ctrl + 1U;
            if (count > src_len - ip || count > orig_len - op) {
                kfree(out);
                return -1;
            }
            memcpy(out + op, src + ip, count);
            ip += count;
            op += count;
        } else {
            uint32_t count = 257U - (uint32_t)ctrl;
            if (ip >= src_len || count > orig_len - op) {
                kfree(out);
                return -1;
            }
            uint8_t val = src[ip++];
            memset(out + op, val, count);
            op += count;
        }
    }

    if (op != orig_len) {
        kfree(out);
        return -1;
    }
    *dst_out = out;
    *dst_len = orig_len;
    return 0;
}

/* --- POSIX ustar TAR helpers --- */
static bool tar_hdr_valid(const arc_tar_hdr_t *h) {
    return h->magic[0] == 'u' && h->magic[1] == 's' &&
           h->magic[2] == 't' && h->magic[3] == 'a' &&
           h->magic[4] == 'r';
}

static bool tar_parse_oct(const char *s, int len, uint64_t *out_val) {
    uint64_t val = 0;
    int i = 0;
    while (i < len && (s[i] == ' ' || s[i] == '\0')) i++;
    if (i >= len) { *out_val = 0; return true; }
    for (; i < len && s[i] != ' ' && s[i] != '\0'; i++) {
        if (s[i] < '0' || s[i] > '7') return false;
        if (val > (0xFFFFFFFFFFFFFFFFULL >> 3)) return false;
        val = (val << 3) | (uint64_t)(s[i] - '0');
    }
    *out_val = val;
    return true;
}

static void tar_write_oct(char *dst, int width, uint32_t val) {
    /* Right-aligned zero-padded octal, NUL-terminated */
    for (int i = 0; i < width; i++) dst[i] = '0';
    dst[width - 1] = '\0';
    int pos = width - 2;
    while (pos >= 0) {
        dst[pos--] = (char)('0' + (val & 7U));
        val >>= 3;
        if (val == 0) break;
    }
}

static int tar_build_hdr(arc_tar_hdr_t *hdr, const char *arc_path, uint32_t size,
                         uint8_t is_dir, uint32_t mode) {
    memset(hdr, 0, sizeof(*hdr));
    size_t len = strlen(arc_path);
    if (len == 0) return -1;

    if (len <= 100U) {
        memcpy(hdr->name, arc_path, len);
    } else {
        /* Split into ustar prefix (<=155) + name (<=100) at a '/' */
        const char *split = NULL;
        for (size_t i = 0; i < len && i < 155U; i++) {
            if (arc_path[i] == '/' && (len - (i + 1U)) <= 100U && (len - (i + 1U)) > 0) {
                split = arc_path + i;
            }
        }
        if (!split) return -1;
        size_t plen = (size_t)(split - arc_path);
        size_t nlen = len - plen - 1U;
        memcpy(hdr->prefix, arc_path, plen);
        memcpy(hdr->name, split + 1, nlen);
    }

    tar_write_oct(hdr->mode, 8, mode);
    tar_write_oct(hdr->uid, 8, 0);
    tar_write_oct(hdr->gid, 8, 0);
    tar_write_oct(hdr->size, 12, is_dir ? 0U : size);
    tar_write_oct(hdr->mtime, 12, 0);
    memset(hdr->chksum, ' ', 8);
    hdr->typeflag = is_dir ? '5' : '0';
    memcpy(hdr->magic, "ustar", 5);
    hdr->magic[5] = '\0';
    hdr->version[0] = '0';
    hdr->version[1] = '0';
    copy_name_trunc(hdr->uname, sizeof(hdr->uname), "root");
    copy_name_trunc(hdr->gname, sizeof(hdr->gname), "root");

    uint32_t sum = 0;
    const uint8_t *bytes = (const uint8_t *)hdr;
    for (int i = 0; i < 512; i++) sum += (uint32_t)bytes[i];
    tar_write_oct(hdr->chksum, 7, sum);
    hdr->chksum[7] = ' ';
    return 0;
}

static int tar_entry_name(const arc_tar_hdr_t *hdr, char *out, size_t cap) {
    char prefix[156];
    char name[101];
    size_t pl = 0, nl = 0;
    while (pl < 155 && hdr->prefix[pl] != '\0') { prefix[pl] = hdr->prefix[pl]; pl++; }
    prefix[pl] = '\0';
    while (nl < 100 && hdr->name[nl] != '\0') { name[nl] = hdr->name[nl]; nl++; }
    name[nl] = '\0';

    char raw[260];
    if (pl > 0) {
        if (prefix[pl - 1] == '/') {
            snprintf(raw, sizeof(raw), "%s%s", prefix, name);
        } else {
            snprintf(raw, sizeof(raw), "%s/%s", prefix, name);
        }
    } else {
        copy_name_trunc(raw, sizeof(raw), name);
    }
    return normalize_rel_path(raw, out, cap);
}

static int tar_append_entry(abuf_t *out, const char *arc_path, const uint8_t *data,
                            uint32_t len, uint8_t is_dir) {
    arc_tar_hdr_t hdr;
    if (tar_build_hdr(&hdr, arc_path, len, is_dir, is_dir ? 0755U : 0644U) != 0) {
        return -1;
    }
    if (abuf_push_bytes(out, &hdr, 512) != 0) return -1;
    if (!is_dir && len > 0) {
        if (abuf_push_bytes(out, data, len) != 0) return -1;
        uint32_t rem = len & 511U;
        if (rem != 0 && abuf_push_zeros(out, 512U - rem) != 0) return -1;
    }
    return 0;
}

static int tar_list_mem(const uint8_t *tar, uint32_t tar_len,
                        archive_entry_t *out, int max_entries) {
    uint32_t off = 0;
    int count = 0;
    while (off + 512U <= tar_len) {
        const arc_tar_hdr_t *hdr = (const arc_tar_hdr_t *)(tar + off);
        if (hdr->name[0] == '\0') break;
        if (!tar_hdr_valid(hdr)) { off += 512U; continue; }

        uint64_t fsize64 = 0;
        if (!tar_parse_oct(hdr->size, 12, &fsize64)) return -1;
        uint32_t data_off = off + 512U;
        if (fsize64 > (uint64_t)(tar_len - data_off)) return -1;

        char rel[ARCHIVE_PATH_MAX];
        if (tar_entry_name(hdr, rel, sizeof(rel)) != 0) return -1;

        if (rel[0] != '\0' && out && count < max_entries) {
            copy_name_trunc(out[count].name, ARCHIVE_NAME_MAX, rel);
            out[count].orig_size = (uint32_t)fsize64;
            out[count].comp_size = (uint32_t)fsize64;
            out[count].is_dir = (hdr->typeflag == '5') ? 1 : 0;
            out[count].method = 0;
        }
        if (rel[0] != '\0') count++;

        uint64_t padded = (fsize64 + 511ULL) & ~511ULL;
        if (padded > (uint64_t)(tar_len - data_off)) break;
        off = data_off + (uint32_t)padded;
    }
    return count;
}

static int tar_extract_mem(const uint8_t *tar, uint32_t tar_len, const char *dest_dir,
                           int *files_out, int *dirs_out, char *msg_buf, size_t msg_cap) {
    uint32_t off = 0;
    int files = 0;
    int dirs = 0;
    pkg_ensure_dir(dest_dir);

    while (off + 512U <= tar_len) {
        const arc_tar_hdr_t *hdr = (const arc_tar_hdr_t *)(tar + off);
        if (hdr->name[0] == '\0') break;
        if (!tar_hdr_valid(hdr)) { off += 512U; continue; }

        uint64_t fsize64 = 0;
        if (!tar_parse_oct(hdr->size, 12, &fsize64)) {
            arc_set_msg(msg_buf, msg_cap, "archive: corrupt tar size");
            return -1;
        }
        uint32_t data_off = off + 512U;
        if (fsize64 > (uint64_t)(tar_len - data_off)) {
            arc_set_msg(msg_buf, msg_cap, "archive: truncated tar entry");
            return -1;
        }
        if (fsize64 > (uint64_t)ARCHIVE_MAX_FILE_BYTES) {
            arc_set_msg(msg_buf, msg_cap, "archive: tar entry too large");
            return -1;
        }

        char rel[ARCHIVE_PATH_MAX];
        if (tar_entry_name(hdr, rel, sizeof(rel)) != 0) {
            arc_set_msg(msg_buf, msg_cap, "archive: rejected unsafe tar path");
            return -1;
        }

        if (rel[0] != '\0') {
            char full[ARCHIVE_PATH_MAX];
            if (join_path(full, sizeof(full), dest_dir, rel) != 0) {
                arc_set_msg(msg_buf, msg_cap, "archive: target path too long");
                return -1;
            }
            if (hdr->typeflag == '5') {
                pkg_ensure_dir(full);
                dirs++;
            } else if (hdr->typeflag == '0' || hdr->typeflag == '\0') {
                uint64_t mode64 = 0644;
                tar_parse_oct(hdr->mode, 8, &mode64);
                uint32_t mode = (uint32_t)(mode64 & 0777ULL);
                if (mode == 0) mode = 0644;
                if (vfs_write_all(full, tar + data_off, (uint32_t)fsize64, mode) != 0) {
                    arc_set_msg(msg_buf, msg_cap, "archive: write failed: %s", full);
                    return -1;
                }
                files++;
            }
        }

        uint64_t padded = (fsize64 + 511ULL) & ~511ULL;
        if (padded > (uint64_t)(tar_len - data_off)) break;
        off = data_off + (uint32_t)padded;
    }

    if (files_out) *files_out = files;
    if (dirs_out) *dirs_out = dirs;
    return 0;
}

static int tar_create_mem(const char *src_path, abuf_t *out, int *entries_out) {
    memset(out, 0, sizeof(*out));
    walk_item_t *items = NULL;
    int count = 0;
    if (collect_tree(src_path, &items, &count) != 0) return -1;

    int rc = 0;
    int added = 0;
    for (int i = 0; i < count; i++) {
        if (items[i].is_dir) {
            char dname[ARCHIVE_PATH_MAX];
            size_t l = strlen(items[i].arc_path);
            if (l + 2 > sizeof(dname)) { rc = -1; break; }
            memcpy(dname, items[i].arc_path, l);
            dname[l] = '/';
            dname[l + 1] = '\0';
            if (tar_append_entry(out, dname, NULL, 0, 1) != 0) { rc = -1; break; }
            added++;
        } else {
            uint8_t *fdata = NULL;
            uint32_t flen = 0;
            if (vfs_read_all(items[i].abs_path, &fdata, &flen) != 0) { rc = -1; break; }
            int tr = tar_append_entry(out, items[i].arc_path, fdata, flen, 0);
            kfree(fdata);
            if (tr != 0) { rc = -1; break; }
            added++;
        }
    }

    kfree(items);
    if (rc == 0 && abuf_push_zeros(out, 1024U) != 0) rc = -1;
    if (rc != 0) {
        abuf_free(out);
        return -1;
    }
    if (entries_out) *entries_out = added;
    return 0;
}

/* --- ZIP helpers (PK\x03\x04 / PK\x01\x02 / PK\x05\x06) --- */
typedef struct {
    char     name[ARCHIVE_NAME_MAX];
    uint16_t method;
    uint32_t crc;
    uint32_t comp_size;
    uint32_t orig_size;
    uint32_t local_off;
    uint8_t  is_dir;
} zip_cd_meta_t;

static int zip_find_eocd(const uint8_t *data, uint32_t len, uint32_t *eocd_off) {
    if (!data || len < 22U) return -1;
    uint32_t max_back = (len > 65557U) ? 65557U : len;
    uint32_t pos = len - 22U;
    uint32_t min_pos = len - max_back;
    for (;;) {
        if (rd_le32(data + pos) == ZIP_SIG_EOCD) {
            uint16_t clen = rd_le16(data + pos + 20);
            if (pos + 22U + (uint32_t)clen == len) {
                *eocd_off = pos;
                return 0;
            }
        }
        if (pos == min_pos) break;
        pos--;
    }
    return -1;
}

static int zip_list_mem(const uint8_t *data, uint32_t len,
                        archive_entry_t *out, int max_entries) {
    uint32_t eocd = 0;
    if (zip_find_eocd(data, len, &eocd) != 0) return -1;

    uint16_t total = rd_le16(data + eocd + 10);
    uint32_t cd_size = rd_le32(data + eocd + 12);
    uint32_t cd_off = rd_le32(data + eocd + 16);
    if (cd_off > len || cd_size > len - cd_off) return -1;

    uint32_t pos = cd_off;
    uint32_t cd_end = cd_off + cd_size;
    int count = 0;

    for (uint16_t i = 0; i < total && pos + 46U <= cd_end; i++) {
        if (rd_le32(data + pos) != ZIP_SIG_CD) return -1;
        uint16_t method = rd_le16(data + pos + 10);
        uint32_t comp_sz = rd_le32(data + pos + 20);
        uint32_t orig_sz = rd_le32(data + pos + 24);
        uint16_t nlen = rd_le16(data + pos + 28);
        uint16_t elen = rd_le16(data + pos + 30);
        uint16_t clen = rd_le16(data + pos + 32);
        uint32_t ext_attr = rd_le32(data + pos + 38);

        uint32_t hdr_total = 46U + (uint32_t)nlen + (uint32_t)elen + (uint32_t)clen;
        if (hdr_total > cd_end - pos) return -1;

        char raw[ARCHIVE_PATH_MAX];
        uint32_t cp = (nlen < sizeof(raw) - 1U) ? nlen : (uint32_t)(sizeof(raw) - 1U);
        memcpy(raw, data + pos + 46, cp);
        raw[cp] = '\0';
        bool is_dir = (cp > 0 && raw[cp - 1] == '/') || ((ext_attr & 0x10U) != 0);

        char rel[ARCHIVE_PATH_MAX];
        if (normalize_rel_path(raw, rel, sizeof(rel)) != 0) return -1;
        if (rel[0] != '\0') {
            if (out && count < max_entries) {
                copy_name_trunc(out[count].name, ARCHIVE_NAME_MAX, rel);
                out[count].orig_size = orig_sz;
                out[count].comp_size = comp_sz;
                out[count].is_dir = is_dir ? 1 : 0;
                out[count].method = (uint8_t)method;
            }
            count++;
        }
        pos += hdr_total;
    }
    return count;
}

static int zip_extract_entry_mem(const uint8_t *data, uint32_t len, uint32_t lfh_off,
                                 uint16_t method, uint32_t crc_exp,
                                 uint32_t comp_sz, uint32_t orig_sz,
                                 uint8_t **out_data, uint32_t *out_len) {
    if (lfh_off > len || len - lfh_off < 30U) return -1;
    if (rd_le32(data + lfh_off) != ZIP_SIG_LOCAL) return -1;

    uint16_t nlen = rd_le16(data + lfh_off + 26);
    uint16_t elen = rd_le16(data + lfh_off + 28);
    uint32_t skip = 30U + (uint32_t)nlen + (uint32_t)elen;
    if (skip > len - lfh_off) return -1;
    uint32_t pay_off = lfh_off + skip;
    if (comp_sz > len - pay_off) return -1;
    if (orig_sz > ARCHIVE_MAX_FILE_BYTES) return -1;

    if (method == 0) {
        if (comp_sz != orig_sz) return -1;
        if (pkg_crc32(data + pay_off, comp_sz) != crc_exp) return -1;
        uint8_t *buf = (uint8_t *)kmalloc(comp_sz > 0 ? comp_sz : 1U);
        if (!buf) return -1;
        if (comp_sz > 0) memcpy(buf, data + pay_off, comp_sz);
        *out_data = buf;
        *out_len = comp_sz;
        return 0;
    } else if (method == 8) {
        uint8_t *buf = NULL;
        uint32_t got = 0;
        if (pkg_inflate_raw(data + pay_off, comp_sz, orig_sz, &buf, &got) != 0) return -1;
        if (got != orig_sz || pkg_crc32(buf, got) != crc_exp) {
            kfree(buf);
            return -1;
        }
        *out_data = buf;
        *out_len = got;
        return 0;
    }
    return -1;
}

static int zip_extract_mem(const uint8_t *data, uint32_t len, const char *dest_dir,
                           int *files_out, int *dirs_out, char *msg_buf, size_t msg_cap) {
    uint32_t eocd = 0;
    if (zip_find_eocd(data, len, &eocd) != 0) {
        arc_set_msg(msg_buf, msg_cap, "archive: invalid zip (missing EOCD)");
        return -1;
    }

    uint16_t total = rd_le16(data + eocd + 10);
    uint32_t cd_size = rd_le32(data + eocd + 12);
    uint32_t cd_off = rd_le32(data + eocd + 16);
    if (cd_off > len || cd_size > len - cd_off) {
        arc_set_msg(msg_buf, msg_cap, "archive: corrupt zip central directory");
        return -1;
    }

    pkg_ensure_dir(dest_dir);
    uint32_t pos = cd_off;
    uint32_t cd_end = cd_off + cd_size;
    int files = 0, dirs = 0;

    for (uint16_t i = 0; i < total && pos + 46U <= cd_end; i++) {
        if (rd_le32(data + pos) != ZIP_SIG_CD) {
            arc_set_msg(msg_buf, msg_cap, "archive: corrupt zip CD signature");
            return -1;
        }
        uint16_t method = rd_le16(data + pos + 10);
        uint32_t crc_exp = rd_le32(data + pos + 16);
        uint32_t comp_sz = rd_le32(data + pos + 20);
        uint32_t orig_sz = rd_le32(data + pos + 24);
        uint16_t nlen = rd_le16(data + pos + 28);
        uint16_t elen = rd_le16(data + pos + 30);
        uint16_t clen = rd_le16(data + pos + 32);
        uint32_t ext_attr = rd_le32(data + pos + 38);
        uint32_t lfh_off = rd_le32(data + pos + 42);

        uint32_t hdr_total = 46U + (uint32_t)nlen + (uint32_t)elen + (uint32_t)clen;
        if (hdr_total > cd_end - pos) {
            arc_set_msg(msg_buf, msg_cap, "archive: truncated zip CD entry");
            return -1;
        }

        char raw[ARCHIVE_PATH_MAX];
        uint32_t cp = (nlen < sizeof(raw) - 1U) ? nlen : (uint32_t)(sizeof(raw) - 1U);
        memcpy(raw, data + pos + 46, cp);
        raw[cp] = '\0';
        bool is_dir = (cp > 0 && raw[cp - 1] == '/') || ((ext_attr & 0x10U) != 0);

        char rel[ARCHIVE_PATH_MAX];
        if (normalize_rel_path(raw, rel, sizeof(rel)) != 0) {
            arc_set_msg(msg_buf, msg_cap, "archive: rejected unsafe zip path");
            return -1;
        }

        if (rel[0] != '\0') {
            char full[ARCHIVE_PATH_MAX];
            if (join_path(full, sizeof(full), dest_dir, rel) != 0) {
                arc_set_msg(msg_buf, msg_cap, "archive: target path too long");
                return -1;
            }
            if (is_dir) {
                pkg_ensure_dir(full);
                dirs++;
            } else {
                uint8_t *buf = NULL;
                uint32_t got = 0;
                if (zip_extract_entry_mem(data, len, lfh_off, method, crc_exp,
                                          comp_sz, orig_sz, &buf, &got) != 0) {
                    arc_set_msg(msg_buf, msg_cap, "archive: failed extracting %s (method %u)",
                                rel, (uint32_t)method);
                    return -1;
                }
                int wr = vfs_write_all(full, buf, got, 0644);
                kfree(buf);
                if (wr != 0) {
                    arc_set_msg(msg_buf, msg_cap, "archive: write failed: %s", full);
                    return -1;
                }
                files++;
            }
        }
        pos += hdr_total;
    }

    if (files_out) *files_out = files;
    if (dirs_out) *dirs_out = dirs;
    return 0;
}

static int zip_append_entry(abuf_t *out, zip_cd_meta_t *meta,
                            const char *name, const uint8_t *data, uint32_t len,
                            uint8_t is_dir, int force_store) {
    uint16_t method = 0;
    uint32_t crc = is_dir ? 0U : pkg_crc32(data, len);
    abuf_t comp;
    memset(&comp, 0, sizeof(comp));
    const uint8_t *pay = data;
    uint32_t pay_len = len;

    if (!is_dir && !force_store && len > 0) {
        if (deflate_compress_mem(data, len, &comp) == 0 && comp.len < len) {
            method = 8;
            pay = comp.data;
            pay_len = comp.len;
        }
    }

    uint32_t lfh_off = out->len;
    size_t nlen = strlen(name);
    if (nlen >= ARCHIVE_NAME_MAX) nlen = ARCHIVE_NAME_MAX - 1;

    int rc = 0;
    if (abuf_push_le32(out, ZIP_SIG_LOCAL) != 0 ||
        abuf_push_le16(out, 20U) != 0 ||       /* version needed */
        abuf_push_le16(out, 0U) != 0 ||        /* flags */
        abuf_push_le16(out, method) != 0 ||
        abuf_push_le16(out, 0U) != 0 ||        /* mod time */
        abuf_push_le16(out, 0U) != 0 ||        /* mod date */
        abuf_push_le32(out, crc) != 0 ||
        abuf_push_le32(out, pay_len) != 0 ||
        abuf_push_le32(out, is_dir ? 0U : len) != 0 ||
        abuf_push_le16(out, (uint16_t)nlen) != 0 ||
        abuf_push_le16(out, 0U) != 0 ||        /* extra len */
        abuf_push_bytes(out, name, (uint32_t)nlen) != 0 ||
        (!is_dir && pay_len > 0 && abuf_push_bytes(out, pay, pay_len) != 0)) {
        rc = -1;
    }

    abuf_free(&comp);
    if (rc != 0) return -1;

    memcpy(meta->name, name, nlen);
    meta->name[nlen] = '\0';
    meta->method = method;
    meta->crc = crc;
    meta->comp_size = pay_len;
    meta->orig_size = is_dir ? 0U : len;
    meta->local_off = lfh_off;
    meta->is_dir = is_dir;
    return 0;
}

static int zip_finish(abuf_t *out, const zip_cd_meta_t *metas, uint16_t count) {
    uint32_t cd_off = out->len;
    for (uint16_t i = 0; i < count; i++) {
        const zip_cd_meta_t *m = &metas[i];
        uint16_t nlen = (uint16_t)strlen(m->name);
        uint32_t ext_attr = m->is_dir ? 0x10U : 0U;
        if (abuf_push_le32(out, ZIP_SIG_CD) != 0 ||
            abuf_push_le16(out, 20U) != 0 ||       /* version made by */
            abuf_push_le16(out, 20U) != 0 ||       /* version needed */
            abuf_push_le16(out, 0U) != 0 ||        /* flags */
            abuf_push_le16(out, m->method) != 0 ||
            abuf_push_le16(out, 0U) != 0 ||        /* mod time */
            abuf_push_le16(out, 0U) != 0 ||        /* mod date */
            abuf_push_le32(out, m->crc) != 0 ||
            abuf_push_le32(out, m->comp_size) != 0 ||
            abuf_push_le32(out, m->orig_size) != 0 ||
            abuf_push_le16(out, nlen) != 0 ||
            abuf_push_le16(out, 0U) != 0 ||        /* extra len */
            abuf_push_le16(out, 0U) != 0 ||        /* comment len */
            abuf_push_le16(out, 0U) != 0 ||        /* disk start */
            abuf_push_le16(out, 0U) != 0 ||        /* int attr */
            abuf_push_le32(out, ext_attr) != 0 ||  /* ext attr */
            abuf_push_le32(out, m->local_off) != 0 ||
            abuf_push_bytes(out, m->name, nlen) != 0) {
            return -1;
        }
    }
    uint32_t cd_size = out->len - cd_off;
    if (abuf_push_le32(out, ZIP_SIG_EOCD) != 0 ||
        abuf_push_le16(out, 0U) != 0 ||
        abuf_push_le16(out, 0U) != 0 ||
        abuf_push_le16(out, count) != 0 ||
        abuf_push_le16(out, count) != 0 ||
        abuf_push_le32(out, cd_size) != 0 ||
        abuf_push_le32(out, cd_off) != 0 ||
        abuf_push_le16(out, 0U) != 0) {
        return -1;
    }
    return 0;
}

static int zip_create_mem(const char *src_path, abuf_t *out, int *entries_out) {
    memset(out, 0, sizeof(*out));
    walk_item_t *items = NULL;
    int count = 0;
    if (collect_tree(src_path, &items, &count) != 0) return -1;
    if (count > 65535) { kfree(items); return -1; }

    zip_cd_meta_t *metas = (zip_cd_meta_t *)kzalloc(
        sizeof(zip_cd_meta_t) * (count > 0 ? (uint32_t)count : 1U));
    if (!metas) { kfree(items); return -1; }

    int rc = 0;
    uint16_t added = 0;
    for (int i = 0; i < count; i++) {
        if (items[i].is_dir) {
            char dname[ARCHIVE_NAME_MAX];
            size_t l = strlen(items[i].arc_path);
            if (l + 2 > sizeof(dname)) { rc = -1; break; }
            memcpy(dname, items[i].arc_path, l);
            dname[l] = '/';
            dname[l + 1] = '\0';
            if (zip_append_entry(out, &metas[added], dname, NULL, 0, 1, 1) != 0) {
                rc = -1;
                break;
            }
            added++;
        } else {
            uint8_t *fdata = NULL;
            uint32_t flen = 0;
            if (vfs_read_all(items[i].abs_path, &fdata, &flen) != 0) { rc = -1; break; }
            int zr = zip_append_entry(out, &metas[added], items[i].arc_path, fdata, flen, 0, 0);
            kfree(fdata);
            if (zr != 0) { rc = -1; break; }
            added++;
        }
    }

    if (rc == 0) rc = zip_finish(out, metas, added);
    kfree(metas);
    kfree(items);

    if (rc != 0) {
        abuf_free(out);
        return -1;
    }
    if (entries_out) *entries_out = (int)added;
    return 0;
}

/* --- Auto-naming helpers --- */
static void make_strip_ext_name(const char *src, const char *ext, char *out, size_t cap) {
    copy_name_trunc(out, cap, src);
    size_t len = strlen(out);
    if (ends_with_ci(out, ext)) {
        size_t elen = strlen(ext);
        if (len > elen) {
            out[len - elen] = '\0';
            return;
        }
    }
    if (ends_with_ci(out, ".tgz")) {
        out[len - 4] = '\0';
        if (strlen(out) + 5 <= cap) strcat(out, ".tar");
        return;
    }
    if (len + 5 <= cap) strcat(out, ".out");
}

static void make_append_ext_name(const char *src, const char *ext, char *out, size_t cap) {
    copy_name_trunc(out, cap, src);
    size_t len = strlen(out);
    size_t elen = strlen(ext);
    if (len + elen + 1 <= cap) strcat(out, ext);
}

/* --- Public API --- */
int archive_detect_format(const char *path) {
    if (!path || !path[0]) return ARCHIVE_FMT_UNKNOWN;
    if (ends_with_ci(path, ".tar.gz") || ends_with_ci(path, ".tgz")) return ARCHIVE_FMT_TAR_GZ;
    if (ends_with_ci(path, ".tar")) return ARCHIVE_FMT_TAR;
    if (ends_with_ci(path, ".gz"))  return ARCHIVE_FMT_GZ;
    if (ends_with_ci(path, ".zip")) return ARCHIVE_FMT_ZIP;
    if (ends_with_ci(path, ".rle")) return ARCHIVE_FMT_RLE;

    vfs_node_t *node = vfs_resolve_path(path);
    if (!node || !(node->flags & VFS_FILE) || !node->read) return ARCHIVE_FMT_UNKNOWN;

    uint8_t head[8];
    memset(head, 0, sizeof(head));
    if (node->length >= 4 && node->read(node, 0, 4, head) == 4) {
        if (head[0] == 'P' && head[1] == 'K' &&
            ((head[2] == 3 && head[3] == 4) || (head[2] == 5 && head[3] == 6))) {
            return ARCHIVE_FMT_ZIP;
        }
        if (head[0] == RLE_MAGIC_0 && head[1] == RLE_MAGIC_1 &&
            head[2] == RLE_MAGIC_2 && head[3] == RLE_MAGIC_3) {
            return ARCHIVE_FMT_RLE;
        }
        if (head[0] == 0x1f && head[1] == 0x8b) {
            return ARCHIVE_FMT_GZ;
        }
    }
    if (node->length >= 512) {
        uint8_t magic[6];
        if (node->read(node, 257, 5, magic) == 5 && memcmp(magic, "ustar", 5) == 0) {
            return ARCHIVE_FMT_TAR;
        }
    }
    return ARCHIVE_FMT_UNKNOWN;
}

int archive_list(const char *path, archive_entry_t *out, int max_entries) {
    int fmt = archive_detect_format(path);
    if (fmt == ARCHIVE_FMT_UNKNOWN) return -1;

    uint8_t *raw = NULL;
    uint32_t raw_len = 0;
    if (vfs_read_all(path, &raw, &raw_len) != 0) return -1;

    int count = -1;
    if (fmt == ARCHIVE_FMT_TAR) {
        count = tar_list_mem(raw, raw_len, out, max_entries);
    } else if (fmt == ARCHIVE_FMT_TAR_GZ) {
        uint8_t *tar = NULL;
        uint32_t tar_len = 0;
        if (pkg_gzip_decompress(raw, raw_len, &tar, &tar_len) == 0) {
            count = tar_list_mem(tar, tar_len, out, max_entries);
            kfree(tar);
        }
    } else if (fmt == ARCHIVE_FMT_ZIP) {
        count = zip_list_mem(raw, raw_len, out, max_entries);
    } else if (fmt == ARCHIVE_FMT_GZ) {
        if (raw_len >= 18U && raw[0] == 0x1f && raw[1] == 0x8b) {
            char name[ARCHIVE_PATH_MAX];
            make_strip_ext_name(path_basename(path), ".gz", name, sizeof(name));
            if (out && max_entries > 0) {
                copy_name_trunc(out[0].name, ARCHIVE_NAME_MAX, name);
                out[0].orig_size = rd_le32(raw + raw_len - 4U);
                out[0].comp_size = raw_len;
                out[0].is_dir = 0;
                out[0].method = 8;
            }
            count = 1;
        }
    } else if (fmt == ARCHIVE_FMT_RLE) {
        if (raw_len >= 8U && raw[0] == RLE_MAGIC_0 && raw[1] == RLE_MAGIC_1 &&
            raw[2] == RLE_MAGIC_2 && raw[3] == RLE_MAGIC_3) {
            char name[ARCHIVE_PATH_MAX];
            make_strip_ext_name(path_basename(path), ".rle", name, sizeof(name));
            if (out && max_entries > 0) {
                copy_name_trunc(out[0].name, ARCHIVE_NAME_MAX, name);
                out[0].orig_size = rd_le32(raw + 4U);
                out[0].comp_size = raw_len;
                out[0].is_dir = 0;
                out[0].method = 1;
            }
            count = 1;
        }
    }

    kfree(raw);
    return count;
}

int archive_extract(const char *archive_path, const char *dest_dir, char *msg_buf, size_t msg_cap) {
    if (!archive_path || !archive_path[0]) {
        arc_set_msg(msg_buf, msg_cap, "archive: missing path");
        return -1;
    }
    const char *dest = (dest_dir && dest_dir[0]) ? dest_dir : "/";
    int fmt = archive_detect_format(archive_path);
    if (fmt == ARCHIVE_FMT_UNKNOWN) {
        arc_set_msg(msg_buf, msg_cap, "archive: unknown format: %s", archive_path);
        return -1;
    }

    uint8_t *raw = NULL;
    uint32_t raw_len = 0;
    if (vfs_read_all(archive_path, &raw, &raw_len) != 0) {
        arc_set_msg(msg_buf, msg_cap, "archive: cannot read %s", archive_path);
        return -1;
    }

    int rc = -1;
    int files = 0, dirs = 0;
    if (fmt == ARCHIVE_FMT_TAR) {
        rc = tar_extract_mem(raw, raw_len, dest, &files, &dirs, msg_buf, msg_cap);
        if (rc == 0) arc_set_msg(msg_buf, msg_cap, "Extracted %d file(s), %d dir(s) to %s", files, dirs, dest);
    } else if (fmt == ARCHIVE_FMT_TAR_GZ) {
        uint8_t *tar = NULL;
        uint32_t tar_len = 0;
        if (pkg_gzip_decompress(raw, raw_len, &tar, &tar_len) != 0) {
            arc_set_msg(msg_buf, msg_cap, "archive: gzip decompress failed");
        } else {
            rc = tar_extract_mem(tar, tar_len, dest, &files, &dirs, msg_buf, msg_cap);
            kfree(tar);
            if (rc == 0) arc_set_msg(msg_buf, msg_cap, "Extracted %d file(s), %d dir(s) to %s", files, dirs, dest);
        }
    } else if (fmt == ARCHIVE_FMT_ZIP) {
        rc = zip_extract_mem(raw, raw_len, dest, &files, &dirs, msg_buf, msg_cap);
        if (rc == 0) arc_set_msg(msg_buf, msg_cap, "Extracted %d file(s), %d dir(s) to %s", files, dirs, dest);
    } else if (fmt == ARCHIVE_FMT_GZ) {
        uint8_t *out = NULL;
        uint32_t out_len = 0;
        if (pkg_gzip_decompress(raw, raw_len, &out, &out_len) != 0) {
            arc_set_msg(msg_buf, msg_cap, "archive: gzip decompress failed");
        } else {
            char name[ARCHIVE_PATH_MAX], full[ARCHIVE_PATH_MAX];
            make_strip_ext_name(path_basename(archive_path), ".gz", name, sizeof(name));
            pkg_ensure_dir(dest);
            if (join_path(full, sizeof(full), dest, name) == 0 &&
                vfs_write_all(full, out, out_len, 0644) == 0) {
                arc_set_msg(msg_buf, msg_cap, "Extracted %s (%u -> %u bytes)", full, raw_len, out_len);
                rc = 0;
            } else {
                arc_set_msg(msg_buf, msg_cap, "archive: write failed");
            }
            kfree(out);
        }
    } else if (fmt == ARCHIVE_FMT_RLE) {
        uint8_t *out = NULL;
        uint32_t out_len = 0;
        if (rle_decompress_mem(raw, raw_len, &out, &out_len) != 0) {
            arc_set_msg(msg_buf, msg_cap, "archive: RLE decompress failed");
        } else {
            char name[ARCHIVE_PATH_MAX], full[ARCHIVE_PATH_MAX];
            make_strip_ext_name(path_basename(archive_path), ".rle", name, sizeof(name));
            pkg_ensure_dir(dest);
            if (join_path(full, sizeof(full), dest, name) == 0 &&
                vfs_write_all(full, out, out_len, 0644) == 0) {
                arc_set_msg(msg_buf, msg_cap, "Extracted %s (%u -> %u bytes)", full, raw_len, out_len);
                rc = 0;
            } else {
                arc_set_msg(msg_buf, msg_cap, "archive: write failed");
            }
            kfree(out);
        }
    }

    kfree(raw);
    return rc;
}

int archive_create(const char *archive_path, const char *src_path, int format, char *msg_buf, size_t msg_cap) {
    if (!archive_path || !archive_path[0] || !src_path || !src_path[0]) {
        arc_set_msg(msg_buf, msg_cap, "archive: missing source or destination");
        return -1;
    }
    int fmt = (format > 0) ? format : archive_detect_format(archive_path);
    if (fmt == ARCHIVE_FMT_UNKNOWN) {
        arc_set_msg(msg_buf, msg_cap, "archive: unsupported format for %s", archive_path);
        return -1;
    }

    if (fmt == ARCHIVE_FMT_GZ)  return archive_gzip_file(src_path, archive_path, msg_buf, msg_cap);
    if (fmt == ARCHIVE_FMT_RLE) return archive_rle_compress_file(src_path, archive_path, msg_buf, msg_cap);

    int entries = 0;
    abuf_t out;
    memset(&out, 0, sizeof(out));

    if (fmt == ARCHIVE_FMT_TAR) {
        if (tar_create_mem(src_path, &out, &entries) != 0) {
            arc_set_msg(msg_buf, msg_cap, "archive: failed to create tar from %s", src_path);
            return -1;
        }
    } else if (fmt == ARCHIVE_FMT_TAR_GZ) {
        abuf_t tar;
        if (tar_create_mem(src_path, &tar, &entries) != 0) {
            arc_set_msg(msg_buf, msg_cap, "archive: failed to create tar from %s", src_path);
            return -1;
        }
        int gr = gzip_compress_mem(tar.data, tar.len, &out);
        uint32_t tar_len = tar.len;
        abuf_free(&tar);
        if (gr != 0) {
            arc_set_msg(msg_buf, msg_cap, "archive: gzip compress failed");
            return -1;
        }
        if (vfs_write_all(archive_path, out.data, out.len, 0644) != 0) {
            abuf_free(&out);
            arc_set_msg(msg_buf, msg_cap, "archive: write failed: %s", archive_path);
            return -1;
        }
        arc_set_msg(msg_buf, msg_cap, "Created %s (%d entries, %u -> %u bytes)",
                    archive_path, entries, tar_len, out.len);
        abuf_free(&out);
        return 0;
    } else if (fmt == ARCHIVE_FMT_ZIP) {
        if (zip_create_mem(src_path, &out, &entries) != 0) {
            arc_set_msg(msg_buf, msg_cap, "archive: failed to create zip from %s", src_path);
            return -1;
        }
    } else {
        arc_set_msg(msg_buf, msg_cap, "archive: unsupported format");
        return -1;
    }

    if (vfs_write_all(archive_path, out.data, out.len, 0644) != 0) {
        abuf_free(&out);
        arc_set_msg(msg_buf, msg_cap, "archive: write failed: %s", archive_path);
        return -1;
    }
    arc_set_msg(msg_buf, msg_cap, "Created %s (%d entries, %u bytes)", archive_path, entries, out.len);
    abuf_free(&out);
    return 0;
}

int archive_gzip_file(const char *src_path, const char *dst_path, char *msg_buf, size_t msg_cap) {
    if (!src_path || !src_path[0]) {
        arc_set_msg(msg_buf, msg_cap, "gzip: missing file");
        return -1;
    }
    char out_path[ARCHIVE_PATH_MAX];
    if (dst_path && dst_path[0]) copy_name_trunc(out_path, sizeof(out_path), dst_path);
    else make_append_ext_name(src_path, ".gz", out_path, sizeof(out_path));

    uint8_t *src = NULL;
    uint32_t src_len = 0;
    if (vfs_read_all(src_path, &src, &src_len) != 0) {
        arc_set_msg(msg_buf, msg_cap, "gzip: cannot read %s", src_path);
        return -1;
    }
    abuf_t gz;
    int rc = gzip_compress_mem(src, src_len, &gz);
    kfree(src);
    if (rc != 0) {
        arc_set_msg(msg_buf, msg_cap, "gzip: compression failed");
        return -1;
    }
    if (vfs_write_all(out_path, gz.data, gz.len, 0644) != 0) {
        abuf_free(&gz);
        arc_set_msg(msg_buf, msg_cap, "gzip: cannot write %s", out_path);
        return -1;
    }
    uint32_t pct = (src_len > 0) ? (uint32_t)(((uint64_t)gz.len * 100ULL) / src_len) : 100U;
    arc_set_msg(msg_buf, msg_cap, "gzip: %s -> %s (%u -> %u bytes, %u%%)",
                src_path, out_path, src_len, gz.len, pct);
    abuf_free(&gz);
    return 0;
}

int archive_gunzip_file(const char *src_path, const char *dst_path, char *msg_buf, size_t msg_cap) {
    if (!src_path || !src_path[0]) {
        arc_set_msg(msg_buf, msg_cap, "gunzip: missing file");
        return -1;
    }
    char out_path[ARCHIVE_PATH_MAX];
    if (dst_path && dst_path[0]) copy_name_trunc(out_path, sizeof(out_path), dst_path);
    else make_strip_ext_name(src_path, ".gz", out_path, sizeof(out_path));

    uint8_t *src = NULL;
    uint32_t src_len = 0;
    if (vfs_read_all(src_path, &src, &src_len) != 0) {
        arc_set_msg(msg_buf, msg_cap, "gunzip: cannot read %s", src_path);
        return -1;
    }
    uint8_t *out = NULL;
    uint32_t out_len = 0;
    int rc = pkg_gzip_decompress(src, src_len, &out, &out_len);
    kfree(src);
    if (rc != 0) {
        arc_set_msg(msg_buf, msg_cap, "gunzip: invalid or corrupt gzip stream");
        return -1;
    }
    if (vfs_write_all(out_path, out, out_len, 0644) != 0) {
        kfree(out);
        arc_set_msg(msg_buf, msg_cap, "gunzip: cannot write %s", out_path);
        return -1;
    }
    arc_set_msg(msg_buf, msg_cap, "gunzip: %s -> %s (%u -> %u bytes)",
                src_path, out_path, src_len, out_len);
    kfree(out);
    return 0;
}

int archive_rle_compress_file(const char *src_path, const char *dst_path, char *msg_buf, size_t msg_cap) {
    if (!src_path || !src_path[0]) {
        arc_set_msg(msg_buf, msg_cap, "rle: missing file");
        return -1;
    }
    char out_path[ARCHIVE_PATH_MAX];
    if (dst_path && dst_path[0]) copy_name_trunc(out_path, sizeof(out_path), dst_path);
    else make_append_ext_name(src_path, ".rle", out_path, sizeof(out_path));

    uint8_t *src = NULL;
    uint32_t src_len = 0;
    if (vfs_read_all(src_path, &src, &src_len) != 0) {
        arc_set_msg(msg_buf, msg_cap, "rle: cannot read %s", src_path);
        return -1;
    }
    abuf_t rle;
    int rc = rle_compress_mem(src, src_len, &rle);
    kfree(src);
    if (rc != 0) {
        arc_set_msg(msg_buf, msg_cap, "rle: compression failed");
        return -1;
    }
    if (vfs_write_all(out_path, rle.data, rle.len, 0644) != 0) {
        abuf_free(&rle);
        arc_set_msg(msg_buf, msg_cap, "rle: cannot write %s", out_path);
        return -1;
    }
    uint32_t pct = (src_len > 0) ? (uint32_t)(((uint64_t)rle.len * 100ULL) / src_len) : 100U;
    arc_set_msg(msg_buf, msg_cap, "rle: %s -> %s (%u -> %u bytes, %u%%)",
                src_path, out_path, src_len, rle.len, pct);
    abuf_free(&rle);
    return 0;
}

int archive_rle_decompress_file(const char *src_path, const char *dst_path, char *msg_buf, size_t msg_cap) {
    if (!src_path || !src_path[0]) {
        arc_set_msg(msg_buf, msg_cap, "rle: missing file");
        return -1;
    }
    char out_path[ARCHIVE_PATH_MAX];
    if (dst_path && dst_path[0]) copy_name_trunc(out_path, sizeof(out_path), dst_path);
    else make_strip_ext_name(src_path, ".rle", out_path, sizeof(out_path));

    uint8_t *src = NULL;
    uint32_t src_len = 0;
    if (vfs_read_all(src_path, &src, &src_len) != 0) {
        arc_set_msg(msg_buf, msg_cap, "rle: cannot read %s", src_path);
        return -1;
    }
    uint8_t *out = NULL;
    uint32_t out_len = 0;
    int rc = rle_decompress_mem(src, src_len, &out, &out_len);
    kfree(src);
    if (rc != 0) {
        arc_set_msg(msg_buf, msg_cap, "rle: invalid or corrupt MYR1 stream");
        return -1;
    }
    if (vfs_write_all(out_path, out, out_len, 0644) != 0) {
        kfree(out);
        arc_set_msg(msg_buf, msg_cap, "rle: cannot write %s", out_path);
        return -1;
    }
    arc_set_msg(msg_buf, msg_cap, "rle: %s -> %s (%u -> %u bytes)",
                src_path, out_path, src_len, out_len);
    kfree(out);
    return 0;
}

/* --- In-memory round-trip self-test --- */
int archive_selftest(void) {
    /* Build repetitive text sample (512 bytes) */
    const char *phrase = "MyOS archive selftest line: AAAABBBBCCCCDDDD 0123456789!\n";
    uint32_t plen = (uint32_t)strlen(phrase);
    uint32_t slen = 512U;
    uint8_t *sample = (uint8_t *)kmalloc(slen);
    if (!sample) return -1;
    for (uint32_t i = 0; i < slen; i++) sample[i] = (uint8_t)phrase[i % plen];

    int rc = 0;

    /* 1. RLE round-trip */
    abuf_t rle;
    uint8_t *dec = NULL;
    uint32_t dec_len = 0;
    if (rle_compress_mem(sample, slen, &rle) != 0 ||
        rle.len >= slen ||
        rle_decompress_mem(rle.data, rle.len, &dec, &dec_len) != 0 ||
        dec_len != slen || memcmp(dec, sample, slen) != 0) {
        kprintf("[ARCHIVE] selftest FAIL: RLE\n");
        abuf_free(&rle);
        if (dec) kfree(dec);
        kfree(sample);
        return -1;
    }
    uint32_t rle_sz = rle.len;
    abuf_free(&rle);
    kfree(dec);
    dec = NULL;

    /* 2. GZIP round-trip (must shrink via LZ77 + fixed Huffman) */
    abuf_t gz;
    if (gzip_compress_mem(sample, slen, &gz) != 0 ||
        gz.len < 18U || gz.data[0] != 0x1f || gz.data[1] != 0x8b || gz.len >= slen ||
        pkg_gzip_decompress(gz.data, gz.len, &dec, &dec_len) != 0 ||
        dec_len != slen || memcmp(dec, sample, slen) != 0) {
        kprintf("[ARCHIVE] selftest FAIL: gzip\n");
        abuf_free(&gz);
        if (dec) kfree(dec);
        kfree(sample);
        return -2;
    }
    uint32_t gz_sz = gz.len;
    abuf_free(&gz);
    kfree(dec);
    dec = NULL;

    /* 3. GZIP edge cases: empty + pseudo-random (exercises stored fallback) */
    if (gzip_compress_mem(sample, 0, &gz) != 0 ||
        pkg_gzip_decompress(gz.data, gz.len, &dec, &dec_len) != 0 || dec_len != 0) {
        kprintf("[ARCHIVE] selftest FAIL: gzip-empty\n");
        abuf_free(&gz);
        if (dec) kfree(dec);
        kfree(sample);
        return -3;
    }
    abuf_free(&gz);
    kfree(dec);
    dec = NULL;

    uint8_t rnd[256];
    uint32_t seed = 0x12345678U;
    for (uint32_t i = 0; i < sizeof(rnd); i++) {
        seed = seed * 1664525U + 1013904223U;
        rnd[i] = (uint8_t)(seed >> 24);
    }
    if (gzip_compress_mem(rnd, sizeof(rnd), &gz) != 0 ||
        pkg_gzip_decompress(gz.data, gz.len, &dec, &dec_len) != 0 ||
        dec_len != sizeof(rnd) || memcmp(dec, rnd, sizeof(rnd)) != 0) {
        kprintf("[ARCHIVE] selftest FAIL: gzip-random\n");
        abuf_free(&gz);
        if (dec) kfree(dec);
        kfree(sample);
        return -3;
    }
    abuf_free(&gz);
    kfree(dec);
    dec = NULL;

    /* 4. TAR.GZ (POSIX ustar) round-trip */
    abuf_t tar, tgz;
    memset(&tar, 0, sizeof(tar));
    memset(&tgz, 0, sizeof(tgz));
    if (tar_append_entry(&tar, "dir/", NULL, 0, 1) != 0 ||
        tar_append_entry(&tar, "dir/hello.txt", sample, slen, 0) != 0 ||
        abuf_push_zeros(&tar, 1024U) != 0 ||
        gzip_compress_mem(tar.data, tar.len, &tgz) != 0 ||
        pkg_gzip_decompress(tgz.data, tgz.len, &dec, &dec_len) != 0) {
        kprintf("[ARCHIVE] selftest FAIL: tar.gz\n");
        abuf_free(&tar);
        abuf_free(&tgz);
        if (dec) kfree(dec);
        kfree(sample);
        return -4;
    }
    archive_entry_t ents[4];
    int nent = tar_list_mem(dec, dec_len, ents, 4);
    if (nent != 2 || strcmp(ents[0].name, "dir") != 0 || !ents[0].is_dir ||
        strcmp(ents[1].name, "dir/hello.txt") != 0 || ents[1].orig_size != slen ||
        dec_len < 1024U + slen || memcmp(dec + 1024U, sample, slen) != 0) {
        kprintf("[ARCHIVE] selftest FAIL: tar.gz verify\n");
        rc = -4;
    }
    abuf_free(&tar);
    abuf_free(&tgz);
    kfree(dec);
    dec = NULL;
    if (rc != 0) { kfree(sample); return rc; }

    /* 5. ZIP round-trip (method 0 store + method 8 deflate) */
    abuf_t zip;
    memset(&zip, 0, sizeof(zip));
    zip_cd_meta_t metas[2];
    memset(metas, 0, sizeof(metas));
    if (zip_append_entry(&zip, &metas[0], "store.bin", rnd, sizeof(rnd), 0, 1) != 0 ||
        zip_append_entry(&zip, &metas[1], "deflate.txt", sample, slen, 0, 0) != 0 ||
        zip_finish(&zip, metas, 2) != 0 ||
        metas[0].method != 0 || metas[1].method != 8) {
        kprintf("[ARCHIVE] selftest FAIL: zip create\n");
        abuf_free(&zip);
        kfree(sample);
        return -5;
    }

    int zcnt = zip_list_mem(zip.data, zip.len, ents, 4);
    uint8_t *z0 = NULL, *z1 = NULL;
    uint32_t z0_len = 0, z1_len = 0;
    if (zcnt != 2 ||
        zip_extract_entry_mem(zip.data, zip.len, metas[0].local_off, 0,
                              metas[0].crc, metas[0].comp_size, metas[0].orig_size,
                              &z0, &z0_len) != 0 ||
        zip_extract_entry_mem(zip.data, zip.len, metas[1].local_off, 8,
                              metas[1].crc, metas[1].comp_size, metas[1].orig_size,
                              &z1, &z1_len) != 0 ||
        z0_len != sizeof(rnd) || memcmp(z0, rnd, sizeof(rnd)) != 0 ||
        z1_len != slen || memcmp(z1, sample, slen) != 0) {
        kprintf("[ARCHIVE] selftest FAIL: zip verify\n");
        rc = -5;
    }
    uint32_t zip_defl_sz = metas[1].comp_size;
    if (z0) kfree(z0);
    if (z1) kfree(z1);
    abuf_free(&zip);
    kfree(sample);

    if (rc == 0) {
        kprintf("[ARCHIVE] selftest PASS (src=%u, rle=%u, gz=%u, zip_defl=%u)\n",
                slen, rle_sz, gz_sz, zip_defl_sz);
    }
    return rc;
}
