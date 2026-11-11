#include "text.h"
#include "../drivers/framebuffer.h"

int utf8_decode(const char *s, uint32_t *cp) {
    const uint8_t *u = (const uint8_t *)s;
    uint8_t c = u[0];
    if (c < 0x80) { *cp = c; return 1; }
    if ((c & 0xE0) == 0xC0 && (u[1] & 0xC0) == 0x80) {
        *cp = (uint32_t)((c & 0x1F) << 6) | (uint32_t)(u[1] & 0x3F);
        return 2;
    }
    if ((c & 0xF0) == 0xE0 && (u[1] & 0xC0) == 0x80 && (u[2] & 0xC0) == 0x80) {
        *cp = (uint32_t)((c & 0x0F) << 12) | (uint32_t)((u[1] & 0x3F) << 6) |
              (uint32_t)(u[2] & 0x3F);
        return 3;
    }
    if ((c & 0xF8) == 0xF0 && (u[1] & 0xC0) == 0x80 && (u[2] & 0xC0) == 0x80 &&
        (u[3] & 0xC0) == 0x80) {
        *cp = (uint32_t)((c & 0x07) << 18) | (uint32_t)((u[1] & 0x3F) << 12) |
              (uint32_t)((u[2] & 0x3F) << 6) | (uint32_t)(u[3] & 0x3F);
        return 4;
    }
    *cp = 0xFFFD;
    return 1;
}

/* Gamma-aware blending LUTs, built lazily on first draw. Blending glyph
 * coverage in gamma space keeps thin stems from washing out: without it, a
 * 25%-coverage stem pixel blends to only 6% perceptual lightness. */
static uint8_t srgb_to_lin[256];
static uint8_t lin_to_srgb[256];
static bool    gamma_ready;

static unsigned isqrt_int(unsigned v) {
    if (v == 0) return 0;
    unsigned x = v, y = (x + 1) / 2;
    while (y < x) { x = y; y = (x + v / x) / 2; }
    return x;
}

static void gamma_init(void) {
    for (int i = 0; i < 256; i++) {
        /* srgb channel -> linear (gamma 2.0), rounded integer math. */
        srgb_to_lin[i] = (uint8_t)(((unsigned)i * (unsigned)i * 255u + 32512u) / 65025u);
        /* linear channel -> srgb (inverse gamma). */
        lin_to_srgb[i] = (uint8_t)isqrt_int((unsigned)i * 255u);
    }
    gamma_ready = true;
}

/* Glyph bitmaps are 8-bit alpha coverage, one byte per pixel, rows `gw` wide;
 * the byte offset of each glyph is baked into the font header. */
static void draw_glyph(surface_t *s, const baked_font_t *f, int index, int x, int y,
                       color_t color) {
    if (index < 0 || index >= f->glyph_count) return;
    int gw = f->gw[index], gh = f->gh[index];
    if (gw <= 0 || gh <= 0) return;
    int gx = x + f->xo[index];
    int gy = y + f->yo[index];
    /* Clip to the surface before touching rows. */
    int sx = 0, sy = 0;
    if (gx < 0) { sx = -gx; gw += gx; gx = 0; }
    if (gy < 0) { sy = -gy; gh += gy; gy = 0; }
    if (gx + gw > s->w) gw = s->w - gx;
    if (gy + gh > s->h) gh = s->h - gy;
    if (gw <= 0 || gh <= 0) return;

    if (!gamma_ready) gamma_init();

    int stride = f->gw[index];
    const uint8_t *bits = f->bitmap + f->bo[index] + (size_t)sy * stride;

    /* Foreground channels in gamma space, prepared once per glyph. */
    uint32_t fr = srgb_to_lin[(color >> 16) & 0xFF];
    uint32_t fg_ = srgb_to_lin[(color >> 8) & 0xFF];
    uint32_t fb = srgb_to_lin[color & 0xFF];

    for (int row = 0; row < gh; row++) {
        const uint8_t *brow = bits + (size_t)row * stride + sx;
        uint32_t *d = (uint32_t *)((uint8_t *)s->pixels +
                                   (size_t)(gy + row) * s->pitch + (size_t)gx * 4);
        for (int col = 0; col < gw; col++) {
            uint32_t cov = brow[col];
            if (cov == 0) continue;
            if (cov >= 255) { d[col] = color; continue; }
            uint32_t dst = d[col];
            uint32_t dr = srgb_to_lin[(dst >> 16) & 0xFF];
            uint32_t dg = srgb_to_lin[(dst >> 8) & 0xFF];
            uint32_t db = srgb_to_lin[dst & 0xFF];
            uint32_t ia = 255 - cov;
            uint32_t or_ = lin_to_srgb[(fr * cov + dr * ia) / 255];
            uint32_t og = lin_to_srgb[(fg_ * cov + dg * ia) / 255];
            uint32_t ob = lin_to_srgb[(fb * cov + db * ia) / 255];
            d[col] = (or_ << 16) | (og << 8) | ob;
        }
    }
}

/* Kerning adjustment between two consecutive ASCII-printable glyphs. */
static int kern_of(const baked_font_t *f, int prev_index, int index) {
    if (!f->kern) return 0;
    int cp1 = f->first_cp + prev_index;
    int cp2 = f->first_cp + index;
    if (cp1 < 32 || cp1 > 126 || cp2 < 32 || cp2 > 126) return 0;
    return f->kern[(cp1 - 32) * 95 + (cp2 - 32)];
}

int text_draw_n(surface_t *s, const baked_font_t *f, int x, int y, const char *str,
                int max_bytes, color_t color) {
    if (!s || !f || !str) return x;
    int pen = x;
    int i = 0;
    int prev_index = -1;
    /* Derive the top of the face's range instead of hardcoding 126, so faces
     * that cover more (the block-element face) are not clipped by it. */
    uint32_t end = (uint32_t)(f->first_cp + f->glyph_count);
    while (str[i] && (max_bytes < 0 || i < max_bytes)) {
        uint32_t cp;
        i += utf8_decode(str + i, &cp);
        if (cp == '\n') { y += f->line_height; prev_index = -1; continue; }
        if (cp < (uint32_t)f->first_cp || cp >= end) { prev_index = -1; continue; }
        int index = (int)cp - f->first_cp;
        if (prev_index >= 0) pen += kern_of(f, prev_index, index);
        draw_glyph(s, f, index, pen, y, color);
        pen += f->xa[index];
        prev_index = index;
    }
    return pen;
}

int text_draw(surface_t *s, const baked_font_t *f, int x, int y, const char *str,
              color_t color) {
    return text_draw_n(s, f, x, y, str, -1, color);
}

/* Draw exactly one codepoint, choosing whichever face contains it.
 *
 * The terminal stores a codepoint per cell and lays cells out on its own fixed
 * grid, so it cannot hand text_draw a string: it needs one glyph at one cell
 * origin, and it needs block characters to come from a different face than the
 * surrounding text. Returns the pen x after the glyph (or unchanged if no face
 * covers the codepoint). */
int text_draw_cp(surface_t *s, const baked_font_t *fallback, int x, int y,
                 uint32_t cp, color_t color) {
    if (!s) return x;
    const baked_font_t *f = font_for_cp(cp);
    if (!f) f = fallback;
    if (!f) return x;
    uint32_t end = (uint32_t)(f->first_cp + f->glyph_count);
    if (cp < (uint32_t)f->first_cp || cp >= end) return x;
    draw_glyph(s, f, (int)cp - f->first_cp, x, y, color);
    return x + f->xa[(int)cp - f->first_cp];
}

int text_draw_shadow(surface_t *s, const baked_font_t *f, int x, int y,
                     const char *str, color_t color, color_t shadow) {
    text_draw(s, f, x + 1, y + 1, str, shadow);
    return text_draw(s, f, x, y, str, color);
}

int text_width(const baked_font_t *f, const char *str) {
    if (!f || !str) return 0;
    int w = 0;
    int prev_index = -1;
    for (int i = 0; str[i]; ) {
        uint32_t cp;
        i += utf8_decode(str + i, &cp);
        if (cp == '\n') { prev_index = -1; continue; }
        if (cp < (uint32_t)f->first_cp || cp >= (uint32_t)(f->first_cp + f->glyph_count)) {
            prev_index = -1;
            continue;
        }
        int index = (int)cp - f->first_cp;
        if (prev_index >= 0) w += kern_of(f, prev_index, index);
        w += f->xa[index];
        prev_index = index;
    }
    return w;
}

int text_height(const baked_font_t *f) {
    return f ? f->line_height : 0;
}

/* Back-buffer text: same glyph walk as text_draw, but targeting a raw
 * framebuffer pointer. `pitch` is the back-buffer stride in PIXELS, matching
 * fb_get_stride() and every bb-based caller. */
int text_draw_bb(uint32_t *bb, int pitch, const baked_font_t *f, int x, int y,
                 const char *str, color_t color) {
    if (!bb || !f || !str) return x;
    fb_info_t *fb = fb_get_info();
    int scr_w = fb ? (int)fb->width : 1024;
    int scr_h = fb ? (int)fb->height : 768;
    int pen = x;
    int prev_index = -1;
    for (int i = 0; str[i]; ) {
        uint32_t cp;
        i += utf8_decode(str + i, &cp);
        if (cp == '\n') { y += f->line_height; prev_index = -1; continue; }
        if (cp < (uint32_t)f->first_cp ||
            cp >= (uint32_t)(f->first_cp + f->glyph_count)) { prev_index = -1; continue; }
        int idx = (int)cp - f->first_cp;
        if (prev_index >= 0) pen += kern_of(f, prev_index, idx);
        int gw = f->gw[idx], gh = f->gh[idx];
        if (gw > 0 && gh > 0) {
            int gx = pen + f->xo[idx];
            int gy = y + f->yo[idx];
            int sx = 0, sy = 0;
            if (gx < 0) { sx = -gx; gw += gx; gx = 0; }
            if (gy < 0) { sy = -gy; gh += gy; gy = 0; }
            if (gx + gw > scr_w) gw = scr_w - gx;
            if (gy + gh > scr_h) gh = scr_h - gy;
            if (gw > 0 && gh > 0) {
                if (!gamma_ready) gamma_init();
                uint32_t fr = srgb_to_lin[(color >> 16) & 0xFF];
                uint32_t fgc = srgb_to_lin[(color >> 8) & 0xFF];
                uint32_t fbc = srgb_to_lin[color & 0xFF];
                int stride = f->gw[idx];
                const uint8_t *bits = f->bitmap + f->bo[idx] + (size_t)sy * stride + sx;
                for (int row = 0; row < gh; row++) {
                    const uint8_t *brow = bits + (size_t)row * stride;
                    uint32_t *d = bb + (size_t)(gy + row) * (size_t)pitch + gx;
                    for (int col = 0; col < gw; col++) {
                        uint32_t cov = brow[col];
                        if (cov == 0) continue;
                        if (cov >= 255) { d[col] = color; continue; }
                        uint32_t dst = d[col];
                        uint32_t dr = srgb_to_lin[(dst >> 16) & 0xFF];
                        uint32_t dg = srgb_to_lin[(dst >> 8) & 0xFF];
                        uint32_t db = srgb_to_lin[dst & 0xFF];
                        uint32_t ia = 255 - cov;
                        uint32_t or_ = lin_to_srgb[(fr * cov + dr * ia) / 255];
                        uint32_t og = lin_to_srgb[(fgc * cov + dg * ia) / 255];
                        uint32_t ob = lin_to_srgb[(fbc * cov + db * ia) / 255];
                        d[col] = (or_ << 16) | (og << 8) | ob;
                    }
                }
            }
        }
        pen += f->xa[idx];
        prev_index = idx;
    }
    return pen;
}
