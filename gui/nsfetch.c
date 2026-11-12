/* gui/nsfetch.c - page fetch layer for the browser render core (Phase 6, M2).
 *
 * Turns a target string (VFS path, file: URL or http:// URL) into a raw
 * document buffer the render core (gui/nscore.c, ns_page_parse) can consume.
 * Nothing here draws - it only loads bytes.
 *
 * Everything is defensive: the target can come from a typo'd address bar or
 * a hostile page, and the network can fail at any step (DNS, connect, read).
 * Any failure returns false and leaves a human readable reason in a static
 * buffer readable through nsfetch_last_error(). No call is allowed to hang
 * or crash the kernel.
 */
#include "../fs/vfs.h"
#include "../net/web.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../kernel/heap.h"

#define NSFETCH_VFS_MAX   (256 * 1024)   /* refuse local files above 256KB */
#define NSFETCH_HTTP_MAX  (128 * 1024)   /* web_fetch() output cap */
#define NSFETCH_CHUNK     4096           /* VFS read granularity */
#define NSFETCH_ERR_MAX   192

bool nsfetch_load(const char *target, char *out, int out_size, int *out_len);
const char *nsfetch_last_error(void);
int nsfetch_bytes_fetched(void);

static char last_error[NSFETCH_ERR_MAX];
static int  bytes_fetched;

static void nsfetch_set_error(const char *msg) {
    strncpy(last_error, msg ? msg : "unknown error", sizeof(last_error) - 1);
    last_error[sizeof(last_error) - 1] = '\0';
}

/* Bounded string length - the fetched buffer is NUL terminated by the net
 * stack, but never trust it: cap the scan at the byte count we were given. */
static int nsfetch_bounded_len(const char *s, int cap) {
    int n = 0;
    while (n < cap && s[n]) n++;
    return n;
}

static void nsfetch_reset(char *out, int *out_len) {
    if (out) out[0] = '\0';
    if (out_len) *out_len = 0;
    bytes_fetched = 0;
}

/* file:/x, file:///x and file://host/x all collapse into the kernel's single
 * VFS namespace; the host part (if any) is dropped. */
static const char *nsfetch_vfs_path(const char *target, char *tmp, int tmp_size) {
    const char *p;
    if (strncmp(target, "file:", 5) == 0) {
        p = target + 5;                      /* past "file:" */
    } else {
        p = target;                          /* a plain absolute VFS path */
    }
    if (p[0] == '/' && p[1] == '/') {
        p += 2;
        while (*p && *p != '/') p++;         /* skip the authority part */
    }
    if (*p != '/') {
        return NULL;                         /* not an absolute VFS path */
    }
    strncpy(tmp, p, (size_t)tmp_size - 1);
    tmp[tmp_size - 1] = '\0';
    return tmp;
}

static bool nsfetch_from_vfs(const char *target, char *out, int out_size,
                             int *out_len) {
    char path[128];
    const char *p = nsfetch_vfs_path(target, path, sizeof(path));
    if (!p) {
        nsfetch_reset(out, out_len);
        nsfetch_set_error("file: URL must carry an absolute path");
        return false;
    }
    vfs_node_t *node = vfs_resolve_path(p);
    if (!node) {
        nsfetch_reset(out, out_len);
        snprintf(last_error, sizeof(last_error), "file not found: %s", p);
        return false;
    }
    if (!(node->flags & VFS_FILE) || !node->read) {
        nsfetch_reset(out, out_len);
        snprintf(last_error, sizeof(last_error), "not a readable file: %s", p);
        return false;
    }
    if (node->length > NSFETCH_VFS_MAX) {
        nsfetch_reset(out, out_len);
        snprintf(last_error, sizeof(last_error),
                 "file too large: %s (%u bytes > 256KB)", p, node->length);
        return false;
    }
    int total = 0;
    uint32_t off = 0;
    while (off < node->length && total < out_size - 1) {
        int want = (int)(node->length - off);
        if (want > NSFETCH_CHUNK) want = NSFETCH_CHUNK;
        if (want > out_size - 1 - total) want = out_size - 1 - total;
        int n = vfs_read(node, off, (uint32_t)want, out + total);
        if (n <= 0) break;
        total += n;
        off += (uint32_t)n;
    }
    out[total] = '\0';
    bytes_fetched = total;
    if (out_len) *out_len = total;
    if (total == 0 && node->length > 0) {
        nsfetch_reset(out, out_len);
        nsfetch_set_error("VFS read failed (offset or size refused)");
        return false;
    }
    return true;
}

static bool nsfetch_from_http(const char *url, char *out, int out_size,
                              int *out_len) {
    int cap = out_size;
    if (cap > NSFETCH_HTTP_MAX) cap = NSFETCH_HTTP_MAX;
    int n = web_fetch(url, out, cap);
    if (n <= 0) {
        /* web_fetch() leaves its reason (DNS failure, connect failure) in the
         * buffer; keep it for the status line, then empty the buffer again. */
        char reason[NSFETCH_ERR_MAX];
        int len = nsfetch_bounded_len(out, cap);
        if (len >= (int)sizeof(reason)) len = (int)sizeof(reason) - 1;
        for (int i = 0; i < len; i++) reason[i] = out[i];
        reason[len] = '\0';
        nsfetch_reset(out, out_len);
        if (reason[0]) snprintf(last_error, sizeof(last_error), "%s", reason);
        else nsfetch_set_error("HTTP fetch failed (DNS or connect error)");
        return false;
    }
    int len = nsfetch_bounded_len(out, n < cap ? n : cap);
    if (len > n) len = n;
    bytes_fetched = len;
    if (out_len) *out_len = len;
    return true;
}

bool nsfetch_load(const char *target, char *out, int out_size, int *out_len) {
    if (!target || !target[0] || !out || out_size <= 0) {
        nsfetch_reset(out, out_len);
        nsfetch_set_error("no target given");
        return false;
    }
    if (strncmp(target, "https://", 8) == 0) {
        nsfetch_reset(out, out_len);
        nsfetch_set_error("HTTPS not supported (no TLS in kernel yet)");
        return false;
    }
    if (strncmp(target, "http://", 7) == 0) {
        return nsfetch_from_http(target, out, out_size, out_len);
    }
    if (strncmp(target, "file:", 5) == 0 || target[0] == '/') {
        return nsfetch_from_vfs(target, out, out_size, out_len);
    }
    nsfetch_reset(out, out_len);
    char shown[64];
    strncpy(shown, target, sizeof(shown) - 1);
    shown[sizeof(shown) - 1] = '\0';
    snprintf(last_error, sizeof(last_error),
             "unsupported target '%s' (use /path, file:/path or http://host/path)",
             shown);
    return false;
}

const char *nsfetch_last_error(void) {
    return last_error;
}

int nsfetch_bytes_fetched(void) {
    return bytes_fetched;
}

/* ---- built-in test pages ------------------------------------------------
 * The M3 gate needs a real HTML+CSS page on the VFS without host tooling:
 * the two embedded documents (gui/nscore_test_page.h) are written to
 * /nova/www/ on first boot. Existing files are never overwritten. */
#include "nscore_test_page.h"
#include "../fs/ramfs.h"

static void nsfetch_write_file(vfs_node_t *dir, const char *name,
                               const char *data, size_t len) {
    vfs_node_t *f = dir && dir->finddir ? dir->finddir(dir, name) : NULL;
    if (!f) {
        if (dir && dir->create && dir->create(dir, name, 0) == 0 && dir->finddir)
            f = dir->finddir(dir, name);
        else if (dir)
            f = ramfs_create_file(dir, name);
    }
    if (!f || !f->write) return;
    vfs_write(f, 0, (uint32_t)len, (const uint8_t *)data);
}

void nsfetch_seed_test_pages(void) {
    /* Resolve through the mount: /nova is the NovaFS volume, not the plain
     * ramfs directory the mount point lives on. */
    vfs_node_t *dir = vfs_resolve_path("/nova");
    if (!dir) {
        kprintf("[BROWSER] no /nova volume; test pages skipped\n");
        return;
    }
    nsfetch_write_file(dir, "index.html", NSPAGE_TEST_HTML,
                       strlen(NSPAGE_TEST_HTML));
    nsfetch_write_file(dir, "link.html", NSPAGE_LINK_HTML,
                       strlen(NSPAGE_LINK_HTML));
    kprintf("[BROWSER] test pages seeded on /nova (index.html, link.html)\n");
}
