#include "theme.h"
#include "../drivers/framebuffer.h"
#include "../lib/string.h"

/* =========================================================================
 * Flat surface design system
 * ========================================================================= */

/* Dark palette (default) */
static const ui_theme_t theme_dark = {
    .bg            = RGB(0x10, 0x14, 0x18),
    .surface       = RGB(0x17, 0x1B, 0x22),
    .surface_alt   = RGB(0x1F, 0x24, 0x2D),
    .border        = RGB(0x2E, 0x35, 0x40),
    .text          = RGB(0xE6, 0xE9, 0xEF),
    .text_muted    = RGB(0x9A, 0xA3, 0xB2),
    .accent        = RGB(0x4C, 0x8D, 0xFF),
    .accent_hover  = RGB(0x6B, 0xA1, 0xFF),
    .danger        = RGB(0xE5, 0x53, 0x4B),
    .success       = RGB(0x3F, 0xB9, 0x50),
    .warning       = RGB(0xD2, 0x99, 0x22),
    .selection     = RGB(0x2F, 0x5D, 0xA8),
    .radius_window = 8,
    .radius_control = 6,
    .radius_pill   = 12
};

/* Light palette */
static const ui_theme_t theme_light = {
    .bg            = RGB(0xED, 0xEF, 0xF3),
    .surface       = RGB(0xFF, 0xFF, 0xFF),
    .surface_alt   = RGB(0xF4, 0xF6, 0xF9),
    .border        = RGB(0xD3, 0xD9, 0xE0),
    .text          = RGB(0x1B, 0x1F, 0x24),
    .text_muted    = RGB(0x5A, 0x64, 0x70),
    .accent        = RGB(0x0B, 0x5F, 0xFF),
    .accent_hover  = RGB(0x2E, 0x77, 0xFF),
    .danger        = RGB(0xC6, 0x36, 0x2E),
    .success       = RGB(0x15, 0x7F, 0x3D),
    .warning       = RGB(0x9A, 0x67, 0x00),
    .selection     = RGB(0xB9, 0xD0, 0xFF),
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

static void ui_fill_rect_aa(uint32_t *bb, int stride, const rect_t *r,
                            color_t c, int alpha, int scr_w, int scr_h) {
    if (!bb || !r || r->w <= 0 || r->h <= 0) return;
    int x0 = r->x < 0 ? 0 : r->x;
    int y0 = r->y < 0 ? 0 : r->y;
    int x1 = r->x + r->w > scr_w ? scr_w : r->x + r->w;
    int y1 = r->y + r->h > scr_h ? scr_h : r->y + r->h;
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

void ui_drop_shadow(uint32_t *bb, int stride, const rect_t *r, int radius) {
    if (!bb || !r) return;
    int scr_w, scr_h;
    scr_bounds(&scr_w, &scr_h);
    rect_t s1 = { r->x + 1, r->y + 3, r->w, r->h };
    ui_round_rect_aa(bb, stride, &s1, radius, RGB(0, 0, 0), 40, scr_w, scr_h);
    rect_t s2 = { r->x + 2, r->y + 5, r->w, r->h };
    ui_round_rect_aa(bb, stride, &s2, radius, RGB(0, 0, 0), 26, scr_w, scr_h);
}

/* --- Shared glyph loop (backbuffer) --- */

static void ui_bb_text(uint32_t *bb, int stride, const baked_font_t *font,
                       int tx, int ty, const char *s, color_t text_color) {
    if (!bb || !font || !s) return;
    int scr_w, scr_h;
    scr_bounds(&scr_w, &scr_h);
    for (int i = 0; s[i]; ) {
        uint32_t cp;
        int n = utf8_decode(s + i, &cp);
        i += n;
        if (cp < (uint32_t)font->first_cp ||
            cp >= (uint32_t)(font->first_cp + font->glyph_count)) continue;
        int idx = (int)cp - font->first_cp;
        int gw = font->gw[idx], gh = font->gh[idx];
        int xo = font->xo[idx], yo = font->yo[idx];
        int xa = font->xa[idx];
        const uint8_t *bits = font->bitmap + font->bo[idx];
        int pitch_bits = (gw + 7) / 8;
        for (int row = 0; row < gh; row++) {
            int py = ty + yo + row;
            if (py < 0 || py >= scr_h) continue;
            for (int col = 0; col < gw; col++) {
                int px = tx + xo + col;
                if (px < 0 || px >= scr_w) continue;
                if (bits[row * pitch_bits + (col >> 3)] & (1 << (col & 7))) {
                    bb[(size_t)py * (size_t)stride + px] = text_color;
                }
            }
        }
        tx += xa;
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

void ui_render_field(uint32_t *bb, int stride, const rect_t *r) {
    if (!bb || !r || r->w <= 0 || r->h <= 0) return;
    int scr_w, scr_h;
    scr_bounds(&scr_w, &scr_h);
    ui_round_rect_aa(bb, stride, r, ui_theme.radius_control, ui_theme.surface_alt, 255, scr_w, scr_h);
    ui_round_outline_aa(bb, stride, r, ui_theme.radius_control, ui_theme.border, 1, 255, scr_w, scr_h);
}

void ui_render_button(uint32_t *bb, int stride, const rect_t *r,
                      const char *label, const baked_font_t *font,
                      bool hover, bool active, color_t text_color) {
    if (!bb || !r || r->w <= 0 || r->h <= 0) return;
    int scr_w, scr_h;
    scr_bounds(&scr_w, &scr_h);
    color_t fill = active ? ui_theme.accent : (hover ? ui_theme.surface_alt : ui_theme.surface);
    color_t edge = active ? ui_theme.accent_hover : ui_theme.border;
    ui_round_rect_aa(bb, stride, r, ui_theme.radius_control, fill, 255, scr_w, scr_h);
    ui_round_outline_aa(bb, stride, r, ui_theme.radius_control, edge, 1, 255, scr_w, scr_h);
    if (label && font) {
        color_t tc = active ? ui_theme.text : text_color;
        int lw = text_width(font, label);
        int lx = r->x + (r->w - lw) / 2;
        int ly = r->y + (r->h - font->line_height) / 2;
        ui_bb_text(bb, stride, font, lx, ly, label, tc);
    }
}

void ui_render_notification(uint32_t *bb, int stride,
                            int x, int y, int w, int h,
                            const char *title, const char *msg,
                            color_t accent) {
    rect_t r = { x, y, w, h };
    ui_render_panel(bb, stride, &r);
    int scr_w, scr_h;
    scr_bounds(&scr_w, &scr_h);
    rect_t badge = { x + 12, y + 12, 6, h - 24 };
    ui_round_rect_aa(bb, stride, &badge, 3, accent, 255, scr_w, scr_h);
    if (title) ui_bb_text(bb, stride, font_bold(), x + 28, y + 10, title, ui_theme.text);
    if (msg)   ui_bb_text(bb, stride, font_ui(), x + 28, y + 30, msg, ui_theme.text_muted);
}

void ui_render_tooltip(uint32_t *bb, int stride,
                       int x, int y, const char *text) {
    if (!text || !bb) return;
    int tw = text_width(font_ui(), text);
    rect_t r = { x, y, tw + 16, 22 };
    ui_render_panel(bb, stride, &r);
    ui_bb_text(bb, stride, font_ui(), x + 8, y + 4, text, ui_theme.text);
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
    color_t fill = active ? ui_theme.accent : (hover ? ui_theme.surface_alt : ui_theme.surface);
    surface_rounded_fill(s, r, ui_theme.radius_control, fill);
    surface_rounded_outline(s, r, ui_theme.radius_control, ui_theme.border, 1);
    if (label && font) {
        text_draw(s, font, r->x + (r->w - text_width(font, label)) / 2,
                  r->y + 6, label, active ? ui_theme.text : text_color);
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
