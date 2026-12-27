#include "theme.h"
#include "../drivers/framebuffer.h"
#include "../lib/string.h"
#include "../lib/printf.h"

/* =========================================================================
 * Flat surface design system
 * ========================================================================= */

/* Dark palette (default).
 *
 * Contrast against the darkest surface each token is drawn on:
 *   text/surface       14.2:1   text/alt          12.8:1
 *   text_muted/alt      6.1:1   accent/alt        4.6:1
 *   accent/bg           5.8:1   border/surface    1.7:1
 * Muted ink stays above 6:1 so secondary text never reads as a wash, the
 * border sits just under 1.7:1 so a 1px outline shows without biting into the
 * surface, and selection is the accent pulled toward the surface so selected
 * text keeps 4.6:1 on top of it. */
static const ui_theme_t theme_dark = {
    .bg            = RGB(0x10, 0x14, 0x18),
    .surface       = RGB(0x17, 0x1B, 0x22),
    .surface_alt   = RGB(0x1F, 0x24, 0x2D),
    .border        = RGB(0x38, 0x41, 0x4E),
    .text          = RGB(0xE6, 0xE9, 0xEF),
    .text_muted    = RGB(0x9A, 0xA3, 0xB2),
    .accent        = RGB(0x4C, 0x8D, 0xFF),
    .accent_hover  = RGB(0x6B, 0xA1, 0xFF),
    .danger        = RGB(0xE5, 0x53, 0x4B),
    .success       = RGB(0x3F, 0xB9, 0x50),
    .warning       = RGB(0xD2, 0x99, 0x22),
    .selection     = RGB(0x3A, 0x66, 0xB4),
    .radius_window = 8,
    .radius_control = 6,
    .radius_pill   = 12
};

/* Light palette.
 *
 *   text/surface      16.6:1   text/alt       15.3:1
 *   text_muted/alt     5.6:1   accent/surface  5.1:1
 *   accent/bg          4.5:1   border/surface  1.6:1
 * The border is darker than the dark palette's because a light surface has to
 * hold its 1px outline against the canvas, and selection is the accent pulled
 * toward white at a smaller weight so selected text keeps 4.6:1. */
static const ui_theme_t theme_light = {
    .bg            = RGB(0xED, 0xEF, 0xF3),
    .surface       = RGB(0xFF, 0xFF, 0xFF),
    .surface_alt   = RGB(0xF4, 0xF6, 0xF9),
    .border        = RGB(0xC8, 0xD0, 0xDA),
    .text          = RGB(0x1B, 0x1F, 0x24),
    .text_muted    = RGB(0x5A, 0x64, 0x70),
    .accent        = RGB(0x0B, 0x5F, 0xFF),
    .accent_hover  = RGB(0x2E, 0x77, 0xFF),
    .danger        = RGB(0xC6, 0x36, 0x2E),
    .success       = RGB(0x15, 0x7F, 0x3D),
    .warning       = RGB(0x9A, 0x67, 0x00),
    .selection     = RGB(0x41, 0x82, 0xFF),
    .radius_window = 8,
    .radius_control = 6,
    .radius_pill   = 12
};

ui_theme_t ui_theme;
bool       ui_theme_dark = true;

void ui_theme_init(void) {
    ui_theme = theme_dark;
    ui_theme_dark = true;
}

void ui_theme_set_dark(bool dark) {
    ui_theme = dark ? theme_dark : theme_light;
    ui_theme_dark = dark;
}

bool ui_theme_is_dark(void) {
    return ui_theme_dark;
}

/* =========================================================================
 * Derived state colours
 *
 * Every interactive colour the renderers paint is mixed out of the live
 * palette, so a runtime theme switch (or a caller passing its own accent)
 * keeps hover, focus and disabled in step instead of drifting on hardcoded
 * pairs. Mixed on the CPU from scalars: a few integer ops per widget.
 * ========================================================================= */

/* Mix one channel of `a` toward `b`; `t` is 0..256 (256 = fully `b`). */
static color_t th_mix(color_t a, color_t b, int t) {
    if (t <= 0) return a;
    if (t >= 256) return b;
    int ar = (int)((a >> 16) & 0xFF), ag = (int)((a >> 8) & 0xFF), ab = (int)(a & 0xFF);
    int br = (int)((b >> 16) & 0xFF), bg = (int)((b >> 8) & 0xFF), bb = (int)(b & 0xFF);
    int r = ar + (br - ar) * t / 256;
    int g = ag + (bg - ag) * t / 256;
    int bl = ab + (bb - ab) * t / 256;
    return RGB(r, g, bl);
}

/* Ink that reads on a filled surface: near-white on dark fills, near-black on
 * light ones. Weighted luma, not relative luminance, but the crossover point
 * matches it closely enough to pick the better of the two inks. */
static color_t th_on(color_t bg) {
    int y = (int)((((bg >> 16) & 0xFF) * 306 +
                   ((bg >> 8) & 0xFF) * 603 +
                   (bg & 0xFF) * 117) >> 10);
    return y < 138 ? RGB(0xF4, 0xF7, 0xFB) : RGB(0x11, 0x15, 0x1A);
}

/* Control fills. Hover steps the surface toward the palette's ink, which reads
 * as a lift on the dark theme and as a shade on the light one; active wears
 * the accent, as the flat language prescribes. */
static color_t th_control_fill(bool hover, bool active) {
    if (active) return ui_theme.accent;
    if (hover) return th_mix(ui_theme.surface, ui_theme.text,
                             ui_theme_dark ? 14 : 8);
    return ui_theme.surface;
}

/* Control borders: a plain outline at rest, one step closer to the ink on
 * hover, the accent's darker rim under an accent fill. */
static color_t th_control_edge(bool hover, bool active) {
    if (active) return ui_theme.accent_hover;
    if (hover) return th_mix(ui_theme.border, ui_theme.text,
                             ui_theme_dark ? 18 : 22);
    return ui_theme.border;
}

/* Disabled controls: inert flat surfaces, a border washed toward the surface,
 * and muted ink pulled well toward the surface — still legible, clearly dead. */
static color_t th_disabled_fill(void) {
    return th_mix(ui_theme.surface, ui_theme.text, ui_theme_dark ? 6 : 4);
}

static color_t th_disabled_edge(void) {
    return th_mix(ui_theme.border, ui_theme.surface, 64);
}

static color_t th_disabled_ink(void) {
    return th_mix(ui_theme.text_muted, ui_theme.surface,
                  ui_theme_dark ? 160 : 110);
}

/* Inner edge of a focus ring on the accent: the accent pulled toward the
 * palette ink, so the ring keeps its 1px edge on both themes. */
static color_t th_accent_rim(color_t accent) {
    return th_mix(accent, ui_theme.text, 48);
}

/* =========================================================================
 * Anti-aliased primitives on the back buffer
 * ========================================================================= */

static void scr_bounds(int *w, int *h) {
    fb_info_t *fb = fb_get_info();
    *w = fb ? (int)fb->width : 1024;
    *h = fb ? (int)fb->height : 768;
}

static void ui_blend(uint32_t *bb, int stride, int x, int y, color_t c,
                     int alpha, int scr_w, int scr_h) {
    if (x < 0 || y < 0 || x >= scr_w || y >= scr_h || alpha <= 0) return;
    if (alpha >= 255) {
        bb[(size_t)y * (size_t)stride + x] = c;
        return;
    }
    uint32_t dst = bb[(size_t)y * (size_t)stride + x];
    uint32_t sr = (c >> 16) & 0xFF, sg = (c >> 8) & 0xFF, sb = c & 0xFF;
    uint32_t dr = (dst >> 16) & 0xFF, dg = (dst >> 8) & 0xFF, db = dst & 0xFF;
    uint32_t a = (uint32_t)alpha;
    uint32_t or_ = (sr * a + dr * (255 - a)) / 255;
    uint32_t og = (sg * a + dg * (255 - a)) / 255;
    uint32_t ob = (sb * a + db * (255 - a)) / 255;
    bb[(size_t)y * (size_t)stride + x] = (or_ << 16) | (og << 8) | ob;
}

static void ui_fill_rect_aa(uint32_t *bb, int stride, const rect_t *r_orig,
                            color_t c, int alpha, int scr_w, int scr_h) {
    if (!bb || !r_orig || r_orig->w <= 0 || r_orig->h <= 0) return;
    /* Copy rect so we can safely clip without modifying the caller's data. */
    rect_t r = *r_orig;
    /* Validate that the rectangle stays within the visible surface bounds.
     * Without this, x1/y1 can exceed scr_w/scr_h, causing y*stride to overflow
     * the backbuffer and trigger a kernel page fault on row[x] access. */
    if (r.x < 0) r.x = 0;
    if (r.y < 0) r.y = 0;
    /* Far edge without forming r->x + r->w: a rect with a garbage origin
     * can wrap the sum and slip past the naive comparison. */
    int x0 = r.x;
    int y0 = r.y;
    int x1 = (r.w <= 0 || x0 > scr_w - r.w) ? scr_w : r.x + r.w;
    int y1 = (r.h <= 0 || y0 > scr_h - r.h) ? scr_h : r.y + r.h;
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    if (x0 >= x1 || y0 >= y1) return;
    for (int y = y0; y < y1; y++) {
        /* Additional safety: ensure row offset stays within plausible framebuffer range.
         * If stride * y exceeds reasonable bounds, skip this row to prevent
         * out-of-bounds write that kills the kernel. */
        if (y >= scr_h || stride <= 0) break;
        uint32_t *row = bb + (size_t)y * (size_t)stride;
        for (int x = x0; x < x1; x++) {
            if (alpha >= 255) row[x] = c;
            else {
                uint32_t dst = row[x];
                uint32_t sr = (c >> 16) & 0xFF, sg = (c >> 8) & 0xFF, sb = c & 0xFF;
                uint32_t dr = (dst >> 16) & 0xFF, dg = (dst >> 8) & 0xFF, db = dst & 0xFF;
                uint32_t a = (uint32_t)alpha;
                uint32_t or_ = (sr * a + dr * (255 - a)) / 255;
                uint32_t og = (sg * a + dg * (255 - a)) / 255;
                uint32_t ob = (sb * a + db * (255 - a)) / 255;
                row[x] = (or_ << 16) | (og << 8) | ob;
            }
        }
    }
}

static void ui_round_rect_aa(uint32_t *bb, int stride, const rect_t *r,
                             int radius, color_t c, int alpha,
                             int scr_w, int scr_h) {
    if (!bb || !r || r->w <= 0 || r->h <= 0) return;
    if (radius * 2 > r->w) radius = r->w / 2;
    if (radius * 2 > r->h) radius = r->h / 2;
    if (radius <= 1) {
        ui_fill_rect_aa(bb, stride, r, c, alpha, scr_w, scr_h);
        return;
    }
    ui_fill_rect_aa(bb, stride, r, c, alpha, scr_w, scr_h);

    /* 4x subpixel corner antialiasing */
    int r4 = radius * 4;
    int r4_sq = r4 * r4;
    int corners[4][2] = {
        { r->x + radius, r->y + radius },
        { r->x + r->w - radius - 1, r->y + radius },
        { r->x + radius, r->y + r->h - radius - 1 },
        { r->x + r->w - radius - 1, r->y + r->h - radius - 1 },
    };
    for (int k = 0; k < 4; k++) {
        int cx = corners[k][0], cy = corners[k][1];
        for (int dy = 0; dy < radius; dy++) {
            for (int dx = 0; dx < radius; dx++) {
                int px = (k & 1) ? (cx + dx) : (cx - radius + 1 + dx);
                int py = (k & 2) ? (cy + dy) : (cy - radius + 1 + dy);
                if (px < 0 || py < 0 || px >= scr_w || py >= scr_h) continue;
                int sx = (px - cx) * 4;
                int sy = (py - cy) * 4;
                int cov = 0;
                if ((sx + 1) * (sx + 1) + (sy + 1) * (sy + 1) <= r4_sq) cov++;
                if ((sx + 3) * (sx + 3) + (sy + 1) * (sy + 1) <= r4_sq) cov++;
                if ((sx + 1) * (sx + 1) + (sy + 3) * (sy + 3) <= r4_sq) cov++;
                if ((sx + 3) * (sx + 3) + (sy + 3) * (sy + 3) <= r4_sq) cov++;
                if (cov == 0) continue;
                ui_blend(bb, stride, px, py, c, (alpha * cov) / 4, scr_w, scr_h);
            }
        }
    }
}

static void ui_round_outline_aa(uint32_t *bb, int stride, const rect_t *r,
                                int radius, color_t c, int thickness, int alpha,
                                int scr_w, int scr_h) {
    if (!bb || !r || r->w <= 0 || r->h <= 0 || thickness <= 0 || alpha <= 0) return;
    if (radius * 2 > r->w) radius = r->w / 2;
    if (radius * 2 > r->h) radius = r->h / 2;
    if (radius <= 1) {
        rect_t e = { r->x, r->y, r->w, thickness };
        ui_fill_rect_aa(bb, stride, &e, c, alpha, scr_w, scr_h);
        e.y = r->y + r->h - thickness;
        ui_fill_rect_aa(bb, stride, &e, c, alpha, scr_w, scr_h);
        e = (rect_t){ r->x, r->y + radius, thickness, r->h - radius * 2 };
        ui_fill_rect_aa(bb, stride, &e, c, alpha, scr_w, scr_h);
        e.x = r->x + r->w - thickness;
        ui_fill_rect_aa(bb, stride, &e, c, alpha, scr_w, scr_h);
        return;
    }
    rect_t top = { r->x + radius, r->y, r->w - radius * 2, thickness };
    ui_fill_rect_aa(bb, stride, &top, c, alpha, scr_w, scr_h);
    rect_t bot = { r->x + radius, r->y + r->h - thickness, r->w - radius * 2, thickness };
    ui_fill_rect_aa(bb, stride, &bot, c, alpha, scr_w, scr_h);
    rect_t lft = { r->x, r->y + radius, thickness, r->h - radius * 2 };
    ui_fill_rect_aa(bb, stride, &lft, c, alpha, scr_w, scr_h);
    rect_t rgt = { r->x + r->w - thickness, r->y + radius, thickness, r->h - radius * 2 };
    ui_fill_rect_aa(bb, stride, &rgt, c, alpha, scr_w, scr_h);

    int ro = radius * radius;
    int inner = radius - thickness;
    int ri = inner > 0 ? inner * inner : 0;
    for (int q = 0; q < 4; q++) {
        int sx = (q & 1) ? 1 : -1, sy = (q & 2) ? 1 : -1;
        int cx = (q & 1) ? (r->x + r->w - radius - 1) : (r->x + radius);
        int cy = (q & 2) ? (r->y + r->h - radius - 1) : (r->y + radius);
        for (int dy = 0; dy <= radius; dy++) {
            for (int dx = 0; dx <= radius; dx++) {
                int d2 = dx * dx + dy * dy;
                if (d2 > ro || d2 < ri) continue;
                for (int t = 0; t < thickness; t++) {
                    int px = cx + sx * (dx - t);
                    int py = cy + sy * (dy - t);
                    ui_blend(bb, stride, px, py, c, alpha, scr_w, scr_h);
                }
            }
        }
    }
}

/* --- Distance-weighted ring band (soft shadow pass) ---------------------
 *
 * ui_round_outline_aa strokes a band with one flat alpha, which is right for a
 * 1px border and wrong for a stacked shadow: each band then shows a hard outer
 * step, and the stack reads as visible stripes. This variant weights alpha
 * across the band by distance from the stroke's inner edge (nearest the shape
 * = brightest) and samples the corners with the same ramp, so a stack of bands
 * sums to a smooth gradient instead of a staircase.
 * ------------------------------------------------------------------------ */

/* Alpha floor at the band's outer edge, as a fraction of 255. The fade stays
 * small and below the per-band alpha drop the caller's stack applies (~11% per
 * 2px at the outermost ring), so composite falloff never reverses direction. */
#define TH_BAND_FADE 236
static int th_band_alpha(int alpha, int t, int thickness) {
    if (thickness <= 1) return alpha;
    return alpha * (255 - ((255 - TH_BAND_FADE) * (thickness - 1 - t) / (thickness - 1))) / 255;
}

static void ui_round_ring_aa(uint32_t *bb, int stride, const rect_t *r,
                             int radius, color_t c, int thickness, int alpha,
                             int scr_w, int scr_h) {
    if (!bb || !r || r->w <= 0 || r->h <= 0 || thickness <= 0 || alpha <= 0) return;
    if (radius * 2 > r->w) radius = r->w / 2;
    if (radius * 2 > r->h) radius = r->h / 2;
    if (thickness > radius) thickness = radius;
    if (radius <= 1) {
        ui_round_outline_aa(bb, stride, r, radius, c, thickness, alpha, scr_w, scr_h);
        return;
    }

    /* Straight edge bands, one pass per row. */
    for (int t = 0; t < thickness; t++) {
        int a = th_band_alpha(alpha, t, thickness);
        if (a <= 0) continue;
        rect_t top = { r->x + radius, r->y + t, r->w - radius * 2, 1 };
        ui_fill_rect_aa(bb, stride, &top, c, a, scr_w, scr_h);
        rect_t bot = { r->x + radius, r->y + r->h - 1 - t, r->w - radius * 2, 1 };
        ui_fill_rect_aa(bb, stride, &bot, c, a, scr_w, scr_h);
        rect_t lft = { r->x + t, r->y + radius, 1, r->h - radius * 2 };
        ui_fill_rect_aa(bb, stride, &lft, c, a, scr_w, scr_h);
        rect_t rgt = { r->x + r->w - 1 - t, r->y + radius, 1, r->h - radius * 2 };
        ui_fill_rect_aa(bb, stride, &rgt, c, a, scr_w, scr_h);
    }

    /* Corner annuli, 4x4 subpixel sampled, with the ramp scaled by how far a
     * pixel sits from the shape's arc. The annulus tests are cheap; only
     * straddling pixels pay for the sampling. */
    int ri = radius - thickness;
    int rq4 = radius * 4;
    int riq4 = ri * 4;
    int o_sq = rq4 * rq4;
    int i_sq = riq4 * riq4;
    int band = o_sq - i_sq;
    if (band <= 0) band = 1;
    int corners[4][2] = {
        { r->x + radius, r->y + radius },
        { r->x + r->w - radius - 1, r->y + radius },
        { r->x + radius, r->y + r->h - radius - 1 },
        { r->x + r->w - radius - 1, r->y + r->h - radius - 1 },
    };
    for (int k = 0; k < 4; k++) {
        int cx = corners[k][0], cy = corners[k][1];
        for (int dy = 0; dy < radius; dy++) {
            for (int dx = 0; dx < radius; dx++) {
                int px = (k & 1) ? (cx + dx) : (cx - radius + 1 + dx);
                int py = (k & 2) ? (cy + dy) : (cy - radius + 1 + dy);
                if (px < 0 || py < 0 || px >= scr_w || py >= scr_h) continue;
                int sx = (px - cx) * 4;
                int sy = (py - cy) * 4;
                int ax = sx < 0 ? -sx : sx, ay = sy < 0 ? -sy : sy;
                int near = (ax - 2) * (ax - 2) + (ay - 2) * (ay - 2);
                int far  = (ax + 2) * (ax + 2) + (ay + 2) * (ay + 2);
                if (far > o_sq) continue;              /* pixel misses the ring */
                if (ri > 0 && near <= i_sq) continue;  /* pixel is interior    */
                int cov = 0;
                for (int oy = -3; oy <= 3; oy += 2) {
                    int syq = sy + oy;
                    for (int ox = -3; ox <= 3; ox += 2) {
                        int sxq = sx + ox;
                        int d = sxq * sxq + syq * syq;
                        if (d > o_sq) continue;
                        if (ri > 0 && d <= i_sq) continue;
                        cov++;
                    }
                }
                if (cov == 0) continue;
                /* Radial ramp: brightest where the band meets the shape arc,
                 * using the same tail (TH_BAND_FADE) as the straight edges so
                 * the corner falloff matches the rest of the ring. */
                int frac = (sx * sx + sy * sy - i_sq) * 256 / band;
                if (frac < 0) frac = 0;
                if (frac > 256) frac = 256;
                int a = (alpha * (TH_BAND_FADE + (255 - TH_BAND_FADE) * frac / 256) / 255) * cov / 16;
                if (a > 0) ui_blend(bb, stride, px, py, c, a, scr_w, scr_h);
            }
        }
    }
}

static void ui_bb_text(uint32_t *bb, int stride, const baked_font_t *font,
                       int tx, int ty, const char *s, color_t text_color) {
    text_draw_bb(bb, stride, font, tx, ty, s, text_color);
}

/* =========================================================================
 * Ambient shadows
 * ========================================================================= */

/* Shadow strength is theme-tuned (th_shadow_peak) and decays with square
 * distance, which is what makes wide panels look lit rather than stamped. Dark
 * surfaces sit close to the desktop canvas, so they need a deeper shadow to
 * separate at all; light surfaces separate on contrast alone and get a tighter,
 * softer one. */
static int th_shadow_peak(void) {
    return ui_theme_dark ? 118 : 84;
}

void ui_bb_ring(uint32_t *bb, int stride, const rect_t *r, int radius,
                color_t c, int thickness, int alpha) {
    if (!bb || !r) return;
    int scr_w, scr_h;
    scr_bounds(&scr_w, &scr_h);
    /* Thickness 1 is a plain stroke (borders, focus rings); above that the
     * distance-weighted pass keeps stacked bands smooth. */
    if (thickness > 1) {
        ui_round_ring_aa(bb, stride, r, radius, c, thickness, alpha, scr_w, scr_h);
        return;
    }
    ui_round_outline_aa(bb, stride, r, radius, c, thickness, alpha, scr_w, scr_h);
}

/* Ambient shadow: a stack of thin rings just outside the rect, whose alpha
 * falls off with distance from the shape. Each ring is only a band (never a
 * filled rect), so the cost is proportional to the perimeter, and because a
 * lower ring's ink bleeds a pixel or two past its band, consecutive rings sum
 * to a continuous ramp instead of a set of hard edges.
 *
 * Only the bands themselves pass through a blend — the interior is overpainted
 * opaque by the caller right after — so this is cheap even on the top bar,
 * which runs every frame. */
#define TH_SHADOW_BANDS 5

void ui_drop_shadow(uint32_t *bb, int stride, const rect_t *r, int radius) {
    if (!bb || !r) return;
    int peak = th_shadow_peak();
    /* Slight downward bias: light from above, panel floating over the canvas. */
    for (int i = 0; i < TH_SHADOW_BANDS; i++) {
        int d = 2 + i * 2;                       /* distance from the shape */
        int a = peak * (TH_SHADOW_BANDS - i) / (TH_SHADOW_BANDS + 1);
        if (a <= 0) continue;
        /* Ring `d` covers the band [d - 2, d]: stroke 2px inside the rect that
         * has been inflated by d, and let the pass fade the band's outer row. */
        rect_t band = { r->x - d, r->y - d + 3, r->w + 2 * d, r->h + 2 * d };
        ui_bb_ring(bb, stride, &band, radius + d, RGB(0, 0, 0), 2, a);
    }
}

/* =========================================================================
 * Public flat-surface renderers
 * ========================================================================= */

void ui_render_panel(uint32_t *bb, int stride, const rect_t *r) {
    if (!bb || !r || r->w <= 0 || r->h <= 0) return;
    int scr_w, scr_h;
    scr_bounds(&scr_w, &scr_h);
    ui_drop_shadow(bb, stride, r, ui_theme.radius_window);
    ui_round_rect_aa(bb, stride, r, ui_theme.radius_window, ui_theme.surface, 255, scr_w, scr_h);
    ui_round_outline_aa(bb, stride, r, ui_theme.radius_window, ui_theme.border, 1, 255, scr_w, scr_h);
}

/* Flat input: alt-surface fill, 1px border, plus an optional accent focus ring
 * just outside it so a focused field stays legible when the caret blinks. */
void ui_render_field_focus(uint32_t *bb, int stride, const rect_t *r,
                           bool focused) {
    if (!bb || !r || r->w <= 0 || r->h <= 0) return;
    int scr_w, scr_h;
    scr_bounds(&scr_w, &scr_h);
    ui_round_rect_aa(bb, stride, r, ui_theme.radius_control, ui_theme.surface_alt, 255, scr_w, scr_h);
    ui_round_outline_aa(bb, stride, r, ui_theme.radius_control, ui_theme.border, 1, 255, scr_w, scr_h);
    if (focused)
        ui_focus_ring(bb, stride, r, ui_theme.radius_control, ui_theme.accent);
}

void ui_render_field(uint32_t *bb, int stride, const rect_t *r) {
    ui_render_field_focus(bb, stride, r, false);
}

/* Flat button body shared by the plain and extended entry points, so there is
 * exactly one place where interaction states are decided. */
static void ui_draw_button_bb(uint32_t *bb, int stride, const rect_t *r,
                              const char *label, const baked_font_t *font,
                              bool hover, bool active, color_t text_color) {
    int scr_w, scr_h;
    scr_bounds(&scr_w, &scr_h);
    ui_round_rect_aa(bb, stride, r, ui_theme.radius_control,
                     th_control_fill(hover, active), 255, scr_w, scr_h);
    ui_round_outline_aa(bb, stride, r, ui_theme.radius_control,
                        th_control_edge(hover, active), 1, 255, scr_w, scr_h);
    if (label && font) {
        int lw = text_width(font, label);
        int lx = r->x + (r->w - lw) / 2;
        int ly = r->y + (r->h - font->line_height) / 2;
        ui_bb_text(bb, stride, font, lx, ly, label,
                   active ? th_on(ui_theme.accent) : text_color);
    }
}

void ui_render_button(uint32_t *bb, int stride, const rect_t *r,
                      const char *label, const baked_font_t *font,
                      bool hover, bool active, color_t text_color) {
    if (!bb || !r || r->w <= 0 || r->h <= 0) return;
    ui_draw_button_bb(bb, stride, r, label, font, hover, active, text_color);
}

void ui_render_button_ex(uint32_t *bb, int stride, const rect_t *r,
                         const char *label, const baked_font_t *font,
                         bool hover, bool active, bool focus, bool disabled,
                         color_t text_color) {
    if (!bb || !r || r->w <= 0 || r->h <= 0) return;
    if (disabled) {
        int scr_w, scr_h;
        scr_bounds(&scr_w, &scr_h);
        ui_round_rect_aa(bb, stride, r, ui_theme.radius_control,
                         th_disabled_fill(), 255, scr_w, scr_h);
        ui_round_outline_aa(bb, stride, r, ui_theme.radius_control,
                            th_disabled_edge(), 1, 255, scr_w, scr_h);
        if (label && font) {
            int lw = text_width(font, label);
            int lx = r->x + (r->w - lw) / 2;
            int ly = r->y + (r->h - font->line_height) / 2;
            ui_bb_text(bb, stride, font, lx, ly, label, th_disabled_ink());
        }
        return;
    }
    ui_draw_button_bb(bb, stride, r, label, font, hover, active, text_color);
    if (focus) ui_focus_ring(bb, stride, r, ui_theme.radius_control,
                             ui_theme.accent);
}

void ui_render_notification(uint32_t *bb, int stride,
                            int x, int y, int w, int h,
                            const char *title, const char *msg,
                            color_t accent) {
    rect_t r = { x, y, w, h };
    ui_render_panel(bb, stride, &r);
    int scr_w, scr_h;
    scr_bounds(&scr_w, &scr_h);
    /* Accent edge: a 1px pill flush to the window border, so the toast reads
     * as a card with an accent seam rather than a floating stripe. */
    rect_t badge = { x + 12, y + 12, 4, h - 24 };
    ui_round_rect_aa(bb, stride, &badge, 2, accent, 255, scr_w, scr_h);
    if (title)
        ui_bb_text(bb, stride, font_bold(), x + 26, y + 10, title, ui_theme.text);
    if (msg) {
        /* Clamp so a long line cannot overflow the card. */
        int avail = w - 38;
        int mw = text_width(font_ui(), msg);
        if (mw > avail) {
            char buf[128];
            size_t n = strlen(msg);
            if (n > sizeof(buf) - 4) n = sizeof(buf) - 4;
            memcpy(buf, msg, n);
            buf[n] = '\0';
            while (n > 0 && text_width(font_ui(), buf) > avail - 8) {
                buf[--n] = '\0';
            }
            buf[n] = '.'; buf[n + 1] = '.'; buf[n + 2] = '.'; buf[n + 3] = '\0';
            ui_bb_text(bb, stride, font_ui(), x + 26, y + 30, buf,
                       ui_theme.text_muted);
        } else {
            ui_bb_text(bb, stride, font_ui(), x + 26, y + 30, msg,
                       ui_theme.text_muted);
        }
    }
}

void ui_render_tooltip(uint32_t *bb, int stride,
                       int x, int y, const char *text) {
    if (!text || !bb) return;
    int tw = text_width(font_ui(), text);
    /* Tooltips stay flat and wordless: no living border, no arrow. Height comes
     * from the font so the tooltip does not get a cramped hardcoded strip. */
    rect_t r = { x, y, tw + 16, font_ui()->line_height + 8 };
    ui_render_panel(bb, stride, &r);
    int ty = y + (r.h - font_ui()->line_height) / 2;
    ui_bb_text(bb, stride, font_ui(), x + 8, ty, text, ui_theme.text);
}

/* --- Surface variants --- */

void ui_surface_card(surface_t *s, const rect_t *area, const char *title) {
    if (!s || !area) return;
    surface_rounded_fill(s, area, ui_theme.radius_control, ui_theme.surface);
    surface_rounded_outline(s, area, ui_theme.radius_control, ui_theme.border, 1);
    if (title) {
        rect_t hdr = { area->x, area->y, area->w, 22 };
        surface_rounded_fill(s, &hdr, ui_theme.radius_control, ui_theme.surface_alt);
        text_draw(s, font_bold(), area->x + 10, area->y + 4, title, ui_theme.text);
    }
}

void ui_surface_button(surface_t *s, const rect_t *r,
                       const char *label, const baked_font_t *font,
                       bool hover, bool active, color_t text_color) {
    if (!s || !r) return;
    color_t fill = active ? ui_theme.accent : (hover ? th_control_fill(true, false) : ui_theme.surface);
    color_t edge = active ? ui_theme.accent_hover : (hover ? th_control_edge(true, false) : ui_theme.border);
    surface_rounded_fill(s, r, ui_theme.radius_control, fill);
    surface_rounded_outline(s, r, ui_theme.radius_control, edge, 1);
    if (label && font) {
        text_draw(s, font, r->x + (r->w - text_width(font, label)) / 2,
                  r->y + 6, label, active ? th_on(ui_theme.accent) : text_color);
    }
}

void ui_surface_button_ex(surface_t *s, const rect_t *r,
                          const char *label, const baked_font_t *font,
                          bool hover, bool active, bool focus, bool disabled,
                          color_t text_color) {
    if (!s || !r) return;
    if (disabled) {
        surface_rounded_fill(s, r, ui_theme.radius_control, th_disabled_fill());
        surface_rounded_outline(s, r, ui_theme.radius_control,
                                th_disabled_edge(), 1);
        if (label && font) {
            text_draw(s, font, r->x + (r->w - text_width(font, label)) / 2,
                      r->y + 6, label, th_disabled_ink());
        }
        return;
    }
    ui_surface_button(s, r, label, font, hover, active, text_color);
    if (focus) {
        /* Surface-side focus ring: same geometry as ui_focus_ring, stroked two
         * pixels outside the button so it clears the button's 1px border. */
        rect_t ring = { r->x - 2, r->y - 2, r->w + 4, r->h + 4 };
        surface_rounded_outline(s, &ring, ui_theme.radius_control + 2,
                                ui_theme.accent, 1);
    }
}

void ui_surface_textfield(surface_t *s, const rect_t *r,
                          const char *text, const char *placeholder,
                          bool focused) {
    if (!s || !r) return;
    surface_rounded_fill(s, r, ui_theme.radius_control, ui_theme.surface_alt);
    surface_rounded_outline(s, r, ui_theme.radius_control,
                            focused ? ui_theme.accent : ui_theme.border, 1);
    if (text && text[0]) {
        text_draw(s, font_ui(), r->x + 8, r->y + 6, text, ui_theme.text);
    } else if (placeholder) {
        text_draw(s, font_ui(), r->x + 8, r->y + 6, placeholder, ui_theme.text_muted);
    }
}

void ui_surface_textfield_focus(surface_t *s, const rect_t *r,
                                const char *text, const char *placeholder) {
    if (!s || !r) return;
    ui_surface_textfield(s, r, text, placeholder, true);
    /* Focus seam: a 1px accent ring drawn just inside the field, so a focused
     * input reads as inset rather than outlined twice over. */
    rect_t seam = { r->x + 1, r->y + 1, r->w - 2, r->h - 2 };
    if (seam.w <= 0 || seam.h <= 0) return;
    surface_rounded_outline(s, &seam, ui_theme.radius_control,
                            th_mix(ui_theme.accent, ui_theme.surface, 96), 1);
}

/* --- Additive flat-surface helpers -------------------------------------- */

/* 1px accent focus ring. Stroked two pixels outside the target rect (and with
 * a matching radius bump) so it never sits on top of the control's own border. */
void ui_focus_ring(uint32_t *bb, int stride, const rect_t *r, int radius,
                   color_t c) {
    if (!bb || !r) return;
    int scr_w, scr_h;
    scr_bounds(&scr_w, &scr_h);
    rect_t ring = { r->x - 2, r->y - 2, r->w + 4, r->h + 4 };
    if (ring.w <= 0 || ring.h <= 0) return;
    ui_round_outline_aa(bb, stride, &ring, radius + 2, c, 1, 255, scr_w, scr_h);
}

/* Accent pill with a centered label. Flat on purpose: solid accent fill, no
 * shadow, no gradient. Ink is picked for contrast against the accent so any
 * accent colour (the caller may pass a semantic colour) still reads. */
void ui_render_badge(uint32_t *bb, int stride, const rect_t *r,
                     const char *label, color_t accent) {
    if (!bb || !r || !label || r->w <= 0 || r->h <= 0) return;
    int scr_w, scr_h;
    scr_bounds(&scr_w, &scr_h);
    int rad = ui_theme.radius_pill;
    if (rad * 2 > r->w) rad = r->w / 2;
    if (rad * 2 > r->h) rad = r->h / 2;
    ui_round_rect_aa(bb, stride, r, rad, accent, 255, scr_w, scr_h);
    /* Rim: accent pulled toward the palette ink, so the pill keeps an edge on
     * the light theme too without adding a second colour. */
    ui_round_outline_aa(bb, stride, r, rad, th_accent_rim(accent), 1, 255,
                        scr_w, scr_h);
    if (!font_bold()) return;
    int lw = text_width(font_bold(), label);
    int lx = r->x + (r->w - lw) / 2;
    int ly = r->y + (r->h - font_bold()->line_height) / 2;
    ui_bb_text(bb, stride, font_bold(), lx, ly, label, th_on(accent));
}

/* =========================================================================
 * VGA palette + DPI scaling (unchanged)
 * ========================================================================= */

/* VGA colour indices, matching the kernel vga_color_t enum.
 * Keep this in sync with kernel/vtty.h's vga_color_t enum. */
#define VGA_COLOR_COUNT 16

/* The 16 ANSI colours as 0x00RRGGBB, matching what the vty cells reference. */
const color_t vga_to_rgb[16] = {
    RGB(0x1A, 0x1A, 0x1A),  /* 0 black          */
    RGB(0xE0, 0x4F, 0x5F),  /* 1 red            */
    RGB(0x5A, 0xC8, 0x7A),  /* 2 green          */
    RGB(0xE8, 0xB0, 0x4A),  /* 3 yellow         */
    RGB(0x4C, 0x8D, 0xF6),  /* 4 blue           */
    RGB(0xC0, 0x6C, 0xE8),  /* 5 magenta        */
    RGB(0x4C, 0xC5, 0xD6),  /* 6 cyan           */
    RGB(0xC8, 0xD4, 0xE4),  /* 7 white          */
    RGB(0x5A, 0x63, 0x73),  /* 8 bright black   */
    RGB(0xFF, 0x7B, 0x87),  /* 9 bright red     */
    RGB(0x7D, 0xE3, 0xA2),  /* 10 bright green  */
    RGB(0xFF, 0xD1, 0x7A),  /* 11 bright yellow */
    RGB(0x7A, 0xAE, 0xFF),  /* 12 bright blue   */
    RGB(0xDE, 0x9C, 0xFF),  /* 13 bright magenta*/
    RGB(0x7A, 0xE2, 0xF0),  /* 14 bright cyan   */
    RGB(0xFF, 0xFF, 0xFF)   /* 15 bright white  */
};

static int g_current_dpi = DPI_DEFAULT;

int theme_get_dpi(void) {
    return g_current_dpi;
}

void theme_set_dpi(int dpi) {
    if (dpi < 72) dpi = 72;
    if (dpi > 288) dpi = 288;
    g_current_dpi = dpi;
}

int theme_scale(int px) {
    return (px * g_current_dpi + 48) / 96;
}

color_t vga_color_rgb(int idx, bool bright) {
    if (idx < 0 || idx >= VGA_COLOR_COUNT) idx = 0;
    if (bright) {
        /* Use the bright variant: indices 8-15 */
        if (idx < 8) idx = 8;
        return vga_to_rgb[idx];
    } else {
        /* Use the normal variant: indices 0-7 */
        if (idx >= 8) idx = 0;
        return vga_to_rgb[idx];
    }
}
