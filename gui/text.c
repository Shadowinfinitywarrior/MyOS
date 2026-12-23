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

/* Gamma-aware blending LUTs, built lazily on first draw. Coverage is composited
 * in LINEAR light: both sides are lifted out of gamma, interpolated, then pushed
 * back, which is what keeps thin stems from washing out. Blending the encoded
 * values directly would make a 25%-coverage stem pixel land at only 6% of the
 * glyph's lightness. */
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

/* Blend one row of 8-bit coverage into a row of ARGB pixels.
 *
 * Coverage is composited in linear light: glyph colour and destination are
 * lifted out of gamma, interpolated, then pushed back, so a 25%-coverage stem
 * lands a quarter of the way between the two colours instead of collapsing onto
 * the background. The interpolation rounds to nearest rather than truncating -
 * truncation biases every edge pixel toward the background, which at 13-15px
 * costs thin stems their outermost pixel and leaves edges one step too thick.
 *
 * `fade` (0..255) scales the row's coverage, which is how a shadow pass softens
 * without a blur; 255 is the plain path and costs one compare per row. */
/* The half-strength taps a wide drop shadow is softened with. Kept out of
 * blend_cov_row/draw_glyph_fade so those stay small enough for the compiler to
 * inline into the glyph walk. A faded pixel never reaches full coverage, so
 * there is no shortcut branch to take. */
static void blend_cov_row_soft(uint32_t *dst, const uint8_t *cov, int bw,
                               uint32_t fr, uint32_t fg, uint32_t fb, uint32_t fade) {
    for (int col = 0; col < bw; col++) {
        uint32_t a = ((uint32_t)cov[col] * fade + 127) / 255;
        if (a == 0) continue;
        uint32_t d = dst[col];
        uint32_t ia = 255 - a;
        uint32_t or_ = lin_to_srgb[(fr * a + srgb_to_lin[(d >> 16) & 0xFF] * ia + 127) / 255];
        uint32_t og = lin_to_srgb[(fg * a + srgb_to_lin[(d >> 8) & 0xFF] * ia + 127) / 255];
        uint32_t ob = lin_to_srgb[(fb * a + srgb_to_lin[d & 0xFF] * ia + 127) / 255];
        dst[col] = (or_ << 16) | (og << 8) | ob;
    }
}

/* Blend one row of 8-bit coverage into a row of ARGB pixels.
 *
 * Coverage is composited in linear light: glyph colour and destination are
 * lifted out of gamma, interpolated, then pushed back, so a 25%-coverage stem
 * lands a quarter of the way between the two colours instead of collapsing onto
 * the background. The interpolation rounds to nearest rather than truncating -
 * truncation biases every edge pixel toward the background, which at 13-15px
 * costs thin stems their outermost pixel and leaves edges one step too thick. */
static void blend_cov_row(uint32_t *dst, const uint8_t *cov, int bw, color_t color,
                          uint32_t fr, uint32_t fg, uint32_t fb) {
    for (int col = 0; col < bw; col++) {
        uint32_t a = cov[col];
        if (a == 0) continue;
        if (a >= 255) { dst[col] = color; continue; }
        uint32_t d = dst[col];
        uint32_t ia = 255 - a;
        uint32_t or_ = lin_to_srgb[(fr * a + srgb_to_lin[(d >> 16) & 0xFF] * ia + 127) / 255];
        uint32_t og = lin_to_srgb[(fg * a + srgb_to_lin[(d >> 8) & 0xFF] * ia + 127) / 255];
        uint32_t ob = lin_to_srgb[(fb * a + srgb_to_lin[d & 0xFF] * ia + 127) / 255];
        dst[col] = (or_ << 16) | (og << 8) | ob;
    }
}

/* Glyph bitmaps are 8-bit alpha coverage, one byte per pixel, rows `gw` wide;
 * the byte offset of each glyph is baked into the font header. Bitmap rows are
 * unpacked - there is no padding - so the row stride is the glyph's own `gw`,
 * taken before the surface clipping narrows it. */
static void draw_glyph_fade(surface_t *s, const baked_font_t *f, int index, int x, int y,
                            color_t color, uint32_t fade) {
    if (index < 0 || index >= f->glyph_count) return;
    if (fade == 0) return;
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
    uint32_t fg = srgb_to_lin[(color >> 8) & 0xFF];
    uint32_t fb = srgb_to_lin[color & 0xFF];

    for (int row = 0; row < gh; row++) {
        const uint8_t *brow = bits + (size_t)row * stride + sx;
        uint32_t *d = (uint32_t *)((uint8_t *)s->pixels +
                                   (size_t)(gy + row) * s->pitch + (size_t)gx * 4);
        if (fade >= 255) {
            blend_cov_row(d, brow, gw, color, fr, fg, fb);
        } else {
            blend_cov_row_soft(d, brow, gw, fr, fg, fb, fade);
        }
    }
}

static void draw_glyph(surface_t *s, const baked_font_t *f, int index, int x, int y,
                       color_t color) {
    draw_glyph_fade(s, f, index, x, y, color, 255);
}

/* Kerning adjustment between two consecutive ASCII-printable glyphs. */
static int kern_of(const baked_font_t *f, int prev_index, int index) {
    if (!f->kern) return 0;
    int cp1 = f->first_cp + prev_index;
    int cp2 = f->first_cp + index;
    if (cp1 < 32 || cp1 > 126 || cp2 < 32 || cp2 > 126) return 0;
    return f->kern[(cp1 - 32) * 95 + (cp2 - 32)];
}

/* The one glyph walk behind every string entry point: kerning, face-range
 * filtering and the per-glyph fade used by shadow passes. `max_bytes` < 0 means
 * "to the NUL". */
static int draw_str(surface_t *s, const baked_font_t *f, int x, int y, const char *str,
                    int max_bytes, color_t color, uint32_t fade) {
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
        draw_glyph_fade(s, f, index, pen, y, color, fade);
        pen += f->xa[index];
        prev_index = index;
    }
    return pen;
}

int text_draw_n(surface_t *s, const baked_font_t *f, int x, int y, const char *str,
                int max_bytes, color_t color) {
    return draw_str(s, f, x, y, str, max_bytes, color, 255);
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

/* Draw with a drop shadow, used for text over wallpaper and video.
 *
 * The offset follows the face: 1px keeps 11-15px faces as tight as they have
 * always been, while 18-24px title faces get 2px so the shadow reads as a
 * shadow rather than a doubled glyph. The wider offset also picks up two
 * half-strength taps to the right and below, which trades a hard outline for a
 * soft edge - the same shape the window shadows use, without a blur pass. The
 * shadow is composited first so the glyph always lands on top of it. */
int text_draw_shadow(surface_t *s, const baked_font_t *f, int x, int y,
                     const char *str, color_t color, color_t shadow) {
    if (!s || !f || !str) return x;
    int off = f->line_height > 16 ? 2 : 1;
    if (off > 1) {
        draw_str(s, f, x + off, y + off, str, -1, shadow, 255);
        draw_str(s, f, x + off + 1, y + off, str, -1, shadow, 128);
        draw_str(s, f, x + off, y + off + 1, str, -1, shadow, 128);
    } else {
        draw_str(s, f, x + off, y + off, str, -1, shadow, 255);
    }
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

/* --- fitting text into a fixed width ------------------------------------- */

/* How much of `str` fits on face `f` inside `max_px`. Only the first line
 * participates: a newline ends the fittable text, since an ellipsis says
 * nothing useful about the line that follows it. */
typedef struct {
    int  bytes;       /* bytes of str to draw, 0 when nothing fits     */
    int  width;       /* pen width of the drawn text, never > max_px    */
    bool truncated;   /* true when an ellipsis follows the cut          */
    bool ellipsis_cp; /* true: U+2026 glyph; false: three ASCII periods */
    int  ell_index;   /* face index of the ellipsis' first glyph, or -1  */
    int  last_index;  /* face index of the last drawn glyph, for kern   */
} text_fit_t;

static void text_fit(const baked_font_t *f, const char *str, int max_px, text_fit_t *out) {
    out->bytes = 0;
    out->width = 0;
    out->truncated = false;
    out->ellipsis_cp = false;
    out->ell_index = -1;
    out->last_index = -1;
    if (!f || !str || max_px <= 0) return;

    /* The ellipsis eats into the budget. Faces bake 32..255 only, so U+2026 is
     * not one they carry; fall back to three periods, which every face has and
     * which the rest of the GUI already writes out for cut-off text. */
    out->ellipsis_cp = (0x2026u >= (uint32_t)f->first_cp &&
                        0x2026u < (uint32_t)(f->first_cp + f->glyph_count));
    static const char ellipsis_utf8[] = "\xE2\x80\xA6";
    int ell_w = text_width(f, out->ellipsis_cp ? ellipsis_utf8 : "...");
    if (ell_w < 0) ell_w = 0;
    int budget = max_px - ell_w;
    uint32_t ell_cp = out->ellipsis_cp ? 0x2026u : (uint32_t)'.';
    int ell_index = (ell_cp >= (uint32_t)f->first_cp &&
                     ell_cp < (uint32_t)(f->first_cp + f->glyph_count))
                        ? (int)(ell_cp - (uint32_t)f->first_cp) : -1;
    out->ell_index = ell_index;

    int pen = 0, prev = -1;
    int cut = 0, cut_w = 0, cut_i = -1;         /* widest prefix that fits outright */
    int cut_ell = 0, cut_ell_w = 0, cut_ell_i = -1;  /* ...that leaves ellipsis room */
    for (int i = 0; str[i]; ) {
        uint32_t cp;
        int n = utf8_decode(str + i, &cp);
        if (cp == '\n') break;
        int index = -1;
        if (cp >= (uint32_t)f->first_cp && cp < (uint32_t)(f->first_cp + f->glyph_count))
            index = (int)cp - f->first_cp;
        int delta = 0;
        if (index >= 0) {
            if (prev >= 0) delta += kern_of(f, prev, index);
            delta += f->xa[index];
        }
        if (pen + delta > max_px) { out->truncated = true; break; }
        pen += delta;
        i += n;
        prev = (index >= 0) ? index : -1;
        cut = i;
        cut_w = pen;
        cut_i = prev;
        if (pen <= budget) { cut_ell = i; cut_ell_w = pen; cut_ell_i = prev; }
    }
    if (!out->truncated) {
        out->bytes = cut;
        out->width = cut_w;
        out->last_index = cut_i;
        return;
    }
    /* Truncated: keep room for the ellipsis. When even the ellipsis does not
     * fit, nothing is drawn rather than spilling past max_px. */
    if (ell_w > max_px) {
        out->truncated = false;
        return;
    }
    out->bytes = cut_ell;
    /* The ellipsis kerns against the glyph it follows, so the measured width
     * has to include that shift to match the pen text_draw_fit returns. */
    out->width = cut_ell_w + ell_w + kern_of(f, cut_ell_i, ell_index);
    out->last_index = cut_ell_i;
}

/* Pen width `str` occupies on face `f` when it has to fit `max_px`: the whole
 * string when it fits, otherwise the cut-down prefix plus its ellipsis. The
 * result is always <= max_px. */
int text_width_fit(const baked_font_t *f, const char *str, int max_px) {
    if (!f || !str || max_px <= 0) return 0;
    text_fit_t fit;
    text_fit(f, str, max_px, &fit);
    return fit.width > max_px ? max_px : fit.width;
}

/* Draw as much of `str` as fits `max_px`, appending U+2026 (or "..." on faces
 * without it) when the string was cut. Returns the pen x after what was drawn. */
int text_draw_fit(surface_t *s, const baked_font_t *f, int x, int y, const char *str,
                  int max_px, color_t color) {
    if (!s || !f || !str) return x;
    text_fit_t fit;
    text_fit(f, str, max_px, &fit);
    int pen = draw_str(s, f, x, y, str, fit.bytes, color, 255);
    if (fit.truncated) {
        pen += kern_of(f, fit.last_index, fit.ell_index);
        if (fit.ellipsis_cp) {
            draw_glyph(s, f, fit.ell_index, pen, y, color);
            pen += f->xa[fit.ell_index];
        } else {
            /* Three periods are separate glyphs, so draw_str carries their own
             * kerning; the cut's last glyph still tightens against the first. */
            pen = draw_str(s, f, pen, y, "...", -1, color, 255);
        }
    }
    return pen;
}

/* Back-buffer text: same glyph walk as text_draw, but targeting a raw
 * framebuffer pointer. `pitch` is the back-buffer stride in PIXELS, matching
 * fb_get_stride() and every bb-based caller, so it is converted to the byte
 * pitch a surface carries. Wrapping the buffer in a surface view keeps the bb
 * path on exactly the same clipping, gamma prep and blending as text_draw
 * instead of a second copy of the blend that could drift. */
int text_draw_bb(uint32_t *bb, int pitch, const baked_font_t *f, int x, int y,
                 const char *str, color_t color) {
    if (!bb || !f || !str) return x;
    fb_info_t *fb = fb_get_info();
    surface_t view;
    view.pixels = bb;
    view.w = fb ? (int)fb->width : 1024;
    view.h = fb ? (int)fb->height : 768;
    view.pitch = pitch * 4;
    return draw_str(&view, f, x, y, str, -1, color, 255);
}
