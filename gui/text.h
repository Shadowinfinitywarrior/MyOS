#ifndef GUI_TEXT_H
#define GUI_TEXT_H

#include "blit.h"
#include "surface.h"

/* A baked 8-bit alpha-coverage font: the arrays produced by tools/mkbake. All
 * faces share this layout, so the renderer takes them uniformly.
 *
 * `kern` (optional) is a 95x95 int8 kerning table for cp 32..126, indexed by
 * (cp1 - 32) * 95 + (cp2 - 32). Faces with a fixed advance (mono) leave it
 * NULL, so pen movement stays exactly one cell per glyph. */
typedef struct baked_font {
    int           first_cp;
    int           glyph_count;
    int           line_height;
    const uint16_t *gw, *gh;     /* bitmap w/h per glyph            */
    const int8_t  *xo, *yo;      /* bitmap offset from pen position */
    const uint16_t *xa;          /* pen advance per glyph           */
    const uint32_t *bo;          /* byte offset into the bitmap    */
    const uint8_t *bitmap;       /* 8-bit coverage, rows gw wide    */
    const int8_t  *kern;         /* optional 95x95 kerning table    */
} baked_font_t;

/* ui  = proportional, regular weight (labels, menus, body text)
 * mono= proportional but fixed-advance (terminal content)
 * bold= proportional, bold weight (titles, active tab labels)
 *
 * Default sizes are 15px; the *_sized variants serve the UI scale setting and
 * pick the closest baked face (11/12/13/15/18/24). */
const baked_font_t *font_ui(void);
const baked_font_t *font_mono(void);
const baked_font_t *font_bold(void);
const baked_font_t *font_blocks(void);

const baked_font_t *font_ui_sized(int px);
const baked_font_t *font_bold_sized(int px);
const baked_font_t *font_mono_sized(int px);

/* The face that contains `cp`, or NULL if none does. */
const baked_font_t *font_for_cp(uint32_t cp);

/* All text entry points return the pen x after the last glyph, so callers can
 * chain runs and measure without a separate pass. */
int text_draw(surface_t *s, const baked_font_t *f, int x, int y, const char *str,
              color_t color);

/* Draw one codepoint at (x,y), using whichever face contains it and `fallback`
 * when none does. For callers that drive their own character grid (the
 * terminal), where a string cannot be handed over because different cells may
 * need different faces. */
int text_draw_cp(surface_t *s, const baked_font_t *fallback, int x, int y,
                 uint32_t cp, color_t color);
int text_draw_n(surface_t *s, const baked_font_t *f, int x, int y, const char *str,
                int max_bytes, color_t color);
int text_width(const baked_font_t *f, const char *str);
int text_height(const baked_font_t *f);

/* Width of `str` when it has to fit `max_px`: the whole string when it fits,
 * otherwise the widest prefix plus the ellipsis that is appended for it. The
 * result is never greater than `max_px`, so callers can size a box to it.
 * Only the first line is measured; a newline ends the fittable text. */
int text_width_fit(const baked_font_t *f, const char *str, int max_px);

/* Draw as much of `str` as fits `max_px` and, when the string was cut, append
 * a trailing ellipsis (U+2026 where the face carries it, otherwise "...").
 * Returns the pen x after what was drawn. */
int text_draw_fit(surface_t *s, const baked_font_t *f, int x, int y, const char *str,
                  int max_px, color_t color);

/* Draw text with a drop shadow, used for text over wallpaper and video. The
 * offset scales with the face (1px up to 16px line height, 2px above); the
 * wider shadow is softened with two half-strength taps. */
int text_draw_shadow(surface_t *s, const baked_font_t *f, int x, int y,
                     const char *str, color_t color, color_t shadow);

/* Draw text straight onto a back buffer (pitch in bytes), with the same
 * gamma-aware coverage blending as text_draw. Shared by the desktop, login,
 * logo and theme renderers. Returns the pen x after the last glyph. */
int text_draw_bb(uint32_t *bb, int pitch, const baked_font_t *f, int x, int y,
                 const char *str, color_t color);

/* UTF-8 decode; returns bytes consumed and stores the codepoint. Handles the
 * BMP directly. Invalid sequences decode as U+FFFD consuming one byte. */
int utf8_decode(const char *s, uint32_t *cp);

#endif
