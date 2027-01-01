/* mkbake - bake a TrueType font into kernel-side 8-bit alpha-coverage glyphs.
 *
 * Host tool. Rasterises a fixed codepoint range at a fixed pixel size and
 * emits a C header of grayscale (alpha coverage) glyphs plus per-glyph
 * metrics, so the kernel can draw anti-aliased proportional text with no
 * TrueType code and no font parsing.
 *
 *   mkbake <font.ttf> <out.h> <name> <px> <first_cp> <last_cp> [kern]
 *
 * Output layout: glyphs are stored as one coverage byte per pixel, rows are
 * `gw` bytes wide, glyphs in codepoint order, concatenated into one byte
 * array. Metrics are parallel arrays (w, h, xoff, yoff, xadvance) indexed by
 * (cp - first_cp). With the optional `kern` argument a 95x95 int8 table of
 * kerning adjustments for the ASCII printable range is also emitted.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"

#define KERN_RANGE 95  /* cp 32..126, the kernable ASCII printable range */

static unsigned char *bitmap;
static size_t bitmap_cap, bitmap_len;

static void emit(int byte) {
    if (bitmap_len == bitmap_cap) {
        bitmap_cap = bitmap_cap ? bitmap_cap * 2 : 65536;
        bitmap = realloc(bitmap, bitmap_cap);
        if (!bitmap) { fprintf(stderr, "oom\n"); exit(1); }
    }
    bitmap[bitmap_len++] = (unsigned char)byte;
}

int main(int argc, char **argv) {
    if (argc < 7) {
        fprintf(stderr, "usage: %s font.ttf out.h NAME px first_cp last_cp [kern]\n", argv[0]);
        return 1;
    }
    const char *ttf_path = argv[1];
    const char *out_path = argv[2];
    const char *name     = argv[3];
    int      px          = atoi(argv[4]);
    /* Base 0, not atoi: the block-element range we bake for the terminal banner
     * (U+2580..U+259F) is far past anything reachable by decimal. */
    int      first_cp    = (int)strtol(argv[5], NULL, 0);
    int      last_cp     = (int)strtol(argv[6], NULL, 0);
    bool     with_kern   = (argc >= 8 && strcmp(argv[7], "kern") == 0);

    FILE *f = fopen(ttf_path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", ttf_path); return 1; }
    fseek(f, 0, SEEK_END);
    long ttf_size = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *ttf = malloc((size_t)ttf_size);
    if (!ttf || fread(ttf, 1, (size_t)ttf_size, f) != (size_t)ttf_size) {
        fprintf(stderr, "cannot read %s\n", ttf_path);
        return 1;
    }
    fclose(f);

    stbtt_fontinfo info;
    if (!stbtt_InitFont(&info, ttf, stbtt_GetFontOffsetForIndex(ttf, 0))) {
        fprintf(stderr, "not a TTF/OTF we can parse: %s\n", ttf_path);
        return 1;
    }

    float scale = stbtt_ScaleForPixelHeight(&info, (float)px);
    int ascent, descent, line_gap;
    stbtt_GetFontVMetrics(&info, &ascent, &descent, &line_gap);
    int line_height = (int)((float)(ascent - descent + line_gap) * scale + 0.5f);
    if (line_height <= 0) line_height = px + 1;
    /* Distance from the baseline up to the top of the line box. stb reports
     * glyph box offsets relative to the baseline (negative = above it), but the
     * kernel draws each cell with y at the TOP of the line box, so baked yoff
     * values are rebased onto the line top. */
    int ascent_px = (int)((float)ascent * scale + 0.5f);

    int n = last_cp - first_cp + 1;
    int *w = calloc((size_t)n, sizeof(int)), *h = calloc((size_t)n, sizeof(int));
    int *xo = calloc((size_t)n, sizeof(int)), *yo = calloc((size_t)n, sizeof(int));
    int *xa = calloc((size_t)n, sizeof(int));
    if (!w || !h || !xo || !yo || !xa) { fprintf(stderr, "oom\n"); return 1; }

    /* The cell box that Unicode Block Elements have to fill, taken from the
     * space advance so it matches whatever the face uses for one column. */
    int adv_space = 0;
    stbtt_GetCodepointHMetrics(&info, ' ', &adv_space, NULL);
    int cell_w = (int)((float)adv_space * scale + 0.5f);
    if (cell_w <= 0) cell_w = px;

    for (int i = 0; i < n; i++) {
        int cp = first_cp + i;
        int gw = 0, gh = 0, gx0 = 0, gy0 = 0, adv = 0;
        stbtt_GetCodepointHMetrics(&info, cp, &adv, NULL);
        xa[i] = (int)((float)adv * scale + 0.5f);
        int is_block = (cp >= 0x2580 && cp <= 0x259F);
        if (cp == ' ') {
            /* space has no outline, but still needs its advance */
        } else if (is_block) {
            /* Block Elements are defined by covering the whole character cell,
             * so snap them to the cell box instead of using the tight box. */
            gx0 = 0; gy0 = 0; gw = cell_w; gh = line_height;
        } else {
            int x1 = 0, y1 = 0;
            stbtt_GetCodepointBitmapBox(&info, cp, scale, scale, &gx0, &gy0, &x1, &y1);
            gw = x1 - gx0;
            gh = y1 - gy0;
            if (gw < 0) gw = 0;
            if (gh < 0) gh = 0;
        }
        w[i] = gw; h[i] = gh; xo[i] = gx0;
        yo[i] = is_block ? 0 : (gy0 + ascent_px);
        if (xa[i] <= 0) xa[i] = gw > 0 ? gw + 1 : 4;

        /* 8bpp: one coverage byte per pixel, rows gw bytes wide. */
        for (int row = 0; row < gh; row++)
            for (int col = 0; col < gw; col++) emit(0);
    }

    unsigned char *row8 = NULL;
    size_t row8_cap = 0;
    /* Supersampling factor for the downsample below. Thin horizontal strokes
     * need it: '_' rasterises into a 2px-tall box, and at 1:1 the bar can land
     * between sample rows. 4x4 box filtering also produces smooth coverage. */
    const int SS = 4;
    for (int i = 0; i < n; i++) {
        int cp = first_cp + i;
        if (cp == ' ' || w[i] == 0 || h[i] == 0) continue;

        int bw = w[i] * SS, bh = h[i] * SS;
        size_t need8 = (size_t)bw * (size_t)bh;
        if (need8 > row8_cap) { row8_cap = need8; row8 = realloc(row8, row8_cap); }
        stbtt_MakeCodepointBitmap(&info, row8, bw, bh, bw, scale * SS, scale * SS, cp);

        size_t off = 0;
        for (int k = 0; k < i; k++) off += (size_t)(w[k] * h[k]);
        unsigned char *dst = bitmap + off;
        for (int r = 0; r < h[i]; r++) {
            const unsigned char *src = row8 + (size_t)r * SS * bw;
            unsigned char *out = dst + (size_t)r * w[i];
            for (int col = 0; col < w[i]; col++) {
                /* Box-filter the SSxSS block down to one coverage byte. */
                unsigned sum = 0;
                for (int sy = 0; sy < SS; sy++) {
                    const unsigned char *srow = src + (size_t)sy * bw;
                    for (int sx = 0; sx < SS; sx++) sum += srow[col * SS + sx];
                }
                out[col] = (unsigned char)(sum / (SS * SS));
            }
        }
    }
    free(row8);

    FILE *o = fopen(out_path, "w");
    if (!o) { fprintf(stderr, "cannot write %s\n", out_path); return 1; }

    fprintf(o, "/* Generated by tools/mkbake - do not edit.\n");
    fprintf(o, " * source: %s\n * size: %dpx  codepoints: %d..%d\n */\n",
            ttf_path, px, first_cp, last_cp);
    fprintf(o, "#ifndef FONT_%s_H\n#define FONT_%s_H\n\n", name, name);
    fprintf(o, "#include \"../include/types.h\"\n\n");
    fprintf(o, "#define %s_FIRST_CP   %d\n", name, first_cp);
    fprintf(o, "#define %s_LAST_CP    %d\n", name, last_cp);
    fprintf(o, "#define %s_GLYPH_COUNT %d\n", name, n);
    fprintf(o, "#define %s_PIXEL_SIZE %d\n", name, px);
    fprintf(o, "#define %s_LINE_HEIGHT %d\n\n", name, line_height);

    fprintf(o, "/* Parallel per-glyph metric arrays, indexed by (cp - %s_FIRST_CP). */\n", name);
    fprintf(o, "static const uint16_t %s_gw[] = {", name);
    for (int i = 0; i < n; i++) fprintf(o, "%s%d", i ? "," : "", w[i]);
    fprintf(o, "};\n");
    fprintf(o, "static const uint16_t %s_gh[] = {", name);
    for (int i = 0; i < n; i++) fprintf(o, "%s%d", i ? "," : "", h[i]);
    fprintf(o, "};\n");
    fprintf(o, "static const int8_t %s_xo[] = {", name);
    for (int i = 0; i < n; i++) fprintf(o, "%s%d", i ? "," : "", xo[i]);
    fprintf(o, "};\n");
    fprintf(o, "static const int8_t %s_yo[] = {", name);
    for (int i = 0; i < n; i++) fprintf(o, "%s%d", i ? "," : "", yo[i]);
    fprintf(o, "};\n");
    fprintf(o, "static const uint16_t %s_xa[] = {", name);
    for (int i = 0; i < n; i++) fprintf(o, "%s%d", i ? "," : "", xa[i]);
    fprintf(o, "};\n\n");

    /* Byte offset of each glyph within the concatenated bitmap (8bpp). */
    fprintf(o, "static const uint32_t %s_bo[] = {", name);
    {
        uint32_t off = 0;
        for (int i = 0; i < n; i++) {
            fprintf(o, "%s%u", i ? "," : "", off);
            off += (uint32_t)(w[i] * h[i]);
        }
    }
    fprintf(o, "};\n\n");

    fprintf(o, "/* 8-bit alpha-coverage glyph bitmaps, rows gw bytes wide, glyphs in codepoint order. */\n");
    fprintf(o, "static const uint8_t %s_bitmap[%zu] = {\n", name, bitmap_len);
    for (size_t i = 0; i < bitmap_len; i++) {
        if ((i % 16) == 0) fprintf(o, "\n   ");
        fprintf(o, " 0x%02x,", bitmap[i]);
    }
    fprintf(o, "\n};\n\n");

    /* Kerning: 95x95 int8 table for cp 32..126. Only emitted on request; faces
     * that must keep a fixed advance (mono) omit it entirely. */
    if (with_kern) {
        int8_t *kt = calloc(KERN_RANGE * KERN_RANGE, sizeof(int8_t));
        if (!kt) { fprintf(stderr, "oom\n"); return 1; }
        for (int a = 0; a < KERN_RANGE; a++) {
            for (int b = 0; b < KERN_RANGE; b++) {
                int av = stbtt_GetGlyphKernAdvance(&info,
                                                   stbtt_FindGlyphIndex(&info, 32 + a),
                                                   stbtt_FindGlyphIndex(&info, 32 + b));
                float px_av = (float)av * scale;
                int v = (int)(px_av + (px_av >= 0 ? 0.5f : -0.5f));
                if (v > 127) v = 127;
                if (v < -127) v = -127;
                kt[a * KERN_RANGE + b] = (int8_t)v;
            }
        }
        fprintf(o, "/* Kerning adjustments (pixels) for cp 32..126, indexed by (cp1-32)*%d + (cp2-32). */\n", KERN_RANGE);
        fprintf(o, "static const int8_t %s_kern[%d] = {", name, KERN_RANGE * KERN_RANGE);
        for (int i = 0; i < KERN_RANGE * KERN_RANGE; i++) {
            if ((i % 16) == 0) fprintf(o, "\n   ");
            fprintf(o, " %d,", kt[i]);
        }
        fprintf(o, "\n};\n\n");
        free(kt);
    }

    fprintf(o, "#endif\n");
    fclose(o);

    fprintf(stderr, "mkbake: %s -> %s  %d glyphs, %zu bytes of coverage, line_height=%d%s\n",
            ttf_path, out_path, n, bitmap_len, line_height,
            with_kern ? " (+kern)" : "");
    return 0;
}
