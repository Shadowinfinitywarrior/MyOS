#include "blit.h"
#include "../lib/string.h"
#include "../drivers/framebuffer.h"
#include "../lib/printf.h"
#include "../include/emmintrin.h"

static inline uint32_t lerp_channel(uint32_t a, uint32_t b, uint32_t t) {
    return a + (((b - a) * t) >> 8);
}

static inline uint32_t blend_pixel(uint32_t d, uint32_t s, uint32_t alpha) {
    uint32_t r = lerp_channel((d >> 16) & 0xFF, (s >> 16) & 0xFF, alpha);
    uint32_t g = lerp_channel((d >> 8) & 0xFF, (s >> 8) & 0xFF, alpha);
    uint32_t b = lerp_channel(d & 0xFF, s & 0xFF, alpha);
    return (r << 16) | (g << 8) | b;
}

/* =========================================================================
 * 4-wide SSE2 lanes
 *
 * The blend math above is defined on uint32_t, which makes it exactly
 * expressible with 32-bit SIMD lanes: every op wraps the same way, so the
 * vector paths here produce bit-identical results to the scalar tails they
 * fall back to. Loads and stores stay unaligned because a rect's row start
 * (dst + y*stride + x*4) is only guaranteed to be 4-byte aligned.
 * ========================================================================= */

typedef uint32_t blit_v4 __attribute__((vector_size(16)));

static inline blit_v4 blit_bcast(uint32_t x) {
    return (blit_v4)_mm_set1_epi32((int)x);
}

static inline blit_v4 blit_load4(const uint32_t *p) {
    return (blit_v4)_mm_loadu_si128((const void *)p);
}

static inline void blit_store4(uint32_t *p, blit_v4 v) {
    __builtin_memcpy(p, &v, sizeof(v));
}

/* Four blend_pixel()s at once. */
static inline blit_v4 blit_blend4(blit_v4 d, blit_v4 s, blit_v4 a) {
    blit_v4 r = ((d >> 16) & 0xFF) + ((((s >> 16) & 0xFF) - ((d >> 16) & 0xFF)) * a >> 8);
    blit_v4 g = ((d >> 8) & 0xFF) + ((((s >> 8) & 0xFF) - ((d >> 8) & 0xFF)) * a >> 8);
    blit_v4 b = (d & 0xFF) + (((s & 0xFF) - (d & 0xFF)) * a >> 8);
    return (r << 16) | (g << 8) | b;
}

/* 0xFFFFFFFF per lane where v != 0, else 0. */
static inline blit_v4 blit_lane_nz(blit_v4 v) {
    blit_v4 msb = v | (blit_bcast(0) - v);
    return blit_bcast(0) - (msb >> 31);
}

/* Rounded v/255, same triple-add trick as div255() further down. */
static inline blit_v4 blit_div255(blit_v4 v) {
    blit_v4 z = blit_bcast(128) + v;
    return (z + (z >> 8)) >> 8;
}

/* Clamp a rect against the framebuffer with overflow-safe arithmetic.
 *
 * The near edges matter because a negative origin writes before the buffer
 * (the popup close slide parks panels off the top edge, and the unchecked
 * SSE fill faulted the desktop process). The far edges matter because a
 * rect with a garbage or overflowing y wraps r->y + r->h past the screen
 * height and the naive clamp lets it through, so rows run off the end of
 * the back buffer. Both comparisons are done without forming r->y + r->h.
 * Surfaces are always at most screen-sized here, so the framebuffer bounds
 * are the right limit for every caller. Returns false when nothing is left
 * to draw. */
static bool blit_clip_rect(const rect_t *r, int *ox, int *oy, int *ow, int *oh) {
    fb_info_t *fb = fb_get_info();
    int max_w = fb ? (int)fb->width  : 0;
    int max_h = fb ? (int)fb->height : 0;
    if (max_w <= 0 || max_h <= 0) return false;

    if (r->x > 4096 || r->x < -4096 || r->y > 4096 || r->y < -4096) {
        static bool warned_absurd;
        if (!warned_absurd) {
            warned_absurd = true;
            kprintf("[BLIT] absurd rect x=%d y=%d w=%d h=%d fb=%dx%d\n",
                    r->x, r->y, r->w, r->h, max_w, max_h);
        }
    }
    *ox = r->x; *oy = r->y;
    int x1 = r->x, y1 = r->y;
    /* Far edge without overflow: compare before adding. */
    if (r->w <= 0 || x1 > max_w - r->w) x1 = max_w; else x1 = r->x + r->w;
    if (r->h <= 0 || y1 > max_h - r->h) y1 = max_h; else y1 = r->y + r->h;
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;

    *ow = x1 - *ox;
    *oh = y1 - *oy;
    if (*ow <= 0 || *oh <= 0) return false;
    return true;
}

void blit_fill(uint32_t *dst, int dst_pitch, const rect_t *r, color_t c) {
    int x0, y0, w, h;
    if (!blit_clip_rect(r, &x0, &y0, &w, &h)) return;
    uint8_t *base = (uint8_t *)dst;

    /* 128-bit stores: the back buffer is RAM so this is the fast path that
     * makes full-window repaints affordable. */
    blit_v4 v = blit_bcast(c);
    for (int y = 0; y < h; y++) {
        uint32_t *row = (uint32_t *)(base + (size_t)(y0 + y) * dst_pitch + (size_t)x0 * 4);
        int x = 0;
        for (; x + 4 <= w; x += 4) {
            blit_store4(row + x, v);
        }
        for (; x < w; x++) row[x] = c;
    }
}

void blit_copy(uint32_t *dst, int dst_pitch, const uint32_t *src, int src_pitch,
               const rect_t *r) {
    int x0, y0, w, h;
    if (!blit_clip_rect(r, &x0, &y0, &w, &h)) return;
    for (int y = 0; y < h; y++) {
        uint32_t *d = (uint32_t *)((uint8_t *)dst + (size_t)(y0 + y) * dst_pitch + (size_t)x0 * 4);
        const uint32_t *s = (const uint32_t *)((const uint8_t *)src +
                             (size_t)(y0 + y) * src_pitch + (size_t)x0 * 4);
        memcpy(d, s, (size_t)w * 4);
    }
}

void blit_copy_offset(uint32_t *dst, int dst_pitch, int dx, int dy,
                      const uint32_t *src, int src_pitch, int sx, int sy,
                      int w, int h) {
    if (w <= 0 || h <= 0) return;
    for (int y = 0; y < h; y++) {
        uint32_t *d = (uint32_t *)((uint8_t *)dst + (size_t)(dy + y) * dst_pitch + (size_t)dx * 4);
        const uint32_t *s = (const uint32_t *)((const uint8_t *)src +
                             (size_t)(sy + y) * src_pitch + (size_t)sx * 4);
        memcpy(d, s, (size_t)w * 4);
    }
}

void blit_copy_alpha(uint32_t *dst, int dst_pitch, const uint32_t *src, int src_pitch,
                     const rect_t *r) {
    int x0, y0, w, h;
    if (!blit_clip_rect(r, &x0, &y0, &w, &h)) return;
    for (int y = 0; y < h; y++) {
        uint32_t *d = (uint32_t *)((uint8_t *)dst + (size_t)(y0 + y) * dst_pitch + (size_t)x0 * 4);
        const uint32_t *s = (const uint32_t *)((const uint8_t *)src +
                             (size_t)(y0 + y) * src_pitch + (size_t)x0 * 4);
        int x = 0;
        for (; x + 4 <= w; x += 4) {
            /* A zero word is the surface's "transparent" sentinel. */
            blit_v4 sv = blit_load4(s + x);
            blit_v4 nz = blit_lane_nz(sv);
            blit_store4(d + x, (sv & nz) | (blit_load4(d + x) & ~nz));
        }
        for (; x < w; x++) {
            if (s[x]) d[x] = s[x];
        }
    }
}

void blit_blend(uint32_t *dst, int dst_pitch, const uint32_t *src, int src_pitch,
                const rect_t *r, uint32_t alpha) {
    if (alpha == 0) return;
    int x0, y0, w, h;
    if (!blit_clip_rect(r, &x0, &y0, &w, &h)) return;
    if (alpha > 255) alpha = 255;
    blit_v4 a = blit_bcast(alpha);
    for (int y = 0; y < h; y++) {
        uint32_t *d = (uint32_t *)((uint8_t *)dst + (size_t)(y0 + y) * dst_pitch + (size_t)x0 * 4);
        const uint32_t *s = (const uint32_t *)((const uint8_t *)src +
                             (size_t)(y0 + y) * src_pitch + (size_t)x0 * 4);
        int x = 0;
        for (; x + 4 <= w; x += 4) {
            blit_store4(d + x, blit_blend4(blit_load4(d + x), blit_load4(s + x), a));
        }
        for (; x < w; x++) {
            d[x] = blend_pixel(d[x], s[x], alpha);
        }
    }
}

void blit_vertical_gradient(uint32_t *dst, int dst_pitch, const rect_t *r,
                            color_t top, color_t bottom) {
    int x0, y0, w, h;
    if (!blit_clip_rect(r, &x0, &y0, &w, &h)) return;
    for (int y = 0; y < h; y++) {
        uint32_t t = h > 1 ? (uint32_t)((uint64_t)y * 255 / (uint64_t)(h - 1)) : 0;
        uint32_t c = blend_pixel(top, bottom, t);
        uint32_t *row = (uint32_t *)((uint8_t *)dst + (size_t)(y0 + y) * dst_pitch + (size_t)x0 * 4);
        blit_v4 v = blit_bcast(c);
        int x = 0;
        for (; x + 4 <= w; x += 4) blit_store4(row + x, v);
        for (; x < w; x++) row[x] = c;
    }
}

/* Column block for the horizontal gradient: the interpolation factor only
 * depends on x, so it is computed once per rect and reused for every row.
 * 64 columns keeps the cached factors at 256 bytes of stack. */
#define BLIT_GRAD_BLOCK 64

static inline uint32_t blit_grad_t(int x, uint32_t denom) {
    return denom ? (uint32_t)(((uint64_t)x * 255) / denom) : 0;
}

void blit_horizontal_gradient(uint32_t *dst, int dst_pitch, const rect_t *r,
                              color_t left, color_t right) {
    int ox, oy, w, h;
    if (!blit_clip_rect(r, &ox, &oy, &w, &h)) return;

    uint32_t denom = w > 1 ? (uint32_t)(w - 1) : 0;
    blit_v4 vl = blit_bcast(left), vr = blit_bcast(right);

    /* Interpolation factors depend only on x, so compute them once per
     * 64-column block and reuse the cached vector for every row. */
    blit_v4 factors[BLIT_GRAD_BLOCK / 4];
    for (int bx = 0; bx < w; bx += BLIT_GRAD_BLOCK) {
        int n = w - bx;
        if (n > BLIT_GRAD_BLOCK) n = BLIT_GRAD_BLOCK;
        int full = (n / 4) * 4;
        for (int i = 0; i < full; i += 4) {
            factors[i / 4] = (blit_v4){
                blit_grad_t(bx + i,     denom),
                blit_grad_t(bx + i + 1, denom),
                blit_grad_t(bx + i + 2, denom),
                blit_grad_t(bx + i + 3, denom)
            };
        }
        for (int y = 0; y < h; y++) {
            uint32_t *row = (uint32_t *)((uint8_t *)dst +
                                         (size_t)(oy + y) * dst_pitch +
                                         (size_t)(ox + bx) * 4);
            int i = 0;
            for (; i < full; i += 4) {
                blit_store4(row + i, blit_blend4(vl, vr, factors[i / 4]));
            }
            for (; i < n; i++) {
                row[i] = blend_pixel(left, right, blit_grad_t(bx + i, denom));
            }
        }
    }
}

/* Opaque rounded-rect fill: the three straight bands go through the SSE fill
 * fast path and only the four r-by-r corner boxes need coverage work. The
 * 4x4 subpixel tap scheme matches surface_rounded_fill() in gui/surface.c. */
void blit_fill_rounded(uint32_t *dst, int dst_pitch, const rect_t *r,
                       int radius, color_t c) {
    int x0, y0, w, h;
    if (!blit_clip_rect(r, &x0, &y0, &w, &h)) return;
    if (radius <= 0) {
        blit_fill(dst, dst_pitch, r, c);
        return;
    }
    if (radius * 2 > w) radius = w / 2;
    if (radius * 2 > h) radius = h / 2;
    if (radius <= 0) {
        blit_fill(dst, dst_pitch, r, c);
        return;
    }

    rect_t body = { x0, y0 + radius, w, h - radius * 2 };
    blit_fill(dst, dst_pitch, &body, c);
    rect_t top = { x0 + radius, y0, w - radius * 2, radius };
    blit_fill(dst, dst_pitch, &top, c);
    rect_t bot = { x0 + radius, y0 + h - radius, w - radius * 2, radius };
    blit_fill(dst, dst_pitch, &bot, c);

    int r4 = radius * 4;
    int r4_sq = r4 * r4;
    for (int k = 0; k < 4; k++) {
        int cx = (k & 1) ? (x0 + w - radius) : (x0 + radius);
        int cy = (k & 2) ? (y0 + h - radius) : (y0 + radius);
        for (int dy = 0; dy < radius; dy++) {
            int py = (k & 2) ? (cy + dy) : (cy - 1 - dy);
            uint32_t *row = (uint32_t *)((uint8_t *)dst + (size_t)py * dst_pitch);
            int sy = dy * 4;
            for (int dx = 0; dx < radius; dx++) {
                int px = (k & 1) ? (cx + dx) : (cx - 1 - dx);
                int sx = dx * 4;
                int cov = 0;
                if ((sx + 1) * (sx + 1) + (sy + 1) * (sy + 1) <= r4_sq) cov++;
                if ((sx + 3) * (sx + 3) + (sy + 1) * (sy + 1) <= r4_sq) cov++;
                if ((sx + 1) * (sx + 1) + (sy + 3) * (sy + 3) <= r4_sq) cov++;
                if ((sx + 3) * (sx + 3) + (sy + 3) * (sy + 3) <= r4_sq) cov++;
                if (cov == 4) {
                    row[px] = c;
                } else if (cov > 0) {
                    row[px] = blend_pixel(row[px], c, (uint32_t)(cov * 64 - 1));
                }
            }
        }
    }
}

/* Fast divide-by-255: (v*0x8081)>>23 is exact for v <= 0xFFFFF... use the
 * standard round-up approximation which is off by at most 1 LSB — far
 * cheaper than three hardware divides per glyph pixel. */
static inline uint32_t div255(uint32_t v) {
    return (v + 128 + ((v + 128) >> 8)) >> 8;
}

void blit_glyph_alpha(uint32_t *dst, int dst_pitch, const uint8_t *cov,
                      int bw, int bh, color_t color) {
    uint32_t cr = (color >> 16) & 0xFF, cg = (color >> 8) & 0xFF, cb = color & 0xFF;
    blit_v4 vc = blit_bcast(color);
    blit_v4 vr = blit_bcast(cr), vg = blit_bcast(cg), vb = blit_bcast(cb);
    blit_v4 v255 = blit_bcast(255);
    for (int row = 0; row < bh; row++) {
        const uint8_t *brow = cov + (size_t)row * bw;
        uint32_t *d = (uint32_t *)((uint8_t *)dst + (size_t)row * dst_pitch);
        /* Empty glyph rows are common; skip them before the lane work. */
        uint8_t any = 0;
        for (int i = 0; i < bw; i++) any |= brow[i];
        if (!any) continue;
        int col = 0;
        for (; col + 4 <= bw; col += 4) {
            /* Four coverage bytes at once, then the whole blend as lanes. */
            uint32_t wv;
            __builtin_memcpy(&wv, brow + col, 4);
            blit_v4 a = { wv & 0xFF, (wv >> 8) & 0xFF, (wv >> 16) & 0xFF, wv >> 24 };
            blit_v4 dv = blit_load4(d + col);
            blit_v4 nz = blit_lane_nz(a);
            blit_v4 solid = ~blit_lane_nz(v255 - a);
            blit_v4 partial = nz & ~solid;
            blit_v4 ia = v255 - a;
            blit_v4 dr = (dv >> 16) & 0xFF, dg = (dv >> 8) & 0xFF, db = dv & 0xFF;
            blit_v4 r = blit_div255(vr * a + dr * ia);
            blit_v4 g = blit_div255(vg * a + dg * ia);
            blit_v4 b = blit_div255(vb * a + db * ia);
            blit_v4 blended = (r << 16) | (g << 8) | b;
            blit_store4(d + col, (dv & ~nz) | (vc & solid) | (blended & partial));
        }
        for (; col < bw; col++) {
            uint32_t a = brow[col];
            if (a == 0) continue;
            if (a >= 255) { d[col] = color; continue; }
            uint32_t c0 = d[col];
            uint32_t r = cr * a + ((c0 >> 16) & 0xFF) * (255 - a);
            uint32_t g = cg * a + ((c0 >> 8) & 0xFF) * (255 - a);
            uint32_t b = cb * a + (c0 & 0xFF) * (255 - a);
            d[col] = (div255(r) << 16) | (div255(g) << 8) | div255(b);
        }
    }
}