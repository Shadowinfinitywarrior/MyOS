/* Image Viewer decode backend.
 *
 * This translation unit is the only place that includes the vendored netsurf
 * decoder headers (libnsbmp for BMP, libnsgif for GIF). The Makefile compiles
 * it - and the libs themselves - with netsurf-all-3.11/imgcompat/include
 * first on the include path, which supplies the hosted-style headers the
 * libs expect (stdlib.h with a real malloc, string.h, stdint.h with the
 * limit macros, ...) without dragging the kernel's types.h in behind them.
 *
 * The exported entry point is integer-only so its callers (gui/apps.c) stay
 * plain kernel code: pixels come back as 0xAARRGGBB words, rows top to
 * bottom, in a buffer the caller releases with kfree. */

#include <stdint.h>
#include <string.h>
#include <stdlib.h>

#include "../../../kernel/heap.h"
#include "../../../lib/string.h"
#include "../../../lib/printf.h"
#include "../../../fs/vfs.h"

#include <libnsbmp.h>
#include <nsgif.h>

#define IV_FILE_MAX  (4u * 1024u * 1024u)  /* largest source file accepted  */
#define IV_SIDE_MAX  8192                  /* sanity bound per side        */
#define IV_AREA_MAX  (16u * 1024u * 1024u) /* decoded pixel-buffer bound   */

/* iv_decode_file() return codes. */
#define IV_OK          0
#define IV_UNREADABLE  1
#define IV_UNSUPPORTED 2
#define IV_BAD_DATA    3
#define IV_NO_MEMORY   4

static void iv_set_info(char *info, int cap, const char *msg) {
    if (!info || cap <= 0) return;
    int n = 0;
    while (msg[n] && n < cap - 1) { info[n] = msg[n]; n++; }
    info[n] = '\0';
}

/* Read the whole file into one kmalloc'd buffer. */
static uint8_t *iv_read_file(const char *path, uint32_t *out_len) {
    vfs_node_t *n = vfs_resolve_path(path);
    if (!n || !(n->flags & VFS_FILE)) return NULL;
    if (n->length < 12 || n->length > IV_FILE_MAX) return NULL;
    uint8_t *data = (uint8_t *)kmalloc(n->length);
    if (!data) return NULL;
    uint32_t off = 0;
    while (off < n->length) {
        uint32_t chunk = n->length - off;
        if (chunk > 4096) chunk = 4096;
        int got = vfs_read(n, off, chunk, data + off);
        if (got <= 0) break;
        off += (uint32_t)got;
        if ((uint32_t)got < chunk) break;
    }
    if (off < 12) {
        kfree(data);
        return NULL;
    }
    *out_len = off;
    return data;
}

/* --- decoder bitmap callbacks ----------------------------------------------
 * The decoders allocate their working bitmap through these; it is a bare
 * kmalloc pointer, released with kfree by the matching destroy (not through
 * the malloc/free shim the libs use for their own bookkeeping). */

static void *iv_dcb_create(int width, int height, unsigned int state) {
    (void)state;
    if (width <= 0 || height <= 0) return NULL;
    if (width > IV_SIDE_MAX || height > IV_SIDE_MAX) return NULL;
    uint64_t bytes = (uint64_t)width * (uint64_t)height * 4u;
    if (bytes > IV_AREA_MAX) return NULL;
    return kmalloc((size_t)bytes);
}

static void iv_dcb_destroy(void *bitmap) { kfree(bitmap); }

static unsigned char *iv_dcb_get_buffer(void *bitmap) {
    return (unsigned char *)bitmap;
}

static nsgif_bitmap_t *iv_gif_create(int width, int height) {
    return iv_dcb_create(width, height, 0);
}

static void iv_gif_destroy(nsgif_bitmap_t *bitmap) { iv_dcb_destroy(bitmap); }

static uint8_t *iv_gif_get_buffer(nsgif_bitmap_t *bitmap) {
    return iv_dcb_get_buffer(bitmap);
}

/* Copy the decoder's pixel buffer out and release the decoder's own through
 * its normal finalise path, so nothing leaks on either side. */
static int iv_adopt(const uint32_t *src, int w, int h, uint32_t **out,
                    int *w_out, int *h_out, char *info, int cap,
                    const char *fmt) {
    if (!src || w <= 0 || h <= 0) {
        iv_set_info(info, cap, "empty decode");
        return IV_BAD_DATA;
    }
    uint32_t *dst = (uint32_t *)kmalloc((size_t)w * (size_t)h * 4u);
    if (!dst) {
        iv_set_info(info, cap, "out of memory");
        return IV_NO_MEMORY;
    }
    memcpy(dst, src, (size_t)w * (size_t)h * 4u);
    *out = dst;
    *w_out = w;
    *h_out = h;
    snprintf(info, (size_t)cap, "%s %dx%d", fmt, w, h);
    return IV_OK;
}

static int iv_decode_bmp(const uint8_t *data, uint32_t len, uint32_t **out,
                         int *w_out, int *h_out, char *info, int cap) {
    bmp_image bmp;
    bmp_bitmap_callback_vt vt;
    vt.bitmap_create     = iv_dcb_create;
    vt.bitmap_destroy    = iv_dcb_destroy;
    vt.bitmap_get_buffer = iv_dcb_get_buffer;
    memset(&bmp, 0, sizeof(bmp));

    bmp_result r = bmp_create(&bmp, &vt);
    if (r != BMP_OK) {
        iv_set_info(info, cap, "decoder init failed");
        return IV_BAD_DATA;
    }
    r = bmp_analyse(&bmp, (size_t)len, (uint8_t *)data);
    if (r == BMP_INSUFFICIENT_MEMORY) {
        bmp_finalise(&bmp);
        iv_set_info(info, cap, "out of memory");
        return IV_NO_MEMORY;
    }
    if (r != BMP_OK) {
        bmp_finalise(&bmp);
        iv_set_info(info, cap, "not a decodable BMP");
        return IV_BAD_DATA;
    }
    r = bmp_decode(&bmp);
    if (r == BMP_INSUFFICIENT_MEMORY || !bmp.decoded) {
        int oom = (r == BMP_INSUFFICIENT_MEMORY);
        bmp_finalise(&bmp);
        iv_set_info(info, cap, oom ? "out of memory" : "truncated BMP");
        return oom ? IV_NO_MEMORY : IV_BAD_DATA;
    }

    int rc = iv_adopt((const uint32_t *)vt.bitmap_get_buffer(bmp.bitmap),
                      (int)bmp.width, (int)bmp.height, out, w_out, h_out,
                      info, cap, "BMP");
    bmp_finalise(&bmp);
    return rc;
}

static int iv_decode_gif(const uint8_t *data, uint32_t len, uint32_t **out,
                         int *w_out, int *h_out, char *info, int cap) {
    nsgif_bitmap_cb_vt vt;
    memset(&vt, 0, sizeof(vt));
    vt.create     = iv_gif_create;
    vt.destroy    = iv_gif_destroy;
    vt.get_buffer = iv_gif_get_buffer;

    nsgif_t *gif = NULL;
    if (nsgif_create(&vt, NSGIF_BITMAP_FMT_ARGB8888, &gif) != NSGIF_OK || !gif) {
        iv_set_info(info, cap, "decoder init failed");
        return IV_BAD_DATA;
    }

    /* A scan error is informational: any frame that did parse is displayable. */
    nsgif_error e = nsgif_data_scan(gif, (size_t)len, data);
    if (e == NSGIF_ERR_OOM) {
        nsgif_destroy(gif);
        iv_set_info(info, cap, "out of memory");
        return IV_NO_MEMORY;
    }
    if (e != NSGIF_OK && nsgif_get_info(gif)->frame_count == 0) {
        nsgif_destroy(gif);
        iv_set_info(info, cap, "not a decodable GIF");
        return IV_BAD_DATA;
    }
    nsgif_data_complete(gif);

    const nsgif_info_t *ginfo = nsgif_get_info(gif);
    nsgif_rect_t area;
    uint32_t delay_cs = 0, frame_new = 0;
    e = nsgif_frame_prepare(gif, &area, &delay_cs, &frame_new);
    if (e == NSGIF_ERR_OOM) {
        nsgif_destroy(gif);
        iv_set_info(info, cap, "out of memory");
        return IV_NO_MEMORY;
    }
    if (e != NSGIF_OK) {
        nsgif_destroy(gif);
        iv_set_info(info, cap, "no displayable frame");
        return IV_BAD_DATA;
    }

    nsgif_bitmap_t *bitmap = NULL;
    e = nsgif_frame_decode(gif, frame_new, &bitmap);
    if (e == NSGIF_ERR_OOM || (e != NSGIF_OK && !bitmap)) {
        nsgif_destroy(gif);
        iv_set_info(info, cap, e == NSGIF_ERR_OOM ? "out of memory"
                                                  : "no displayable frame");
        return e == NSGIF_ERR_OOM ? IV_NO_MEMORY : IV_BAD_DATA;
    }

    int rc = iv_adopt((const uint32_t *)vt.get_buffer(bitmap),
                      (int)ginfo->width, (int)ginfo->height, out, w_out,
                      h_out, info, cap, "GIF");
    if (rc == IV_OK) {
        char more[32];
        snprintf(more, sizeof(more), ", %u frame(s)", ginfo->frame_count);
        int n = 0;
        while (info[n] && n < cap - 1) n++;
        for (int i = 0; more[i] && n < cap - 1; i++) info[n++] = more[i];
        info[n] = '\0';
    }
    nsgif_destroy(gif);
    return rc;
}

int iv_decode_file(const char *path, uint32_t **pixels_out, int *w_out,
                   int *h_out, char *info, int info_cap) {
    *pixels_out = NULL;
    *w_out = 0;
    *h_out = 0;
    iv_set_info(info, info_cap, "");

    uint32_t len = 0;
    uint8_t *data = iv_read_file(path, &len);
    if (!data) {
        iv_set_info(info, info_cap, "unreadable");
        return IV_UNREADABLE;
    }

    int rc;
    if (data[0] == 'B' && data[1] == 'M') {
        rc = iv_decode_bmp(data, len, pixels_out, w_out, h_out, info, info_cap);
    } else if (data[0] == 'G' && data[1] == 'I' &&
               data[2] == 'F' && data[3] == '8') {
        rc = iv_decode_gif(data, len, pixels_out, w_out, h_out, info, info_cap);
    } else {
        iv_set_info(info, info_cap, "unsupported");
        rc = IV_UNSUPPORTED;
    }
    kfree(data);

    if (rc != IV_OK && *pixels_out) {
        kfree(*pixels_out);
        *pixels_out = NULL;
        *w_out = 0;
        *h_out = 0;
    }
    return rc;
}
