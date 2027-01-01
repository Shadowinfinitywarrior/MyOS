#include "theme.h"
#include "input.h"
#include "../drivers/framebuffer.h"
#include "../lib/string.h"
#include "../lib/printf.h"

/* =========================================================================
 * MyOS Flat Surface Design System
 *
 * Neutral Dark palette (default, preset 0) - restrained neutral OS tokens.
 *   bg          #1E1E1E   surface    #242424   surface_alt #2E2E2E
 *   hover       #353535   border     #3D3D3D
 *   text        #ECECEC   text_muted #A0A0A0   text_dim    #707070
 *   accent      #3584E4   (runtime overridable via ui_theme_set_accent)
 *
 * Clean Light palette (preset 1) - calm neutral warm gray + crisp white.
 *   bg          #F6F5F4   surface    #FFFFFF  elevated #EBEAE8
 *   border      #D3D2CF   text       #1E1E1E   #5E5C64
 *
 * Graphite Dark palette (preset 2) - monochrome neutral with graphite accent.
 *   bg          #181818   surface    #202020  surface_alt #282828
 *   hover       #323232   border     #3A3A3A
 *   text        #EBEBEB   text_muted #9E9E9E   text_dim  #6E6E6E
 *
 * Slate Dark palette (preset 3) - quiet muted slate with desaturated accent.
 *   bg          #1B1E23   surface    #22262C  surface_alt #2B3038
 *   hover       #343A43   border     #3E4550
 *   text        #EAEDF2   text_muted #9B9B9E   text_dim  #6D7480
 * ========================================================================= */

/* Neutral Dark palette (default, preset 0) - restrained neutral OS tokens. */
static const ui_theme_t theme_dark = {
    .bg             = RGB(0x1E, 0x1E, 0x1E),     /* Window/canvas bg: #1E1E1E */
    .surface        = RGB(0x24, 0x24, 0x24),     /* Card/panel/window: #242424 */
    .surface_alt    = RGB(0x2E, 0x2E, 0x2E),     /* Elevated/input: #2E2E2E */
    .hover          = RGB(0x35, 0x35, 0x35),     /* Neutral hover: #353535 */
    .border         = RGB(0x3D, 0x3D, 0x3D),     /* Hairline border: #3D3D3D */
    .text           = RGB(0xEC, 0xEC, 0xEC),     /* Primary text: #ECECEC */
    .text_muted     = RGB(0xA0, 0xA0, 0xA0),     /* Secondary text: #A0A0A0 */
    .text_dim       = RGB(0x70, 0x70, 0x70),     /* Tertiary text: #707070 */
    .accent         = RGB(0x35, 0x84, 0xE4),     /* Restrained accent: #3584E4 */
    .accent_hover   = RGB(0x2A, 0x6E, 0xC2),     /* Accent hover: #2A6EC2 */
    .danger         = RGB(0xC0, 0x1C, 0x28),     /* Semantic red */
    .success        = RGB(0x2E, 0xC2, 0x7E),     /* Semantic green */
    .warning        = RGB(0xE5, 0xA5, 0x0A),     /* Semantic amber */
    .selection      = RGB(0x35, 0x84, 0xE4),     /* Selection matches accent */
    .radius_window  = 8,
    .radius_control = 4,
    .radius_pill    = 6
};

/* Clean Light palette (preset 1) - calm neutral warm gray + crisp white. */
static const ui_theme_t theme_light = {
    .bg             = RGB(0xF6, 0xF5, 0xF4),     /* Canvas: #F6F5F4 */
    .surface        = RGB(0xFF, 0xFF, 0xFF),     /* Surface: #FFFFFF */
    .surface_alt    = RGB(0xEB, 0xEA, 0xE8),     /* Elevated/input: #EBEAE8 */
    .hover          = RGB(0xE1, 0xDF, 0xDD),     /* Hover: #E1DFDD */
    .border         = RGB(0xD3, 0xD2, 0xCF),     /* Hairline border: #D3D2CF */
    .text           = RGB(0x1E, 0x1E, 0x1E),     /* Primary text: #1E1E1E */
    .text_muted     = RGB(0x5E, 0x5C, 0x64),     /* Secondary text: #5E5C64 */
    .text_dim       = RGB(0x88, 0x86, 0x8C),     /* Tertiary text: #88868C */
    .accent         = RGB(0x35, 0x84, 0xE4),     /* Accent: #3584E4 */
    .accent_hover   = RGB(0x26, 0x6F, 0xC8),     /* Accent hover: #266FC8 */
    .danger         = RGB(0xC0, 0x1C, 0x28),
    .success        = RGB(0x26, 0xA2, 0x69),
    .warning        = RGB(0xE5, 0xA5, 0x0A),
    .selection      = RGB(0x35, 0x84, 0xE4),
    .radius_window  = 8,
    .radius_control = 4,
    .radius_pill    = 6
};

/* Graphite Dark palette (preset 2) - monochrome neutral with graphite accent. */
static const ui_theme_t theme_graphite = {
    .bg             = RGB(0x18, 0x18, 0x18),
    .surface        = RGB(0x20, 0x20, 0x20),
    .surface_alt    = RGB(0x28, 0x28, 0x28),
    .hover          = RGB(0x32, 0x32, 0x32),
    .border         = RGB(0x3A, 0x3A, 0x3A),
    .text           = RGB(0xEB, 0xEB, 0xEB),
    .text_muted     = RGB(0x9E, 0x9E, 0x9E),
    .text_dim       = RGB(0x6E, 0x6E, 0x6E),
    .accent         = RGB(0x6E, 0x76, 0x81),
    .accent_hover   = RGB(0x5A, 0x62, 0x6C),
    .danger         = RGB(0xC0, 0x1C, 0x28),
    .success        = RGB(0x2E, 0xC2, 0x7E),
    .warning        = RGB(0xE5, 0xA5, 0x0A),
    .selection      = RGB(0x6E, 0x76, 0x81),
    .radius_window  = 8,
    .radius_control = 4,
    .radius_pill    = 6
};

/* Slate Dark palette (preset 3) - quiet muted slate with desaturated accent. */
static const ui_theme_t theme_slate = {
    .bg             = RGB(0x1B, 0x1E, 0x23),
    .surface        = RGB(0x22, 0x26, 0x2C),
    .surface_alt    = RGB(0x2B, 0x30, 0x38),
    .hover          = RGB(0x34, 0x3A, 0x43),
    .border         = RGB(0x3E, 0x45, 0x50),
    .text           = RGB(0xEA, 0xED, 0xF2),
    .text_muted     = RGB(0x9B, 0xA2, 0xAE),
    .text_dim       = RGB(0x6D, 0x74, 0x80),
    .accent         = RGB(0x5A, 0x82, 0xB0),
    .accent_hover   = RGB(0x4B, 0x6F, 0x98),
    .danger         = RGB(0xC0, 0x1C, 0x28),
    .success        = RGB(0x2E, 0xC2, 0x7E),
    .warning        = RGB(0xE5, 0xA5, 0x0A),
    .selection      = RGB(0x5A, 0x82, 0xB0),
    .radius_window  = 8,
    .radius_control = 4,
    .radius_pill    = 6
};

ui_theme_t ui_theme;
bool       ui_theme_dark = true;
static int     g_theme_preset = 0;
static bool    g_accent_custom = false;
static color_t g_accent_col;
static color_t g_accent_hover;

void ui_theme_init(void) {
    ui_theme = theme_dark;
    ui_theme_dark = true;
    g_theme_preset = 0;
    g_accent_custom = false;
}

void ui_theme_set_preset(int preset) {
    if (preset < 0 || preset > 3) preset = 0;
    g_theme_preset = preset;
    if (preset == 1) {
        ui_theme = theme_light;
        ui_theme_dark = false;
    } else if (preset == 2) {
        ui_theme = theme_graphite;
        ui_theme_dark = true;
    } else if (preset == 3) {
        ui_theme = theme_slate;
        ui_theme_dark = true;
    } else {
        ui_theme = theme_dark;
        ui_theme_dark = true;
    }
    if (g_accent_custom) {
        ui_theme.accent = g_accent_col;
        ui_theme.accent_hover = g_accent_hover;
        ui_theme.selection = g_accent_col;
    }
}

int ui_theme_get_preset(void) {
    return g_theme_preset;
}

void ui_theme_set_dark(bool dark) {
    ui_theme_set_preset(dark ? 0 : 1);
}

void ui_theme_set_accent(color_t accent, color_t hover) {
    g_accent_custom = true;
    g_accent_col = accent;
    g_accent_hover = hover;
    ui_theme.accent = accent;
    ui_theme.accent_hover = hover;
    ui_theme.selection = accent;
}

color_t ui_theme_get_accent(void) {
    return ui_theme.accent;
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

/* Control fills: neutral hover token (#353535 dark / #E1DFDD light);
 * active wears the accent, as the flat language prescribes. */
static color_t th_control_fill(bool hover, bool active) {
    if (active) return ui_theme.accent;
    if (hover) return ui_theme.hover;
    return ui_theme.surface_alt;
}

/* Control borders: a plain hairline outline at rest, slightly lifted on
 * hover, the accent's darker rim under an accent fill. */
static color_t th_control_edge(bool hover, bool active) {
    if (active) return ui_theme.accent_hover;
    if (hover) return th_mix(ui_theme.border, ui_theme.text,
                             ui_theme_dark ? 22 : 28);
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

/* Inner edge of a focus ring helper removed if unused. */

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
    if (!bb || stride <= 0 || scr_w <= 0 || scr_h <= 0) return;
    if (x < 0 || y < 0 || x >= scr_w || y >= scr_h || alpha <= 0) return;
    if (x >= stride) return;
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
    if (stride <= 0 || scr_w <= 0 || scr_h <= 0 || alpha <= 0) return;
    int x0 = r_orig->x;
    int y0 = r_orig->y;
    int x1 = x0 + r_orig->w;
    int y1 = y0 + r_orig->h;
    int max_w = scr_w < stride ? scr_w : stride;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > max_w) x1 = max_w;
    if (y1 > scr_h) y1 = scr_h;
    if (x0 >= x1 || y0 >= y1) return;
    for (int y = y0; y < y1; y++) {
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
    rect_t mid = { r->x, r->y + radius, r->w, r->h - radius * 2 };
    ui_fill_rect_aa(bb, stride, &mid, c, alpha, scr_w, scr_h);
    rect_t top = { r->x + radius, r->y, r->w - radius * 2, radius };
    ui_fill_rect_aa(bb, stride, &top, c, alpha, scr_w, scr_h);
    rect_t bot = { r->x + radius, r->y + r->h - radius, r->w - radius * 2, radius };
    ui_fill_rect_aa(bb, stride, &bot, c, alpha, scr_w, scr_h);

    int rq4 = radius * 4;
    int r2 = rq4 * rq4;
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
                for (int oy = -3; oy <= 3; oy += 2) {
                    int syq = sy + oy;
                    for (int ox = -3; ox <= 3; ox += 2) {
                        int sxq = sx + ox;
                        if (sxq * sxq + syq * syq <= r2) cov++;
                    }
                }
                if (cov > 0) {
                    int a = (alpha * cov) / 16;
                    ui_blend(bb, stride, px, py, c, a, scr_w, scr_h);
                }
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
                if (far > o_sq) continue;
                if (ri > 0 && near <= i_sq) continue;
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

void ui_bb_ring(uint32_t *bb, int stride, const rect_t *r, int radius,
                color_t c, int thickness, int alpha) {
    if (!bb || !r) return;
    int scr_w, scr_h;
    scr_bounds(&scr_w, &scr_h);
    if (thickness > 1) {
        ui_round_ring_aa(bb, stride, r, radius, c, thickness, alpha, scr_w, scr_h);
        return;
    }
    ui_round_outline_aa(bb, stride, r, radius, c, thickness, alpha, scr_w, scr_h);
}

#define TH_SHADOW_BANDS 5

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
    color_t fill = active ? ui_theme.accent : (hover ? th_control_fill(true, false) : ui_theme.surface_alt);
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

/* --- Additive flat-surface helpers --- */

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

/* Accent pill with a centered label. Flat and calm: solid fill, no heavy rim,
 * no shadow. Ink is picked for contrast against the accent. */
void ui_render_badge(uint32_t *bb, int stride, const rect_t *r,
                     const char *label, color_t accent) {
    if (!bb || !r || !label || r->w <= 0 || r->h <= 0) return;
    int scr_w, scr_h;
    scr_bounds(&scr_w, &scr_h);
    int rad = ui_theme.radius_pill;
    if (rad * 2 > r->w) rad = r->w / 2;
    if (rad * 2 > r->h) rad = r->h / 2;
    ui_round_rect_aa(bb, stride, r, rad, accent, 255, scr_w, scr_h);
    if (!font_bold()) return;
    int lw = text_width(font_bold(), label);
    int lx = r->x + (r->w - lw) / 2;
    int ly = r->y + (r->h - font_bold()->line_height) / 2;
    ui_bb_text(bb, stride, font_bold(), lx, ly, label, th_on(accent));
}

/* =========================================================================
 * Ambient shadows
 * ========================================================================= */

static int th_shadow_peak(void) {
    return ui_theme_dark ? 96 : 56;
}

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
 * Power management tokens and tokens
 * ========================================================================= */

/* Simulated battery toggle for UI preview (keeps [UI Preview] label visible). */
extern bool g_ui_battery_simulation_enabled;

/* --- Power tokens: replaced raw "no PNP0C0A" with AC Power --- */

#define POWER_SOURCE_AC      "AC Power"
#define POWER_SOURCE_UNKNOWN "Unknown"
#define POWER_DETAIL_PNP0C0A "PNP0C0A detail"

/* --- Power Manager tokens --- */

void power_manager_tick(void);
void power_manager_set_battery_simulation(bool enabled);

/* =========================================================================
 * VGA palette + DPI scaling
 * ========================================================================= */

#define VGA_COLOR_COUNT 16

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
        if (idx < 8) idx = 8;
        return vga_to_rgb[idx];
    } else {
        if (idx >= 8) idx = 0;
        return vga_to_rgb[idx];
    }
}

/* =========================================================================
 * Reusable Integer-Only Scrollbar (wheel, thumb drag, track click, keys)
 * ========================================================================= */

#define SB_BTN_H   12
#define SB_MIN_TH  24

static void sb_thumb_geom(const rect_t *track, const ui_scrollbar_t *sb,
                          int *ty, int *th) {
    int inner_y = track->y + SB_BTN_H;
    int inner_h = track->h - SB_BTN_H * 2;
    if (inner_h < 8) { *ty = track->y; *th = track->h; return; }
    if (sb->content_h <= sb->view_h || sb->content_h <= 0) {
        *ty = inner_y;
        *th = inner_h;
        return;
    }
    int h = (int)(((int64_t)inner_h * sb->view_h) / sb->content_h);
    if (h < SB_MIN_TH) h = SB_MIN_TH;
    if (h > inner_h) h = inner_h;
    int max_scroll = sb->content_h - sb->view_h;
    int avail = inner_h - h;
    int y = inner_y;
    if (max_scroll > 0 && avail > 0) {
        y += (int)(((int64_t)avail * sb->scroll_y) / max_scroll);
    }
    *ty = y;
    *th = h;
}

void ui_scrollbar_clamp(ui_scrollbar_t *sb) {
    if (!sb) return;
    int max_scroll = sb->content_h - sb->view_h;
    if (max_scroll < 0) max_scroll = 0;
    if (sb->scroll_y < 0) sb->scroll_y = 0;
    if (sb->scroll_y > max_scroll) sb->scroll_y = max_scroll;
}

void ui_scrollbar_draw(surface_t *s, const rect_t *track, const ui_scrollbar_t *sb) {
    if (!s || !track || !sb || track->w < 6 || track->h < 20) return;
    bool can_scroll = (sb->content_h > sb->view_h);
    surface_rounded_fill(s, track, 3, ui_theme.surface);
    surface_rounded_outline(s, track, 3, ui_theme.border, 1);

    /* Subtle up/down step button caps */
    rect_t b_up = { track->x + 1, track->y + 1, track->w - 2, SB_BTN_H - 1 };
    rect_t b_dn = { track->x + 1, track->y + track->h - SB_BTN_H, track->w - 2, SB_BTN_H - 1 };
    surface_fill_rect(s, &b_up, ui_theme.surface_alt);
    surface_fill_rect(s, &b_dn, ui_theme.surface_alt);

    if (!can_scroll) return;
    int ty = 0, th = 0;
    sb_thumb_geom(track, sb, &ty, &th);
    rect_t thumb = { track->x + 2, ty, track->w - 4, th };
    color_t tcol = sb->dragging ? ui_theme.accent : ui_theme.text_dim;
    surface_rounded_fill(s, &thumb, 3, tcol);
}

bool ui_scrollbar_handle_mouse(ui_scrollbar_t *sb, const rect_t *track,
                               int ev_type, int lx, int ly, int scroll_delta) {
    if (!sb || !track) return false;
    int max_scroll = sb->content_h - sb->view_h;
    if (max_scroll < 0) max_scroll = 0;

    if (ev_type == EV_MOUSE_SCROLL && scroll_delta != 0) {
        if (max_scroll <= 0) return false;
        int prev = sb->scroll_y;
        sb->scroll_y += scroll_delta * 36;
        ui_scrollbar_clamp(sb);
        return sb->scroll_y != prev;
    }

    if (ev_type == EV_MOUSE_UP) {
        if (sb->dragging) {
            sb->dragging = false;
            return true;
        }
        return false;
    }

    if (ev_type == EV_MOUSE_MOVE && sb->dragging) {
        int ty = 0, th = 0;
        sb_thumb_geom(track, sb, &ty, &th);
        int inner_h = track->h - SB_BTN_H * 2;
        int avail = inner_h - th;
        if (avail > 0 && max_scroll > 0) {
            int dy = ly - sb->drag_grab_y;
            int prev = sb->scroll_y;
            sb->scroll_y = sb->drag_start_scroll + (int)(((int64_t)dy * max_scroll) / avail);
            ui_scrollbar_clamp(sb);
            return sb->scroll_y != prev;
        }
        return false;
    }

    if (ev_type == EV_MOUSE_DOWN && rect_contains_point(track, lx, ly)) {
        if (max_scroll <= 0) return false;
        if (ly < track->y + SB_BTN_H) {
            sb->scroll_y -= 28;
            ui_scrollbar_clamp(sb);
            return true;
        }
        if (ly >= track->y + track->h - SB_BTN_H) {
            sb->scroll_y += 28;
            ui_scrollbar_clamp(sb);
            return true;
        }
        int ty = 0, th = 0;
        sb_thumb_geom(track, sb, &ty, &th);
        if (ly >= ty && ly < ty + th) {
            sb->dragging = true;
            sb->drag_grab_y = ly;
            sb->drag_start_scroll = sb->scroll_y;
            return true;
        }
        int page = (sb->view_h > 40) ? (sb->view_h - 32) : 40;
        if (ly < ty) sb->scroll_y -= page;
        else sb->scroll_y += page;
        ui_scrollbar_clamp(sb);
        return true;
    }
    return false;
}

bool ui_scrollbar_handle_key(ui_scrollbar_t *sb, int keycode, int line_step) {
    if (!sb) return false;
    if (line_step <= 0) line_step = 28;
    int page = (sb->view_h > 40) ? (sb->view_h - 32) : 40;
    int prev = sb->scroll_y;
    switch (keycode) {
        case GUIKEY_UP:   sb->scroll_y -= line_step; break;
        case GUIKEY_DOWN: sb->scroll_y += line_step; break;
        case GUIKEY_PGUP: sb->scroll_y -= page; break;
        case GUIKEY_PGDN: sb->scroll_y += page; break;
        case GUIKEY_HOME: sb->scroll_y = 0; break;
        case GUIKEY_END:  sb->scroll_y = sb->content_h; break;
        default: return false;
    }
    ui_scrollbar_clamp(sb);
    return sb->scroll_y != prev;
}

/* =========================================================================
 * End of theme.c
 * ========================================================================= */