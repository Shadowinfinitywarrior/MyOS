#include "pkg.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "heap.h"
#include "../fs/vfs.h"
#include "../fs/ramfs.h"
#include "../gui/desktop.h"

/* --- ar archive format --- */
#define ARMAG  "!<arch>\n"
#define SARMAG 8

typedef struct {
    char name[16];
    char timestamp[12];
    char uid[6];
    char gid[6];
    char mode[8];
    char size[10];
    char fmag[2];
} PACKED ar_hdr_t;

/* --- tar archive format (ustar / GNU tar) --- */
#define TMAGIC  "ustar"
#define TMAGLEN 6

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
} PACKED tar_hdr_t;

/* --- gzip header --- */
typedef struct {
    uint8_t id1, id2;       /* 0x1f, 0x8b */
    uint8_t cm;             /* compression method (8 = deflate) */
    uint8_t flg;            /* flags */
    uint32_t mtime;         /* modification time */
    uint8_t xfl;            /* extra flags */
    uint8_t os;             /* OS */
} PACKED gzip_hdr_t;

#define PKG_MAX_INFLATE_BYTES (32U * 1024U * 1024U)
#define PKG_STATUS_BUF_MAX    8192U

static deb_package_t g_pkg_repo[PKG_MAX_COUNT];
static int g_pkg_count = 0;

static const char *dpkg_status_path = "/var/lib/dpkg/status";
static const char *apt_cache_dir    = "/var/cache/apt/archives";

/* --- bounded output buffer formatting helper --- */
static void pkg_buf_putc(char *out_buf, size_t max_len, size_t *pos, char c) {
    if (*pos + 1 < max_len) {
        out_buf[*pos] = c;
        (*pos)++;
    }
}

static void pkg_buf_put_u64(char *out_buf, size_t max_len, size_t *pos,
                            unsigned long long n, unsigned int base) {
    const char *digits = "0123456789abcdef";
    char tmp[32];
    int i = 0;
    if (n == 0) {
        tmp[i++] = '0';
    }
    while (n > 0 && i < (int)sizeof(tmp)) {
        tmp[i++] = digits[n % base];
        n /= base;
    }
    while (i > 0) {
        pkg_buf_putc(out_buf, max_len, pos, tmp[--i]);
    }
}

static void pkg_buf_printf(char *out_buf, size_t max_len, const char *fmt, ...) {
    if (!out_buf || max_len == 0 || !fmt) return;
    size_t pos = strlen(out_buf);
    if (pos >= max_len - 1) {
        out_buf[max_len - 1] = '\0';
        return;
    }

    __builtin_va_list args;
    __builtin_va_start(args, fmt);
    while (*fmt && pos + 1 < max_len) {
        if (*fmt != '%') {
            pkg_buf_putc(out_buf, max_len, &pos, *fmt++);
            continue;
        }
        fmt++;
        int left_align = 0;
        size_t width = 0;
        if (*fmt == '-') {
            left_align = 1;
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (size_t)(*fmt - '0');
            fmt++;
        }
        int is_long = 0;
        while (*fmt == 'l' || *fmt == 'z' || *fmt == 't') {
            is_long = 1;
            fmt++;
        }
        char spec = *fmt;
        if (spec == '\0') {
            pkg_buf_putc(out_buf, max_len, &pos, '%');
            break;
        }
        switch (spec) {
            case 's': {
                const char *s = __builtin_va_arg(args, const char *);
                if (!s) s = "(null)";
                size_t len = strlen(s);
                size_t pad = (width > len) ? (width - len) : 0;
                if (!left_align) {
                    for (size_t i = 0; i < pad; i++) pkg_buf_putc(out_buf, max_len, &pos, ' ');
                }
                while (*s && pos + 1 < max_len) pkg_buf_putc(out_buf, max_len, &pos, *s++);
                if (left_align) {
                    for (size_t i = 0; i < pad; i++) pkg_buf_putc(out_buf, max_len, &pos, ' ');
                }
                break;
            }
            case 'd':
            case 'i': {
                long long v = is_long ? __builtin_va_arg(args, long long)
                                      : (long long)__builtin_va_arg(args, int);
                if (v < 0) {
                    pkg_buf_putc(out_buf, max_len, &pos, '-');
                    unsigned long long uv = (unsigned long long)(-(v + 1)) + 1ULL;
                    pkg_buf_put_u64(out_buf, max_len, &pos, uv, 10);
                } else {
                    pkg_buf_put_u64(out_buf, max_len, &pos, (unsigned long long)v, 10);
                }
                break;
            }
            case 'u': {
                unsigned long long v = is_long
                    ? __builtin_va_arg(args, unsigned long long)
                    : (unsigned long long)__builtin_va_arg(args, unsigned int);
                pkg_buf_put_u64(out_buf, max_len, &pos, v, 10);
                break;
            }
            case 'c': {
                char c = (char)__builtin_va_arg(args, int);
                pkg_buf_putc(out_buf, max_len, &pos, c);
                break;
            }
            case '%':
                pkg_buf_putc(out_buf, max_len, &pos, '%');
                break;
            default:
                pkg_buf_putc(out_buf, max_len, &pos, '%');
                pkg_buf_putc(out_buf, max_len, &pos, spec);
                break;
        }
        fmt++;
    }
    __builtin_va_end(args);
    out_buf[pos] = '\0';
}

/* --- VFS directory/file helpers (works on both NovaFS and ramfs) --- */
void pkg_ensure_dir(const char *path) {
    vfs_node_t *root = vfs_resolve_path("/");
    if (!root || !path) return;

    char tmp[256];
    strncpy(tmp, path, sizeof(tmp) - 1);
    tmp[sizeof(tmp) - 1] = '\0';

    char *p = tmp;
    while (*p == '/') p++;

    vfs_node_t *cur = root;
    while (*p) {
        if (cur->mount) cur = cur->mount;

        char *slash = strchr(p, '/');
        if (slash) *slash = '\0';

        if (p[0] != '\0' && strcmp(p, ".") != 0) {
            vfs_node_t *next = cur->finddir ? cur->finddir(cur, p) : NULL;
            if (!next) {
                if (cur->mkdir) {
                    cur->mkdir(cur, p, 0755);
                    next = cur->finddir ? cur->finddir(cur, p) : NULL;
                } else if (cur->finddir == ramfs_finddir) {
                    next = ramfs_create_dir(cur, p);
                }
            }
            if (!next) break;
            if (next->mount) next = next->mount;
            cur = next;
        }

        if (!slash) break;
        p = slash + 1;
        while (*p == '/') p++;
    }
}

static void vfs_ensure_dir(const char *path) {
    pkg_ensure_dir(path);
}

vfs_node_t *pkg_vfs_create_file(vfs_node_t *dir, const char *name, uint32_t mode) {
    if (!dir || !(dir->flags & VFS_DIRECTORY) || !name || !name[0]) return NULL;
    if (dir->mount) dir = dir->mount;

    vfs_node_t *existing = dir->finddir ? dir->finddir(dir, name) : NULL;
    if (existing) return existing;

    if (dir->create) {
        if (dir->create(dir, name, mode) == 0 && dir->finddir) {
            return dir->finddir(dir, name);
        }
        return NULL;
    }
    if (dir->finddir == ramfs_finddir) {
        return ramfs_create_file(dir, name);
    }
    return NULL;
}

void pkg_vfs_set_length(vfs_node_t *file, uint32_t len) {
    if (!file) return;
    if (file->truncate) {
        file->truncate(file, len);
    } else if (file->read == ramfs_read && file->length > len) {
        ramfs_node_t *rn = (ramfs_node_t *)file;
        rn->size = len;
        rn->vfs.length = len;
    }
}

/* --- ar parsing helpers --- */
static bool ar_parse_size(const char *s, uint32_t *out_size) {
    uint64_t val = 0;
    int i = 0;
    while (i < 10 && s[i] == ' ') i++;
    if (i >= 10 || s[i] < '0' || s[i] > '9') return false;
    for (; i < 10 && s[i] >= '0' && s[i] <= '9'; i++) {
        val = val * 10ULL + (uint64_t)(s[i] - '0');
        if (val > 0xFFFFFFFFULL) return false;
    }
    for (; i < 10; i++) {
        if (s[i] != ' ' && s[i] != '\0') return false;
    }
    *out_size = (uint32_t)val;
    return true;
}

static void ar_trim_name(char *dst, const char *src, int len) {
    int i = 0;
    for (; i < len && src[i] && src[i] != '/' && src[i] != ' '; i++) {
        dst[i] = src[i];
    }
    dst[i] = '\0';
}

/* --- tar parsing helpers --- */
static bool tar_parse_octal(const char *s, int len, uint64_t *out_val) {
    uint64_t val = 0;
    int i = 0;
    while (i < len && (s[i] == ' ' || s[i] == '\0')) i++;
    if (i >= len) {
        *out_val = 0;
        return true;
    }
    for (; i < len && s[i] != ' ' && s[i] != '\0'; i++) {
        if (s[i] < '0' || s[i] > '7') return false;
        if (val > (0xFFFFFFFFFFFFFFFFULL >> 3)) return false;
        val = (val << 3) | (uint64_t)(s[i] - '0');
    }
    *out_val = val;
    return true;
}

static bool tar_is_valid(const tar_hdr_t *hdr) {
    return hdr->magic[0] == 'u' && hdr->magic[1] == 's' &&
           hdr->magic[2] == 't' && hdr->magic[3] == 'a' &&
           hdr->magic[4] == 'r';
}

static void copy_fixed_str(char *dst, size_t dst_cap, const char *src, size_t src_len) {
    size_t i = 0;
    while (i < src_len && i + 1 < dst_cap && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

/* Normalize a ustar path into "/a/b/c", stripping leading "./", "/", trailing "/",
 * and rejecting ".." traversal components. Returns 0 on success, -1 on error. */
static int tar_normalize_path(const tar_hdr_t *hdr, char *out, size_t out_cap) {
    if (!hdr || !out || out_cap < 2) return -1;

    char prefix[156];
    char name[101];
    copy_fixed_str(prefix, sizeof(prefix), hdr->prefix, sizeof(hdr->prefix));
    copy_fixed_str(name, sizeof(name), hdr->name, sizeof(hdr->name));

    char raw[260];
    if (prefix[0] != '\0') {
        size_t plen = strlen(prefix);
        if (prefix[plen - 1] == '/') {
            snprintf(raw, sizeof(raw), "%s%s", prefix, name);
        } else {
            snprintf(raw, sizeof(raw), "%s/%s", prefix, name);
        }
    } else {
        strncpy(raw, name, sizeof(raw) - 1);
        raw[sizeof(raw) - 1] = '\0';
    }

    size_t opos = 0;
    out[opos++] = '/';
    out[opos] = '\0';

    char *p = raw;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;

        char *start = p;
        while (*p && *p != '/') p++;
        size_t seg_len = (size_t)(p - start);

        if (seg_len == 1 && start[0] == '.') {
            continue;
        }
        if (seg_len == 2 && start[0] == '.' && start[1] == '.') {
            return -1; /* reject path traversal */
        }

        if (opos > 1) {
            if (opos + 1 >= out_cap) return -1;
            out[opos++] = '/';
        }
        if (opos + seg_len >= out_cap) return -1;
        memcpy(out + opos, start, seg_len);
        opos += seg_len;
        out[opos] = '\0';
    }

    return 0;
}

static bool has_gzip_magic(const uint8_t *src, uint32_t src_len) {
    return src && src_len >= 2 && src[0] == 0x1f && src[1] == 0x8b;
}

static bool ends_with(const char *s, const char *suffix) {
    if (!s || !suffix) return false;
    size_t slen = strlen(s);
    size_t xlen = strlen(suffix);
    if (xlen > slen) return false;
    return strcmp(s + (slen - xlen), suffix) == 0;
}

/* --- IEEE 802.3 CRC32 (bitwise, no static table) --- */
uint32_t pkg_crc32(const uint8_t *data, uint32_t len) {
    uint32_t crc = 0xFFFFFFFFU;
    for (uint32_t i = 0; i < len; i++) {
        crc ^= (uint32_t)data[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = (uint32_t)(-(int32_t)(crc & 1U));
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

/* --- RFC 1951 DEFLATE inflate (stored + fixed Huffman + dynamic Huffman) --- */
#define INF_MAXBITS   15
#define INF_MAXLCODES 288
#define INF_MAXDCODES 32
#define INF_FIXLCODES 288

typedef struct {
    const uint8_t *in;
    uint32_t in_len;
    uint32_t in_pos;
    uint32_t bitbuf;
    int bitcnt;

    uint8_t *out;
    uint32_t out_len;
    uint32_t out_cap;
} inf_state_t;

typedef struct {
    uint16_t count[INF_MAXBITS + 1];
    uint16_t symbol[INF_MAXLCODES];
} inf_huff_t;

static int inf_bits(inf_state_t *s, int need) {
    uint32_t val = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->in_pos >= s->in_len) return -1;
        val |= ((uint32_t)s->in[s->in_pos++]) << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = val >> need;
    s->bitcnt -= need;
    return (int)(val & ((1U << need) - 1U));
}

static int inf_reserve(inf_state_t *s, uint32_t add) {
    if (add > PKG_MAX_INFLATE_BYTES || s->out_len > PKG_MAX_INFLATE_BYTES - add) {
        return -1;
    }
    uint32_t need = s->out_len + add;
    if (need <= s->out_cap) return 0;

    uint32_t new_cap = s->out_cap ? s->out_cap : 1024U;
    while (new_cap < need) {
        if (new_cap >= PKG_MAX_INFLATE_BYTES / 2U) {
            new_cap = PKG_MAX_INFLATE_BYTES;
            break;
        }
        new_cap *= 2U;
    }
    if (new_cap < need) return -1;

    uint8_t *new_out = (uint8_t *)kmalloc(new_cap);
    if (!new_out) return -1;
    if (s->out && s->out_len > 0) {
        memcpy(new_out, s->out, s->out_len);
    }
    if (s->out) kfree(s->out);
    s->out = new_out;
    s->out_cap = new_cap;
    return 0;
}

static int inf_construct(inf_huff_t *h, const int16_t *length, int n) {
    int offs[INF_MAXBITS + 1];
    for (int len = 0; len <= INF_MAXBITS; len++) h->count[len] = 0;
    for (int sym = 0; sym < n; sym++) {
        if (length[sym] < 0 || length[sym] > INF_MAXBITS) return -1;
        h->count[length[sym]]++;
    }
    if (h->count[0] == n) return 0;

    int left = 1;
    for (int len = 1; len <= INF_MAXBITS; len++) {
        left <<= 1;
        left -= (int)h->count[len];
        if (left < 0) return -1; /* over-subscribed */
    }

    offs[1] = 0;
    for (int len = 1; len < INF_MAXBITS; len++) {
        offs[len + 1] = offs[len] + (int)h->count[len];
    }
    for (int sym = 0; sym < n; sym++) {
        if (length[sym] != 0) {
            h->symbol[offs[length[sym]]++] = (uint16_t)sym;
        }
    }
    return left;
}

static int inf_decode(inf_state_t *s, const inf_huff_t *h) {
    int code = 0;
    int first = 0;
    int index = 0;
    for (int len = 1; len <= INF_MAXBITS; len++) {
        int bit = inf_bits(s, 1);
        if (bit < 0) return -1;
        code |= bit;
        int count = (int)h->count[len];
        if (code - count < first) {
            return (int)h->symbol[index + (code - first)];
        }
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static int inf_stored(inf_state_t *s) {
    s->bitbuf = 0;
    s->bitcnt = 0;
    if (s->in_len - s->in_pos < 4U) return -1;
    uint16_t len  = (uint16_t)s->in[s->in_pos]     | ((uint16_t)s->in[s->in_pos + 1] << 8);
    uint16_t nlen = (uint16_t)s->in[s->in_pos + 2] | ((uint16_t)s->in[s->in_pos + 3] << 8);
    s->in_pos += 4;
    if ((len ^ nlen) != 0xFFFFU) return -1;
    if (len > s->in_len - s->in_pos) return -1;
    if (len > 0) {
        if (inf_reserve(s, len) != 0) return -1;
        memcpy(s->out + s->out_len, s->in + s->in_pos, len);
        s->out_len += len;
        s->in_pos += len;
    }
    return 0;
}

static int inf_codes(inf_state_t *s, const inf_huff_t *lencode, const inf_huff_t *distcode) {
    static const uint16_t lens[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static const uint8_t lext[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static const uint16_t dists[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
        8193, 12289, 16385, 24577
    };
    static const uint8_t dext[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };

    for (;;) {
        int sym = inf_decode(s, lencode);
        if (sym < 0) return -1;
        if (sym < 256) {
            if (inf_reserve(s, 1) != 0) return -1;
            s->out[s->out_len++] = (uint8_t)sym;
        } else if (sym == 256) {
            return 0;
        } else {
            sym -= 257;
            if (sym >= 29) return -1;
            int extra = lext[sym] ? inf_bits(s, lext[sym]) : 0;
            if (extra < 0) return -1;
            uint32_t match_len = (uint32_t)lens[sym] + (uint32_t)extra;

            int dsym = inf_decode(s, distcode);
            if (dsym < 0 || dsym >= 30) return -1;
            int dextra = dext[dsym] ? inf_bits(s, dext[dsym]) : 0;
            if (dextra < 0) return -1;
            uint32_t dist = (uint32_t)dists[dsym] + (uint32_t)dextra;
            if (dist == 0 || dist > s->out_len) return -1;

            if (inf_reserve(s, match_len) != 0) return -1;
            for (uint32_t k = 0; k < match_len; k++) {
                s->out[s->out_len] = s->out[s->out_len - dist];
                s->out_len++;
            }
        }
    }
}

static int inf_fixed(inf_state_t *s) {
    int16_t lengths[INF_FIXLCODES];
    inf_huff_t lencode, distcode;
    int sym = 0;
    for (; sym < 144; sym++) lengths[sym] = 8;
    for (; sym < 256; sym++) lengths[sym] = 9;
    for (; sym < 280; sym++) lengths[sym] = 7;
    for (; sym < 288; sym++) lengths[sym] = 8;
    if (inf_construct(&lencode, lengths, 288) < 0) return -1;

    for (sym = 0; sym < 32; sym++) lengths[sym] = 5;
    if (inf_construct(&distcode, lengths, 32) < 0) return -1;

    return inf_codes(s, &lencode, &distcode);
}

static int inf_dynamic(inf_state_t *s) {
    static const uint8_t order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };
    int16_t lengths[INF_MAXLCODES + INF_MAXDCODES];
    inf_huff_t lencode, distcode;

    int nlen  = inf_bits(s, 5);
    int ndist = inf_bits(s, 5);
    int ncode = inf_bits(s, 4);
    if (nlen < 0 || ndist < 0 || ncode < 0) return -1;
    nlen  += 257;
    ndist += 1;
    ncode += 4;
    if (nlen > 286 || ndist > 30) return -1;

    for (int i = 0; i < 19; i++) lengths[i] = 0;
    for (int i = 0; i < ncode; i++) {
        int b = inf_bits(s, 3);
        if (b < 0) return -1;
        lengths[order[i]] = (int16_t)b;
    }
    if (inf_construct(&lencode, lengths, 19) < 0) return -1;

    int idx = 0;
    while (idx < nlen + ndist) {
        int sym = inf_decode(s, &lencode);
        if (sym < 0) return -1;
        if (sym < 16) {
            lengths[idx++] = (int16_t)sym;
        } else {
            int16_t val = 0;
            int rep = 0;
            if (sym == 16) {
                if (idx == 0) return -1;
                val = lengths[idx - 1];
                int extra = inf_bits(s, 2);
                if (extra < 0) return -1;
                rep = 3 + extra;
            } else if (sym == 17) {
                int extra = inf_bits(s, 3);
                if (extra < 0) return -1;
                rep = 3 + extra;
            } else if (sym == 18) {
                int extra = inf_bits(s, 7);
                if (extra < 0) return -1;
                rep = 11 + extra;
            } else {
                return -1;
            }
            if (idx + rep > nlen + ndist) return -1;
            while (rep-- > 0) lengths[idx++] = val;
        }
    }

    if (lengths[256] == 0) return -1;
    if (inf_construct(&lencode, lengths, nlen) < 0) return -1;
    if (inf_construct(&distcode, lengths + nlen, ndist) < 0) return -1;

    return inf_codes(s, &lencode, &distcode);
}

int pkg_inflate_raw(const uint8_t *src, uint32_t src_len,
                    uint32_t hint_out_len,
                    uint8_t **dst_out, uint32_t *dst_len) {
    if (!src || !dst_out || !dst_len) return -1;

    inf_state_t st;
    memset(&st, 0, sizeof(st));
    st.in = src;
    st.in_len = src_len;
    st.out_cap = (hint_out_len > 0 && hint_out_len <= PKG_MAX_INFLATE_BYTES)
                 ? hint_out_len
                 : (src_len * 2U + 512U);
    if (st.out_cap > PKG_MAX_INFLATE_BYTES) st.out_cap = PKG_MAX_INFLATE_BYTES;
    if (st.out_cap == 0) st.out_cap = 64U;
    st.out = (uint8_t *)kmalloc(st.out_cap);
    if (!st.out) return -1;

    int err = 0;
    int last = 0;
    do {
        last = inf_bits(&st, 1);
        int btype = inf_bits(&st, 2);
        if (last < 0 || btype < 0) {
            err = -1;
            break;
        }
        if (btype == 0) {
            err = inf_stored(&st);
        } else if (btype == 1) {
            err = inf_fixed(&st);
        } else if (btype == 2) {
            err = inf_dynamic(&st);
        } else {
            err = -1;
        }
    } while (!err && !last);

    if (err != 0) {
        kfree(st.out);
        return -1;
    }

    *dst_out = st.out;
    *dst_len = st.out_len;
    return 0;
}

int pkg_gzip_decompress(const uint8_t *src, uint32_t src_len,
                        uint8_t **dst_out, uint32_t *dst_len) {
    if (!src || !dst_out || !dst_len || src_len < 18U) return -1;
    const gzip_hdr_t *hdr = (const gzip_hdr_t *)src;
    if (hdr->id1 != 0x1f || hdr->id2 != 0x8b || hdr->cm != 8) return -1;

    uint32_t offset = 10U;
    if (hdr->flg & 4U) { /* FEXTRA */
        if (offset + 2U > src_len) return -1;
        uint32_t xlen = (uint32_t)src[offset] | ((uint32_t)src[offset + 1] << 8);
        offset += 2U;
        if (xlen > src_len - offset) return -1;
        offset += xlen;
    }
    if (hdr->flg & 8U) { /* FNAME */
        while (offset < src_len && src[offset] != 0) offset++;
        if (offset >= src_len) return -1;
        offset++;
    }
    if (hdr->flg & 16U) { /* FCOMMENT */
        while (offset < src_len && src[offset] != 0) offset++;
        if (offset >= src_len) return -1;
        offset++;
    }
    if (hdr->flg & 2U) { /* FHCRC */
        if (offset + 2U > src_len) return -1;
        offset += 2U;
    }
    if (offset + 8U > src_len) return -1;

    uint32_t data_len = src_len - offset - 8U;
    uint32_t expected_crc   = read_le32(src + src_len - 8U);
    uint32_t expected_isize = read_le32(src + src_len - 4U);

    uint8_t *out = NULL;
    uint32_t out_len = 0;
    if (pkg_inflate_raw(src + offset, data_len, expected_isize, &out, &out_len) != 0) {
        return -1;
    }

    if (out_len != expected_isize || pkg_crc32(out, out_len) != expected_crc) {
        kfree(out);
        return -1;
    }

    *dst_out = out;
    *dst_len = out_len;
    return 0;
}

static int gzip_decompress(const uint8_t *src, uint32_t src_len,
                           uint8_t **dst_out, uint32_t *dst_len) {
    return pkg_gzip_decompress(src, src_len, dst_out, dst_len);
}

/* --- Debian control file metadata parser --- */
static void trim_trailing_ws(char *s) {
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
                       s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = '\0';
    }
}

static void parse_control_field(const char *line, size_t line_len,
                                const char *key, char *dst, size_t dst_cap) {
    size_t klen = strlen(key);
    if (line_len <= klen || strncmp(line, key, klen) != 0) return;
    size_t vlen = line_len - klen;
    if (vlen >= dst_cap) vlen = dst_cap - 1;
    memcpy(dst, line + klen, vlen);
    dst[vlen] = '\0';
    trim_trailing_ws(dst);
}

static void deb_parse_control_text(const char *text, uint32_t len, deb_package_t *meta) {
    if (!text || len == 0 || !meta) return;
    uint32_t pos = 0;
    while (pos < len) {
        uint32_t start = pos;
        while (pos < len && text[pos] != '\n' && text[pos] != '\0') pos++;
        uint32_t l_len = pos - start;
        if (pos < len && text[pos] == '\n') pos++;
        if (l_len == 0) continue;

        const char *line = text + start;
        if (line[0] == ' ' || line[0] == '\t') continue; /* skip multi-line continuation */

        parse_control_field(line, l_len, "Package: ",      meta->name,        sizeof(meta->name));
        parse_control_field(line, l_len, "Version: ",      meta->version,     sizeof(meta->version));
        parse_control_field(line, l_len, "Architecture: ", meta->arch,        sizeof(meta->arch));
        parse_control_field(line, l_len, "Section: ",      meta->section,     sizeof(meta->section));
        parse_control_field(line, l_len, "Maintainer: ",   meta->maintainer,  sizeof(meta->maintainer));
        parse_control_field(line, l_len, "Description: ",  meta->description, sizeof(meta->description));

        if (l_len > 16 && strncmp(line, "Installed-Size: ", 16) == 0) {
            uint32_t sz = 0;
            for (uint32_t i = 16; i < l_len && line[i] >= '0' && line[i] <= '9'; i++) {
                sz = sz * 10U + (uint32_t)(line[i] - '0');
            }
            meta->installed_size = sz;
        }
    }
}

static void deb_parse_control_tar(const uint8_t *data, uint32_t data_len,
                                  const char *member_name, deb_package_t *meta) {
    uint8_t *tar_data = NULL;
    uint32_t tar_len = 0;
    bool need_free = false;

    if (has_gzip_magic(data, data_len) || ends_with(member_name, ".gz")) {
        if (gzip_decompress(data, data_len, &tar_data, &tar_len) != 0) {
            kprintf("[PKG] control.tar.gz: decompression failed\n");
            return;
        }
        need_free = true;
    } else if (strcmp(member_name, "control.tar") == 0) {
        tar_data = (uint8_t *)data;
        tar_len = data_len;
    } else {
        kprintf("[PKG] control archive %s compression not supported\n", member_name);
        return;
    }

    uint32_t toff = 0;
    while (toff + 512U <= tar_len) {
        tar_hdr_t *th = (tar_hdr_t *)(tar_data + toff);
        if (th->name[0] == '\0') break;
        if (!tar_is_valid(th)) {
            toff += 512U;
            continue;
        }

        uint64_t fsize64 = 0;
        if (!tar_parse_octal(th->size, 12, &fsize64)) break;
        uint32_t data_off = toff + 512U;
        if (fsize64 > (uint64_t)(tar_len - data_off)) break;

        char norm[256];
        if (tar_normalize_path(th, norm, sizeof(norm)) == 0 && strcmp(norm, "/control") == 0) {
            deb_parse_control_text((const char *)(tar_data + data_off), (uint32_t)fsize64, meta);
            break;
        }

        uint64_t padded = (fsize64 + 511ULL) & ~511ULL;
        if (padded > (uint64_t)(tar_len - data_off)) break;
        toff = data_off + (uint32_t)padded;
    }

    if (need_free) kfree(tar_data);
}

/* --- .deb installation --- */
static int deb_extract_data_tar(const uint8_t *data, uint32_t data_len,
                                const char *member_name, char *out_buf, size_t max_len) {
    uint8_t *tar_data = NULL;
    uint32_t tar_len = 0;
    bool need_free = false;

    if (has_gzip_magic(data, data_len) || ends_with(member_name, ".gz")) {
        if (gzip_decompress(data, data_len, &tar_data, &tar_len) != 0) {
            pkg_buf_printf(out_buf, max_len, "dpkg: failed to decompress %s\n", member_name);
            return -1;
        }
        need_free = true;
        kprintf("[PKG] Decompressed %s (%u -> %u bytes)\n", member_name, data_len, tar_len);
    } else if (strcmp(member_name, "data.tar") == 0) {
        tar_data = (uint8_t *)data;
        tar_len = data_len;
    } else {
        pkg_buf_printf(out_buf, max_len, "dpkg: unsupported archive compression: %s\n", member_name);
        return -1;
    }

    uint32_t offset = 0;
    int files_extracted = 0;
    int write_errors = 0;

    while (offset + 512U <= tar_len) {
        tar_hdr_t *hdr = (tar_hdr_t *)(tar_data + offset);

        if (hdr->name[0] == '\0') {
            break; /* End of archive */
        }
        if (!tar_is_valid(hdr)) {
            offset += 512U;
            continue;
        }

        uint64_t file_size64 = 0;
        if (!tar_parse_octal(hdr->size, 12, &file_size64)) {
            pkg_buf_printf(out_buf, max_len, "dpkg: corrupt tar entry size\n");
            if (need_free) kfree(tar_data);
            return -1;
        }

        uint32_t data_offset = offset + 512U;
        if (file_size64 > (uint64_t)(tar_len - data_offset)) {
            pkg_buf_printf(out_buf, max_len, "dpkg: truncated tar archive\n");
            if (need_free) kfree(tar_data);
            return -1;
        }

        uint32_t file_size = (uint32_t)file_size64;
        uint64_t padded64 = (file_size64 + 511ULL) & ~511ULL;

        char full_path[256];
        if (tar_normalize_path(hdr, full_path, sizeof(full_path)) != 0) {
            pkg_buf_printf(out_buf, max_len, "dpkg: rejected unsafe path in archive\n");
            if (need_free) kfree(tar_data);
            return -1;
        }

        if (hdr->typeflag == '0' || hdr->typeflag == '\0') { /* Regular file */
            uint64_t mode64 = 0644;
            tar_parse_octal(hdr->mode, 8, &mode64);
            uint32_t file_mode = (uint32_t)(mode64 & 0777ULL);
            if (file_mode == 0) file_mode = 0644;

            char parent_path[256];
            const char *base_name = NULL;
            char *slash = strrchr(full_path, '/');
            if (!slash) {
                write_errors++;
            } else if (slash == full_path) {
                parent_path[0] = '/';
                parent_path[1] = '\0';
                base_name = slash + 1;
            } else {
                size_t plen = (size_t)(slash - full_path);
                if (plen >= sizeof(parent_path)) plen = sizeof(parent_path) - 1;
                memcpy(parent_path, full_path, plen);
                parent_path[plen] = '\0';
                base_name = slash + 1;
                vfs_ensure_dir(parent_path);
            }

            if (base_name && base_name[0] != '\0') {
                vfs_node_t *dir = vfs_resolve_path(parent_path);
                vfs_node_t *file = pkg_vfs_create_file(dir, base_name, file_mode);
                if (file && file->write) {
                    if (file_size > 0) {
                        int wr = file->write(file, 0, file_size, tar_data + data_offset);
                        if (wr != (int)file_size) {
                            kprintf("[PKG] write failed: %s\n", full_path);
                            write_errors++;
                        } else {
                            pkg_vfs_set_length(file, file_size);
                            files_extracted++;
                        }
                    } else {
                        pkg_vfs_set_length(file, 0);
                        files_extracted++;
                    }
                } else {
                    kprintf("[PKG] create failed: %s\n", full_path);
                    write_errors++;
                }
            }
        } else if (hdr->typeflag == '5') { /* Directory */
            if (strcmp(full_path, "/") != 0) {
                vfs_ensure_dir(full_path);
            }
        } else if (hdr->typeflag == '2') { /* Symlink */
            char linkbuf[101];
            copy_fixed_str(linkbuf, sizeof(linkbuf), hdr->linkname, sizeof(hdr->linkname));
            kprintf("[PKG] Symlink skipped: %s -> %s\n", full_path, linkbuf);
        }

        if (padded64 > (uint64_t)(tar_len - data_offset)) break;
        offset = data_offset + (uint32_t)padded64;
    }

    if (need_free) kfree(tar_data);
    if (write_errors > 0 && files_extracted == 0) {
        pkg_buf_printf(out_buf, max_len, "dpkg: failed to extract files (%d errors)\n", write_errors);
        return -1;
    }
    if (write_errors > 0) {
        pkg_buf_printf(out_buf, max_len, "dpkg: warning: %d file(s) failed to extract\n", write_errors);
    }
    return files_extracted;
}

static int deb_install_from_ar(vfs_node_t *deb_node, deb_package_t *meta,
                               char *out_buf, size_t max_len) {
    if (!deb_node || !deb_node->read || deb_node->length < SARMAG) {
        pkg_buf_printf(out_buf, max_len, "dpkg: invalid or truncated .deb archive\n");
        return -1;
    }

    uint32_t deb_len = (uint32_t)deb_node->length;
    uint8_t *deb_data = (uint8_t *)kmalloc(deb_len);
    if (!deb_data) {
        pkg_buf_printf(out_buf, max_len, "dpkg: out of memory reading archive\n");
        return -1;
    }
    if (deb_node->read(deb_node, 0, deb_len, deb_data) != (int)deb_len) {
        kfree(deb_data);
        pkg_buf_printf(out_buf, max_len, "dpkg: failed to read archive data\n");
        return -1;
    }

    if (memcmp(deb_data, ARMAG, SARMAG) != 0) {
        kfree(deb_data);
        pkg_buf_printf(out_buf, max_len, "dpkg: not a Debian format archive\n");
        return -1;
    }

    uint32_t offset = SARMAG;
    int files_extracted = -1;
    bool found_data = false;

    while (offset + sizeof(ar_hdr_t) <= deb_len) {
        ar_hdr_t *hdr = (ar_hdr_t *)(deb_data + offset);
        if (hdr->fmag[0] != 0x60 || hdr->fmag[1] != 0x0a) {
            pkg_buf_printf(out_buf, max_len, "dpkg: corrupt ar member header\n");
            kfree(deb_data);
            return -1;
        }

        uint32_t file_size = 0;
        if (!ar_parse_size(hdr->size, &file_size)) {
            pkg_buf_printf(out_buf, max_len, "dpkg: invalid ar member size\n");
            kfree(deb_data);
            return -1;
        }

        char name[17];
        ar_trim_name(name, hdr->name, 16);

        offset += (uint32_t)sizeof(ar_hdr_t);
        if (file_size > deb_len - offset) {
            pkg_buf_printf(out_buf, max_len, "dpkg: truncated ar member '%s'\n", name);
            kfree(deb_data);
            return -1;
        }
        uint8_t *file_data = deb_data + offset;

        if (strcmp(name, "debian-binary") == 0) {
            char ver[16];
            copy_fixed_str(ver, sizeof(ver), (const char *)file_data, file_size);
            trim_trailing_ws(ver);
            kprintf("[PKG] debian-binary: %s\n", ver);
        } else if (strcmp(name, "control.tar.gz") == 0 ||
                   strcmp(name, "control.tar.xz") == 0 ||
                   strcmp(name, "control.tar.zst") == 0 ||
                   strcmp(name, "control.tar") == 0) {
            deb_parse_control_tar(file_data, file_size, name, meta);
        } else if (strcmp(name, "data.tar.gz") == 0 ||
                   strcmp(name, "data.tar.xz") == 0 ||
                   strcmp(name, "data.tar.zst") == 0 ||
                   strcmp(name, "data.tar") == 0) {
            found_data = true;
            files_extracted = deb_extract_data_tar(file_data, file_size, name, out_buf, max_len);
        }

        uint64_t step = ((uint64_t)file_size + 1ULL) & ~1ULL;
        if (step > (uint64_t)(deb_len - offset)) break;
        offset += (uint32_t)step;
    }

    kfree(deb_data);

    if (!found_data) {
        pkg_buf_printf(out_buf, max_len, "dpkg: archive missing data.tar member\n");
        return -1;
    }
    return files_extracted;
}

static const char *pkg_status_field_str(pkg_status_t status) {
    if (status == PKG_STATUS_INSTALLED) return "install ok installed";
    if (status == PKG_STATUS_UNPACKED)  return "install ok unpacked";
    return "deinstall ok config-files";
}

static const char *pkg_dpkg_flag_str(pkg_status_t status) {
    if (status == PKG_STATUS_INSTALLED) return "ii";
    if (status == PKG_STATUS_UNPACKED)  return "iU";
    return "rc";
}

static void sync_dpkg_status_file(void) {
    vfs_ensure_dir("/var/lib/dpkg");
    vfs_node_t *dir = vfs_resolve_path("/var/lib/dpkg");
    if (!dir) return;

    vfs_node_t *file = pkg_vfs_create_file(dir, "status", 0644);
    if (!file || !file->write) return;

    char *buf = (char *)kmalloc(PKG_STATUS_BUF_MAX);
    if (!buf) return;
    size_t buf_len = 0;
    buf[0] = '\0';

    for (int i = 0; i < g_pkg_count; i++) {
        deb_package_t *p = &g_pkg_repo[i];
        char entry[512];
        snprintf(entry, sizeof(entry),
                 "Package: %s\n"
                 "Status: %s\n"
                 "Priority: optional\n"
                 "Section: %s\n"
                 "Installed-Size: %u\n"
                 "Maintainer: %s\n"
                 "Architecture: %s\n"
                 "Version: %s\n"
                 "Description: %s\n\n",
                 p->name, pkg_status_field_str(p->status), p->section,
                 p->installed_size, p->maintainer, p->arch,
                 p->version, p->description);

        size_t elen = strlen(entry);
        if (buf_len + elen < PKG_STATUS_BUF_MAX - 1) {
            memcpy(buf + buf_len, entry, elen);
            buf_len += elen;
            buf[buf_len] = '\0';
        }
    }

    if (buf_len > 0) {
        file->write(file, 0, (uint32_t)buf_len, buf);
    }
    pkg_vfs_set_length(file, (uint32_t)buf_len);
    kfree(buf);
}

static deb_package_t *register_pkg(const char *name, const char *version, const char *arch,
                                   const char *section, const char *maintainer,
                                   const char *description, const char *binary_name,
                                   uint32_t installed_size, pkg_status_t status) {
    if (g_pkg_count >= PKG_MAX_COUNT) return NULL;
    deb_package_t *p = &g_pkg_repo[g_pkg_count++];
    memset(p, 0, sizeof(*p));
    strncpy(p->name, name, PKG_NAME_MAX - 1);
    strncpy(p->version, version, PKG_VER_MAX - 1);
    strncpy(p->arch, arch, sizeof(p->arch) - 1);
    strncpy(p->section, section, sizeof(p->section) - 1);
    strncpy(p->maintainer, maintainer, sizeof(p->maintainer) - 1);
    strncpy(p->description, description, PKG_DESC_MAX - 1);
    strncpy(p->binary_name, binary_name, PKG_NAME_MAX - 1);
    p->installed_size = installed_size;
    p->status = status;
    p->payload_data = NULL;
    p->payload_len = 0;
    return p;
}

void pkg_init(void) {
    kprintf("[PKG] Initializing package database...\n");
    {
        uint8_t sig[32];
        const uint8_t sample[8] = {'m','y','o','s','-','p','k','g'};
        if (pkg_sign_blob(sample, sizeof(sample), sig) == 0 &&
            pkg_verify_blob(sample, sizeof(sample), sig) == 0) {
            sig[0] ^= 0xFFU;
            if (pkg_verify_blob(sample, sizeof(sample), sig) != 0) {
                kprintf("[PKG] Package HMAC-SHA256 signing verified\n");
            }
        }
    }

    vfs_ensure_dir("/var/lib/dpkg");
    vfs_ensure_dir(apt_cache_dir);

    g_pkg_count = 0;

    /* Sync dpkg status database (empty initially) */
    sync_dpkg_status_file();

    kprintf("[PKG] Package database initialized (empty). Status synced to %s\n", dpkg_status_path);
    kprintf("[PKG] Real .deb installation supported via 'dpkg -i <file.deb>' (gzip/raw data.tar)\n");
}

int pkg_count(void) {
    return g_pkg_count;
}

deb_package_t *pkg_get(int index) {
    if (index < 0 || index >= g_pkg_count) return NULL;
    return &g_pkg_repo[index];
}

deb_package_t *pkg_find(const char *name) {
    if (!name || !name[0]) return NULL;
    for (int i = 0; i < g_pkg_count; i++) {
        if (strcmp(g_pkg_repo[i].name, name) == 0 ||
            strcmp(g_pkg_repo[i].binary_name, name) == 0) {
            return &g_pkg_repo[i];
        }
    }
    return NULL;
}

int pkg_update(void) {
    kprintf("E: No package repository configured. No network access.\n");
    kprintf("E: Use 'dpkg -i <file.deb>' to install local .deb packages.\n");
    return -1;
}

int pkg_install(const char *name) {
    (void)name;
    kprintf("E: No package repository configured. No network access.\n");
    kprintf("E: Use 'dpkg -i <file.deb>' to install local .deb packages.\n");
    return -1;
}

int pkg_remove_to_buf(const char *name, char *out_buf, size_t max_len) {
    if (out_buf && max_len > 0) out_buf[0] = '\0';
    if (!name || !name[0]) {
        pkg_buf_printf(out_buf, max_len, "dpkg: missing package name\n");
        return -1;
    }

    deb_package_t *p = pkg_find(name);
    if (!p || p->status != PKG_STATUS_INSTALLED) {
        pkg_buf_printf(out_buf, max_len, "dpkg: package '%s' is not installed\n", name);
        return -1;
    }

    p->status = PKG_STATUS_AVAILABLE;
    sync_dpkg_status_file();
    pkg_buf_printf(out_buf, max_len, "Removing %s (%s) ...\n", p->name, p->version);
    pkg_buf_printf(out_buf, max_len, "Status updated in %s (note: files on disk are not automatically removed yet).\n",
                   dpkg_status_path);
    return 0;
}

int pkg_remove(const char *name) {
    char buf[512];
    int rc = pkg_remove_to_buf(name, buf, sizeof(buf));
    if (buf[0]) kprintf("%s", buf);
    return rc;
}

int pkg_install_deb_file_to_buf(const char *filepath, char *out_buf, size_t max_len) {
    if (out_buf && max_len > 0) out_buf[0] = '\0';
    if (!filepath || !filepath[0]) {
        pkg_buf_printf(out_buf, max_len, "dpkg: missing archive path\n");
        return -1;
    }

    vfs_node_t *node = vfs_resolve_path(filepath);
    if (!node) {
        pkg_buf_printf(out_buf, max_len,
                       "dpkg: error processing archive %s: No such file or directory\n", filepath);
        return -1;
    }

    const char *base = strrchr(filepath, '/');
    base = base ? base + 1 : filepath;

    char fallback_name[PKG_NAME_MAX];
    strncpy(fallback_name, base, sizeof(fallback_name) - 1);
    fallback_name[sizeof(fallback_name) - 1] = '\0';
    char *dash = strchr(fallback_name, '_');
    if (dash) *dash = '\0';
    char *dot = strstr(fallback_name, ".deb");
    if (dot) *dot = '\0';

    pkg_buf_printf(out_buf, max_len, "[DPKG] Unpacking %s ...\n", base);

    deb_package_t meta;
    memset(&meta, 0, sizeof(meta));

    int extracted = deb_install_from_ar(node, &meta, out_buf, max_len);
    if (extracted < 0) {
        pkg_buf_printf(out_buf, max_len, "[DPKG] Failed to install %s\n", base);
        return -1;
    }

    const char *name    = meta.name[0]        ? meta.name        : fallback_name;
    const char *version = meta.version[0]     ? meta.version     : "1.0-1";
    const char *arch    = meta.arch[0]        ? meta.arch        : "amd64";
    const char *section = meta.section[0]     ? meta.section     : "custom";
    const char *maint   = meta.maintainer[0]  ? meta.maintainer  : "Package Maintainer <admin@myos.org>";
    const char *desc    = meta.description[0] ? meta.description : "Custom software package installed via dpkg";
    uint32_t inst_sz    = meta.installed_size ? meta.installed_size
                        : (node->length ? (uint32_t)(node->length / 1024U) : 1U);

    deb_package_t *p = pkg_find(name);
    if (!p && fallback_name[0]) {
        p = pkg_find(fallback_name);
    }
    if (p) {
        strncpy(p->name, name, PKG_NAME_MAX - 1);
        p->name[PKG_NAME_MAX - 1] = '\0';
        strncpy(p->version, version, PKG_VER_MAX - 1);
        p->version[PKG_VER_MAX - 1] = '\0';
        strncpy(p->arch, arch, sizeof(p->arch) - 1);
        p->arch[sizeof(p->arch) - 1] = '\0';
        strncpy(p->section, section, sizeof(p->section) - 1);
        p->section[sizeof(p->section) - 1] = '\0';
        strncpy(p->maintainer, maint, sizeof(p->maintainer) - 1);
        p->maintainer[sizeof(p->maintainer) - 1] = '\0';
        strncpy(p->description, desc, PKG_DESC_MAX - 1);
        p->description[PKG_DESC_MAX - 1] = '\0';
        if (fallback_name[0]) {
            strncpy(p->binary_name, fallback_name, PKG_NAME_MAX - 1);
            p->binary_name[PKG_NAME_MAX - 1] = '\0';
        }
        p->installed_size = inst_sz;
        p->status = PKG_STATUS_INSTALLED;
    } else {
        p = register_pkg(name, version, arch, section, maint, desc,
                         fallback_name[0] ? fallback_name : name,
                         inst_sz, PKG_STATUS_INSTALLED);
        if (!p) {
            pkg_buf_printf(out_buf, max_len, "dpkg: package database full (max %d)\n", PKG_MAX_COUNT);
            return -1;
        }
    }

    sync_dpkg_status_file();
    pkg_buf_printf(out_buf, max_len, "[DPKG] Setting up %s (%s) ...\n", p->name, p->version);
    pkg_buf_printf(out_buf, max_len, "[DPKG] Package %s installed successfully (%d files extracted)\n",
                   p->name, extracted);
    return 0;
}

int pkg_install_deb_file(const char *filepath) {
    char buf[1024];
    int rc = pkg_install_deb_file_to_buf(filepath, buf, sizeof(buf));
    if (buf[0]) kprintf("%s", buf);
    return rc;
}

void pkg_list_from_file(void) {
    vfs_node_t *node = vfs_resolve_path(dpkg_status_path);
    if (!node || !node->read) {
        kprintf("dpkg: status file not found: %s\n", dpkg_status_path);
        return;
    }

    if (node->length == 0) {
        kprintf("dpkg: status file is empty\n");
        return;
    }

    uint32_t file_size = (uint32_t)node->length;
    char *buf = (char *)kmalloc(file_size + 1U);
    if (!buf) {
        kprintf("dpkg: cannot allocate buffer\n");
        return;
    }

    if (node->read(node, 0, file_size, buf) != (int)file_size) {
        kfree(buf);
        kprintf("dpkg: cannot read status file\n");
        return;
    }
    buf[file_size] = '\0';

    deb_package_t temp;
    memset(&temp, 0, sizeof(temp));
    bool in_pkg = false;

    char *line = buf;
    while (*line) {
        char *eol = strchr(line, '\n');
        size_t l_len = eol ? (size_t)(eol - line) : strlen(line);
        if (l_len > 0 && line[l_len - 1] == '\r') l_len--;

        if (l_len == 0) {
            if (in_pkg && temp.name[0] && temp.status == PKG_STATUS_INSTALLED) {
                kprintf("%s/modern %s %s [installed]\n  %s\n",
                        temp.name, temp.version, temp.arch, temp.description);
            }
            memset(&temp, 0, sizeof(temp));
            in_pkg = false;
        } else {
            if (l_len > 9 && strncmp(line, "Package: ", 9) == 0) {
                in_pkg = true;
            }
            if (in_pkg && line[0] != ' ' && line[0] != '\t') {
                parse_control_field(line, l_len, "Package: ",      temp.name,        sizeof(temp.name));
                parse_control_field(line, l_len, "Version: ",      temp.version,     sizeof(temp.version));
                parse_control_field(line, l_len, "Architecture: ", temp.arch,        sizeof(temp.arch));
                parse_control_field(line, l_len, "Description: ",  temp.description, sizeof(temp.description));
                if (l_len > 8 && strncmp(line, "Status: ", 8) == 0) {
                    if (l_len >= 28 && strncmp(line + 8, "install ok installed", 20) == 0) {
                        temp.status = PKG_STATUS_INSTALLED;
                    } else if (l_len >= 27 && strncmp(line + 8, "install ok unpacked", 19) == 0) {
                        temp.status = PKG_STATUS_UNPACKED;
                    } else {
                        temp.status = PKG_STATUS_AVAILABLE;
                    }
                } else if (l_len > 16 && strncmp(line, "Installed-Size: ", 16) == 0) {
                    uint32_t sz = 0;
                    for (size_t i = 16; i < l_len && line[i] >= '0' && line[i] <= '9'; i++) {
                        sz = sz * 10U + (uint32_t)(line[i] - '0');
                    }
                    temp.installed_size = sz;
                }
            }
        }

        if (!eol) break;
        line = eol + 1;
    }

    if (in_pkg && temp.name[0] && temp.status == PKG_STATUS_INSTALLED) {
        kprintf("%s/modern %s %s [installed]\n  %s\n",
                temp.name, temp.version, temp.arch, temp.description);
    }

    kfree(buf);
}

void pkg_list(bool only_installed) {
    if (!only_installed && vfs_resolve_path(dpkg_status_path)) {
        pkg_list_from_file();
    } else {
        for (int i = 0; i < g_pkg_count; i++) {
            deb_package_t *p = &g_pkg_repo[i];
            if (only_installed && p->status != PKG_STATUS_INSTALLED) continue;
            const char *st_tag = (p->status == PKG_STATUS_INSTALLED) ? " [installed]" : "";
            kprintf("%s/modern %s %s%s\n  %s\n",
                    p->name, p->version, p->arch, st_tag, p->description);
        }
    }
}

int pkg_show_to_buf(const char *name, char *out_buf, size_t max_len) {
    if (out_buf && max_len > 0) out_buf[0] = '\0';
    deb_package_t *p = pkg_find(name);
    if (!p) {
        pkg_buf_printf(out_buf, max_len, "dpkg-query: package '%s' is not installed\n", name ? name : "");
        return -1;
    }
    pkg_buf_printf(out_buf, max_len, "Package: %s\n", p->name);
    pkg_buf_printf(out_buf, max_len, "Status: %s\n", pkg_status_field_str(p->status));
    pkg_buf_printf(out_buf, max_len, "Priority: optional\n");
    pkg_buf_printf(out_buf, max_len, "Section: %s\n", p->section);
    pkg_buf_printf(out_buf, max_len, "Maintainer: %s\n", p->maintainer);
    pkg_buf_printf(out_buf, max_len, "Installed-Size: %u kB\n", p->installed_size);
    pkg_buf_printf(out_buf, max_len, "Architecture: %s\n", p->arch);
    pkg_buf_printf(out_buf, max_len, "Version: %s\n", p->version);
    pkg_buf_printf(out_buf, max_len, "Description: %s\n", p->description);
    return 0;
}

void pkg_show(const char *name) {
    char buf[512];
    pkg_show_to_buf(name, buf, sizeof(buf));
    if (buf[0]) kprintf("%s", buf);
}

void pkg_search(const char *query) {
    if (!query) return;
    int found = 0;
    for (int i = 0; i < g_pkg_count; i++) {
        deb_package_t *p = &g_pkg_repo[i];
        if (strstr(p->name, query) || strstr(p->description, query)) {
            kprintf("%s - %s\n", p->name, p->description);
            found++;
        }
    }
    if (!found) {
        kprintf("No packages found matching '%s'.\n", query);
    }
}

int pkg_dpkg_list_to_buf(char *out_buf, size_t max_len) {
    if (out_buf && max_len > 0) out_buf[0] = '\0';
    pkg_buf_printf(out_buf, max_len, "Desired=Unknown/Install/Remove/Purge/Hold\n");
    pkg_buf_printf(out_buf, max_len, "| Status=Not/Inst/Conf-files/Unpacked/halF-conf/Half-inst/trig-aWait/Trig-pend\n");
    pkg_buf_printf(out_buf, max_len, "|/ Err?=(none)/Reinst-required (Status,Err: uppercase=bad)\n");
    pkg_buf_printf(out_buf, max_len, "||/ Name             Version           Architecture Description\n");
    pkg_buf_printf(out_buf, max_len, "+++-================-=================-============-=================================================\n");

    int shown = 0;
    for (int i = 0; i < g_pkg_count; i++) {
        deb_package_t *p = &g_pkg_repo[i];
        const char *flag = pkg_dpkg_flag_str(p->status);
        pkg_buf_printf(out_buf, max_len, "%-3s %-16s %-17s %-12s %s\n",
                       flag, p->name, p->version, p->arch, p->description);
        shown++;
    }

    if (shown == 0) {
        pkg_buf_printf(out_buf, max_len, "No packages installed (no repository configured; use 'dpkg -i <file.deb>').\n");
    }
    return 0;
}

void pkg_dpkg_list(void) {
    char buf[1024];
    pkg_dpkg_list_to_buf(buf, sizeof(buf));
    if (buf[0]) kprintf("%s", buf);
}

void pkg_dpkg_status(const char *name) {
    pkg_show(name);
}

/* Load signing key from build-time -DMYOS_PKG_HMAC_KEY_BYTES (never commit
 * production keys). Falls back to a dev-only key when unset. */
#ifdef MYOS_PKG_HMAC_KEY_BYTES
static const uint8_t pkg_distro_hmac_key[32] = MYOS_PKG_HMAC_KEY_BYTES;
#define PKG_USING_DEV_KEY 0
#else
static const uint8_t pkg_distro_hmac_key[32] = {
    0x44,0x45,0x56,0x2d,0x4f,0x4e,0x4c,0x59,0x2d,0x4d,0x59,0x4f,0x53,0x2d,0x4b,0x59,
    0x00,0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xff
};
#define PKG_USING_DEV_KEY 1
#endif

int pkg_sign_blob(const uint8_t *data, size_t len, uint8_t sig_out[32]) {
    extern void hmac_sha256(const uint8_t *key, size_t key_len,
                            const uint8_t *data, size_t data_len,
                            uint8_t out[32]);
    if (!data || len == 0 || !sig_out) return -22;
    hmac_sha256(pkg_distro_hmac_key, sizeof(pkg_distro_hmac_key), data, len, sig_out);
    return 0;
}

int pkg_verify_blob(const uint8_t *data, size_t len, const uint8_t sig[32]) {
    extern void hmac_sha256(const uint8_t *key, size_t key_len,
                            const uint8_t *data, size_t data_len,
                            uint8_t out[32]);
    extern int crypto_consttime_eq(const void *a, const void *b, size_t len);
    extern void audit_log(uint32_t uid, uint32_t pid, uint16_t type, int16_t result, const char *detail);
    if (!data || len == 0 || !sig) return -22;
    uint8_t expected[32];
    hmac_sha256(pkg_distro_hmac_key, sizeof(pkg_distro_hmac_key), data, len, expected);
    int ok = crypto_consttime_eq(expected, sig, 32);
    memset(expected, 0, sizeof(expected));
    audit_log(0, 0, 7 /* AUDIT_PKG_VERIFY */, ok ? 0 : -13, ok ? "sig_ok" : "sig_bad");
    return ok ? 0 : -13;
}
