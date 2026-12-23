#include "surface.h"
#include "../lib/string.h"
#include "../kernel/heap.h"
#include "../drivers/framebuffer.h"

surface_t *surface_create(int w, int h) {
    if (w <= 0 || h <= 0) return NULL;
    surface_t *s = kzalloc(sizeof(surface_t));
    if (!s) return NULL;
    s->pixels = kmalloc((size_t)w * h * 4);
    if (!s->pixels) { kfree(s); return NULL; }
    s->w = w;
    s->h = h;
    s->pitch = w * 4;
    s->full_damage = true;
    return s;
}

void surface_destroy(surface_t *s) {
    if (!s) return;
    if (s->pixels) kfree(s->pixels);
    kfree(s);
}

void surface_clear(surface_t *s, color_t c) {
    if (!s || !s->pixels) return;
    rect_t all = { 0, 0, s->w, s->h };
    blit_fill(s->pixels, s->pitch, &all, c);
    surface_damage_all(s);
}

void surface_damage_all(surface_t *s) {
    if (!s) return;
    s->full_damage = true;
    s->damage_count = 0;
}

void surface_clear_damage(surface_t *s) {
    if (!s) return;
    s->full_damage = false;
    s->damage_count = 0;
}

void surface_damage(surface_t *s, const rect_t *r) {
    if (!s || rect_is_empty(r)) return;
    if (s->full_damage) return;
    rect_t c = *r;
    if (c.x < 0) { c.w += c.x; c.x = 0; }
    if (c.y < 0) { c.h += c.y; c.y = 0; }
    if (c.x + c.w > s->w) c.w = s->w - c.x;
    if (c.y + c.h > s->h) c.h = s->h - c.y;
    if (c.w <= 0 || c.h <= 0) return;
    if (s->damage_count < (int)ARRAY_SIZE(s->damage)) {
        s->damage[s->damage_count++] = c;
    } else {
        s->full_damage = true;
        s->damage_count = 0;
    }
}

bool surface_damage_rect(surface_t *s, rect_t *out) {
    if (!s) return false;
    if (s->full_damage) {
        if (out) { out->x = 0; out->y = 0; out->w = s->w; out->h = s->h; }
        return true;
    }
    if (s->damage_count == 0) return false;
    if (out) *out = s->damage[0];
    for (int i = 1; i < s->damage_count; i++) {
        rect_union(out, &s->damage[i], out);
    }
    return true;
}

void surface_pixel(surface_t *s, int x, int y, color_t c) {
    if (!s || x < 0 || y < 0 || x >= s->w || y >= s->h) return;
    ((uint32_t *)((uint8_t *)s->pixels + (size_t)y * s->pitch))[x] = c;
}

/* Clip a rect to a surface's bounds with overflow-safe arithmetic. The blit
 * layer clamps against the framebuffer, which is right for the back buffer
 * but wrong for a small surface (a 64x64 icon filled with a screen-sized
 * rect would write megabytes past it). Surfaces know their own size, so
 * the entry points below clip here. Returns false when nothing is left. */
static bool surface_clip(const surface_t *s, const rect_t *r,
                         int *ox, int *oy, int *ow, int *oh) {
    if (!s || !r || s->w <= 0 || s->h <= 0 || r->w <= 0 || r->h <= 0) return false;
    int x1 = (r->x > s->w - r->w) ? s->w : r->x + r->w;
    int y1 = (r->y > s->h - r->h) ? s->h : r->y + r->h;
    *ox = r->x < 0 ? 0 : r->x;
    *oy = r->y < 0 ? 0 : r->y;
    if (x1 < *ox) x1 = *ox;
    if (y1 < *oy) y1 = *oy;
    *ow = x1 - *ox;
    *oh = y1 - *oy;
    return *ow > 0 && *oh > 0;
}

void surface_fill_rect(surface_t *s, const rect_t *r, color_t c) {
    int x0, y0, w, h;
    if (!surface_clip(s, r, &x0, &y0, &w, &h)) return;
    rect_t vis = { x0, y0, w, h };
    blit_fill(s->pixels, s->pitch, &vis, c);
    surface_damage(s, &vis);
}

void surface_gradient_v(surface_t *s, const rect_t *r, color_t top, color_t bottom) {
    int x0, y0, w, h;
    if (!surface_clip(s, r, &x0, &y0, &w, &h)) return;
    rect_t vis = { x0, y0, w, h };
    blit_vertical_gradient(s->pixels, s->pitch, &vis, top, bottom);
    surface_damage(s, &vis);
}

void surface_horizontal_gradient(surface_t *s, const rect_t *r, color_t left, color_t right) {
    if (!s || rect_is_empty(r)) return;
    for (int y = 0; y < r->h; y++) {
        for (int x = 0; x < r->w; x++) {
            uint32_t t = r->w > 1 ? (uint32_t)((uint64_t)x * 255 / (uint64_t)(r->w - 1)) : 0;
            uint32_t sr = (left >> 16) & 0xFF, sg = (left >> 8) & 0xFF, sb = left & 0xFF;
            uint32_t er = (right >> 16) & 0xFF, eg = (right >> 8) & 0xFF, eb = right & 0xFF;
            uint32_t rr = sr + (((er - sr) * t) >> 8);
            uint32_t gg = sg + (((eg - sg) * t) >> 8);
            uint32_t bb = sb + (((eb - sb) * t) >> 8);
            surface_pixel(s, r->x + x, r->y + y, (rr << 16) | (gg << 8) | bb);
        }
    }
    surface_damage(s, r);
}

void surface_rect_outline(surface_t *s, const rect_t *r, color_t c, int thickness) {
    if (!s || rect_is_empty(r) || thickness <= 0) return;
    rect_t top    = { r->x, r->y, r->w, thickness };
    rect_t bottom = { r->x, r->y + r->h - thickness, r->w, thickness };
    rect_t left   = { r->x, r->y + thickness, thickness, r->h - thickness * 2 };
    rect_t right  = { r->x + r->w - thickness, r->y + thickness, thickness, r->h - thickness * 2 };
    surface_fill_rect(s, &top, c);
    surface_fill_rect(s, &bottom, c);
    surface_fill_rect(s, &left, c);
    surface_fill_rect(s, &right, c);
}

void surface_pixel_blend(surface_t *s, int x, int y, color_t c, uint32_t alpha) {
    if (!s || x < 0 || y < 0 || x >= s->w || y >= s->h || alpha == 0) return;
    if (alpha >= 255) {
        s->pixels[y * s->w + x] = c;
        return;
    }
    uint32_t d = s->pixels[y * s->w + x];
    uint32_t inv = 256 - alpha;
    uint32_t r = (((d >> 16) & 0xFF) * inv + (((c >> 16) & 0xFF) * alpha)) >> 8;
    uint32_t g = (((d >> 8) & 0xFF) * inv + (((c >> 8) & 0xFF) * alpha)) >> 8;
    uint32_t b = ((d & 0xFF) * inv + ((c & 0xFF) * alpha)) >> 8;
    s->pixels[y * s->w + x] = (r << 16) | (g << 8) | b;
}

/* Rounded corners with 4x subpixel coverage antialiasing */
void surface_rounded_fill(surface_t *s, const rect_t *r, int radius, color_t c) {
    if (!s || rect_is_empty(r)) return;
    if (radius <= 0) { surface_fill_rect(s, r, c); return; }
    if (radius * 2 > r->w) radius = r->w / 2;
    if (radius * 2 > r->h) radius = r->h / 2;

    rect_t body = { r->x, r->y + radius, r->w, r->h - radius * 2 };
    surface_fill_rect(s, &body, c);
    rect_t top = { r->x + radius, r->y, r->w - radius * 2, radius };
    rect_t bot = { r->x + radius, r->y + r->h - radius, r->w - radius * 2, radius };
    surface_fill_rect(s, &top, c);
    surface_fill_rect(s, &bot, c);

    int r_sub = radius * 4;
    int r_sub_sq = r_sub * r_sub;

    for (int k = 0; k < 4; k++) {
        int cx = (k & 1) ? (r->x + r->w - radius) : (r->x + radius);
        int cy = (k & 2) ? (r->y + r->h - radius) : (r->y + radius);

        for (int dy = 0; dy < radius; dy++) {
            int py = (k & 2) ? (cy + dy) : (cy - 1 - dy);
            for (int dx = 0; dx < radius; dx++) {
                int px = (k & 1) ? (cx + dx) : (cx - 1 - dx);

                int sx = dx * 4;
                int sy = dy * 4;
                int cov = 0;
                if ((sx + 1) * (sx + 1) + (sy + 1) * (sy + 1) <= r_sub_sq) cov++;
                if ((sx + 3) * (sx + 3) + (sy + 1) * (sy + 1) <= r_sub_sq) cov++;
                if ((sx + 1) * (sx + 1) + (sy + 3) * (sy + 3) <= r_sub_sq) cov++;
                if ((sx + 3) * (sx + 3) + (sy + 3) * (sy + 3) <= r_sub_sq) cov++;

                if (cov == 4) {
                    surface_pixel(s, px, py, c);
                } else if (cov > 0) {
                    surface_pixel_blend(s, px, py, c, cov * 64 - 1);
                }
            }
        }
    }
}

void surface_rounded_outline(surface_t *s, const rect_t *r, int radius, color_t c,
                             int thickness) {
    if (!s || rect_is_empty(r) || thickness <= 0) return;
    if (radius <= 0) { surface_rect_outline(s, r, c, thickness); return; }
    if (radius * 2 > r->w) radius = r->w / 2;
    if (radius * 2 > r->h) radius = r->h / 2;

    /* Top, bottom, left, right straight segments */
    rect_t top = { r->x + radius, r->y, r->w - radius * 2, thickness };
    rect_t bot = { r->x + radius, r->y + r->h - thickness, r->w - radius * 2, thickness };
    rect_t left = { r->x, r->y + radius, thickness, r->h - radius * 2 };
    rect_t right = { r->x + r->w - thickness, r->y + radius, thickness, r->h - radius * 2 };
    surface_fill_rect(s, &top, c);
    surface_fill_rect(s, &bot, c);
    surface_fill_rect(s, &left, c);
    surface_fill_rect(s, &right, c);

    int r_out_sub = radius * 4;
    int r_out_sq = r_out_sub * r_out_sub;
    int r_in = radius - thickness;
    int r_in_sub = r_in > 0 ? r_in * 4 : 0;
    int r_in_sq = r_in_sub * r_in_sub;

    for (int k = 0; k < 4; k++) {
        int cx = (k & 1) ? (r->x + r->w - radius) : (r->x + radius);
        int cy = (k & 2) ? (r->y + r->h - radius) : (r->y + radius);

        for (int dy = 0; dy < radius; dy++) {
            int py = (k & 2) ? (cy + dy) : (cy - 1 - dy);
            for (int dx = 0; dx < radius; dx++) {
                int px = (k & 1) ? (cx + dx) : (cx - 1 - dx);

                int sx = dx * 4;
                int sy = dy * 4;
                int cov = 0;
                #define SUB_TEST(ox, oy) { \
                    int d2 = (sx + ox) * (sx + ox) + (sy + oy) * (sy + oy); \
                    if (d2 <= r_out_sq && d2 >= r_in_sq) cov++; \
                }
                SUB_TEST(1, 1);
                SUB_TEST(3, 1);
                SUB_TEST(1, 3);
                SUB_TEST(3, 3);
                #undef SUB_TEST

                if (cov == 4) {
                    surface_pixel(s, px, py, c);
                } else if (cov > 0) {
                    surface_pixel_blend(s, px, py, c, cov * 64 - 1);
                }
            }
        }
    }
}

void surface_blit_surface(surface_t *dst, const surface_t *src, int x, int y) {
    if (!dst || !src) return;
    rect_t r = { x, y, src->w, src->h };
    rect_t clip = { 0, 0, dst->w, dst->h };
    rect_t vis;
    if (!rect_intersect(&r, &clip, &vis)) return;
    blit_copy_offset(dst->pixels, dst->pitch, vis.x, vis.y,
                     src->pixels, src->pitch, vis.x - x, vis.y - y, vis.w, vis.h);
    surface_damage(dst, &vis);
}

void surface_present(surface_t *s, int dx, int dy, const rect_t *src) {
    uint32_t *bb = fb_get_backbuffer();
    if (!bb || !s) return;
    rect_t clip = { 0, 0, fb_get_info()->width, fb_get_info()->height };
    rect_t dest = { dx + (src ? src->x : 0), dy + (src ? src->y : 0),
                    src ? src->w : s->w, src ? src->h : s->h };
    rect_t vis;
    if (!rect_intersect(&dest, &clip, &vis)) return;
    /* Source origin is the visible rect shifted back by the dest offset. */
    int sx = (src ? src->x : 0) + (vis.x - dest.x);
    int sy = (src ? src->y : 0) + (vis.y - dest.y);
    blit_copy_offset(bb, fb_get_stride() * 4, vis.x, vis.y,
                     s->pixels, s->pitch, sx, sy, vis.w, vis.h);
    fb_add_damage(vis.x, vis.y, vis.w, vis.h);
}

/* ---- scaled / alpha / rounded present ------------------------------------ */

/* 0-255 coverage of a rounded rect (dest space, rect origin at 0,0) for one
 * pixel. 4x4 subpixel taps, same scheme as surface_rounded_fill. */
static int rr_coverage(int x, int y, int w, int h, int r) {
    if (r <= 0) return 255;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    if (r <= 0) return 255;
    /* Only the four r-by-r corner boxes can be partial; everything else is
     * fully covered. */
    bool cx = (x < r) || (x >= w - r);
    bool cy = (y < r) || (y >= h - r);
    if (!(cx && cy)) return 255;

    int ccx, ccy;
    if (x < r && y < r)            { ccx = r;     ccy = r;     }
    else if (x >= w - r && y < r)  { ccx = w - r; ccy = r;     }
    else if (x < r)                { ccx = r;     ccy = h - r; }
    else                           { ccx = w - r; ccy = h - r; }

    int r4 = r * 4, r4sq = r4 * r4;
    int cov = 0;
    for (int sy = 1; sy <= 3; sy += 2) {
        for (int sx = 1; sx <= 3; sx += 2) {
            int ddx = (x * 4 + sx) - ccx * 4;
            int ddy = (y * 4 + sy) - ccy * 4;
            if (ddx * ddx + ddy * ddy <= r4sq) cov++;
        }
    }
    if (cov == 4) return 255;
    int a = cov * 64 - 1;
    return a < 0 ? 0 : a;
}

static inline uint32_t px_blend_over(uint32_t d, uint32_t s, uint32_t a) {
    if (a >= 255) return s;
    uint32_t r = (((s >> 16) & 0xFF) * a + ((d >> 16) & 0xFF) * (255 - a)) >> 8;
    uint32_t g = (((s >> 8) & 0xFF) * a + ((d >> 8) & 0xFF) * (255 - a)) >> 8;
    uint32_t b = ((s & 0xFF) * a + (d & 0xFF) * (255 - a)) >> 8;
    return (r << 16) | (g << 8) | b;
}

void surface_present_fx(surface_t *s, int dx, int dy, int dw, int dh,
                        int alpha, int radius) {
    uint32_t *bb = fb_get_backbuffer();
    if (!bb || !s || !s->pixels) return;
    fb_info_t *fb = fb_get_info();
    if (!fb) return;
    if (dw <= 0 || dh <= 0 || alpha <= 0) return;
    if (alpha > 255) alpha = 255;
    if (radius < 0) radius = 0;
    if (radius * 2 > dw) radius = dw / 2;
    if (radius * 2 > dh) radius = dh / 2;

    /* Clip the dest rect to the screen. */
    int cx0 = dx < 0 ? 0 : dx;
    int cy0 = dy < 0 ? 0 : dy;
    int cx1 = dx + dw > (int)fb->width  ? (int)fb->width  : dx + dw;
    int cy1 = dy + dh > (int)fb->height ? (int)fb->height : dy + dh;
    if (cx0 >= cx1 || cy0 >= cy1) return;
    int stride = fb_get_stride();
    bool identity = (dw == s->w && dh == s->h);

    if (identity && alpha >= 255) {
        /* Fast path: memcpy row spans; only corner-box pixels need coverage. */
        for (int y = cy0; y < cy1; y++) {
            int ly = y - dy;
            const uint32_t *srow = (const uint32_t *)((const uint8_t *)s->pixels +
                                  (size_t)ly * s->pitch);
            uint32_t *drow = bb + (size_t)y * (size_t)stride;
            int lx0 = cx0 - dx, lx1 = cx1 - dx;   /* visible src x range */
            if (lx0 < 0) lx0 = 0;
            if (lx1 > dw) lx1 = dw;
            if (lx0 >= lx1) continue;
            bool corner_row = (ly < radius) || (ly >= dh - radius);
            if (!corner_row) {
                memcpy(drow + cx0, srow + lx0, (size_t)(lx1 - lx0) * 4);
                continue;
            }
            /* Corner row: per-pixel in the two r-wide side zones, memcpy
             * through the middle where coverage is always full. */
            int mid0 = lx0 > radius ? lx0 : radius;
            int mid1 = lx1 < dw - radius ? lx1 : dw - radius;
            if (mid0 < mid1)
                memcpy(drow + dx + mid0, srow + mid0,
                       (size_t)(mid1 - mid0) * 4);
            int lz1 = lx1 < radius ? lx1 : radius;
            for (int lx = lx0; lx < lz1; lx++) {
                int cov = rr_coverage(lx, ly, dw, dh, radius);
                if (cov > 0) drow[dx + lx] = px_blend_over(drow[dx + lx], srow[lx], cov);
            }
            int rz0 = lx0 > dw - radius ? lx0 : dw - radius;
            for (int lx = rz0; lx < lx1; lx++) {
                int cov = rr_coverage(lx, ly, dw, dh, radius);
                if (cov > 0) drow[dx + lx] = px_blend_over(drow[dx + lx], srow[lx], cov);
            }
        }
        fb_add_damage(cx0, cy0, cx1 - cx0, cy1 - cy0);
        return;
    }

    /* General path: scaled and/or translucent presents. */
    for (int y = cy0; y < cy1; y++) {
        int ly = y - dy;
        int sy = identity ? ly : (int)(((int64_t)ly * s->h) / dh);
        if (sy < 0) sy = 0;
        if (sy >= s->h) sy = s->h - 1;
        const uint32_t *srow = (const uint32_t *)((const uint8_t *)s->pixels +
                              (size_t)sy * s->pitch);
        uint32_t *drow = bb + (size_t)y * (size_t)stride;
        for (int x = cx0; x < cx1; x++) {
            int lx = x - dx;
            int cov = rr_coverage(lx, ly, dw, dh, radius);
            if (cov <= 0) continue;
            int sx = identity ? lx : (int)(((int64_t)lx * s->w) / dw);
            if (sx < 0) sx = 0;
            if (sx >= s->w) sx = s->w - 1;
            uint32_t a = ((uint32_t)alpha * (uint32_t)cov) / 255;
            if (a <= 0) continue;
            drow[x] = px_blend_over(drow[x], srow[sx], a);
        }
    }
    fb_add_damage(cx0, cy0, cx1 - cx0, cy1 - cy0);
}
