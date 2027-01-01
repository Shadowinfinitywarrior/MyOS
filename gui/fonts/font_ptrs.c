// Font initialization - only include sizes needed for modern UI
// 13px for UI text, 13px UBOLD for titles, 13px MONO for code, 18px UBOLD for headings

#include "../text.h"

#include "ui_13.h"
#include "ubold_13.h"
#include "mono_13.h"
#include "ubold_18.h"
#include "blocks.h"

#define FONT_ENTRY(pfx, s) \
    { pfx##s##_FIRST_CP, pfx##s##_GLYPH_COUNT, pfx##s##_LINE_HEIGHT, \
      pfx##s##_gw, pfx##s##_gh, pfx##s##_xo, pfx##s##_yo, pfx##s##_xa, \
      pfx##s##_bo, pfx##s##_bitmap, pfx##s##_kern }

#define FONT_ENTRY_NOKERN(pfx, s) \
    { pfx##s##_FIRST_CP, pfx##s##_GLYPH_COUNT, pfx##s##_LINE_HEIGHT, \
      pfx##s##_gw, pfx##s##_gh, pfx##s##_xo, pfx##s##_yo, pfx##s##_xa, \
      pfx##s##_bo, pfx##s##_bitmap, NULL }

/* Only 13px and 18px UBOLD fonts included */
static const baked_font_t ui_faces[1] = {
    FONT_ENTRY(UI, 13)
};
static const baked_font_t ubold_faces[2] = {
    FONT_ENTRY(UBOLD, 13), FONT_ENTRY(UBOLD, 18)
};
static const baked_font_t mono_faces[1] = {
    FONT_ENTRY_NOKERN(MONO, 13)
};

/* Block Elements and box-drawing live outside the 32..255 range the three text
 * faces cover, so they get their own face. Block Elements are baked
 * cell-filling: every glyph is exactly one character cell, which is what lets
 * them tile into a banner. Box drawing uses the tight glyph box. */
static const baked_font_t blocks_font = {
    BLOCKS_FIRST_CP, BLOCKS_GLYPH_COUNT, BLOCKS_LINE_HEIGHT,
    BLOCKS_gw, BLOCKS_gh, BLOCKS_xo, BLOCKS_yo, BLOCKS_xa, BLOCKS_bo, BLOCKS_bitmap, NULL
};

const baked_font_t *font_ui(void)         { return &ui_faces[0]; }    /* 13px */
const baked_font_t *font_mono(void)       { return &mono_faces[0]; }  /* 13px */
const baked_font_t *font_bold(void)       { return &ubold_faces[0]; } /* 13px UBOLD */

const baked_font_t *font_ui_sized(int px)   { (void)px; return &ui_faces[0]; }
const baked_font_t *font_bold_sized(int px) { return px == 18 ? &ubold_faces[1] : &ubold_faces[0]; }
const baked_font_t *font_mono_sized(int px) { (void)px; return &mono_faces[0]; }

/* The face that actually contains a codepoint, or NULL if none does. Callers
 * that draw a whole string stay on a single face; the terminal, which picks a
 * face per cell, needs this to fall back for block characters. */
const baked_font_t *font_for_cp(uint32_t cp) {
    const baked_font_t *mono_font = &mono_faces[0];
    if (cp >= (uint32_t)mono_font->first_cp &&
        cp < (uint32_t)(mono_font->first_cp + mono_font->glyph_count))
        return mono_font;
    if (cp >= (uint32_t)blocks_font.first_cp &&
        cp < (uint32_t)(blocks_font.first_cp + blocks_font.glyph_count))
        return &blocks_font;
    return NULL;
}

/* Extern symbols used by gui/desktop_boot.c to hand the font data to the GUI
 * GUI core (c_gui_init_fonts). They mirror the 13px faces. */
const uint16_t *ui_gw_ptr     = UI13_gw;
const uint16_t *ui_gh_ptr     = UI13_gh;
const int8_t  *ui_xo_ptr      = UI13_xo;
const int8_t  *ui_yo_ptr      = UI13_yo;
const uint16_t *ui_xa_ptr     = UI13_xa;
const uint32_t *ui_bo_ptr     = UI13_bo;
const uint8_t *ui_bitmap_ptr  = UI13_bitmap;
const uint32_t ui_bitmap_size = sizeof(UI13_bitmap);

const uint16_t *mono_gw_ptr     = MONO13_gw;
const uint16_t *mono_gh_ptr     = MONO13_gh;
const int8_t  *mono_xo_ptr      = MONO13_xo;
const int8_t  *mono_yo_ptr      = MONO13_yo;
const uint16_t *mono_xa_ptr     = MONO13_xa;
const uint32_t *mono_bo_ptr     = MONO13_bo;
const uint8_t *mono_bitmap_ptr  = MONO13_bitmap;
const uint32_t mono_bitmap_size = sizeof(MONO13_bitmap);

const uint16_t *ubold_gw_ptr     = UBOLD13_gw;
const uint16_t *ubold_gh_ptr     = UBOLD13_gh;
const int8_t  *ubold_xo_ptr      = UBOLD13_xo;
const int8_t  *ubold_yo_ptr      = UBOLD13_yo;
const uint16_t *ubold_xa_ptr     = UBOLD13_xa;
const uint32_t *ubold_bo_ptr     = UBOLD13_bo;
const uint8_t *ubold_bitmap_ptr  = UBOLD13_bitmap;
const uint32_t ubold_bitmap_size = sizeof(UBOLD13_bitmap);

/* 18px bold used only for headings */
const uint16_t *ubold18_gw_ptr   = UBOLD18_gw;
const uint16_t *ubold18_gh_ptr   = UBOLD18_gh;
const int8_t  *ubold18_xo_ptr    = UBOLD18_xo;
const int8_t  *ubold18_yo_ptr    = UBOLD18_yo;
const uint16_t *ubold18_xa_ptr   = UBOLD18_xa;
const uint32_t *ubold18_bo_ptr   = UBOLD18_bo;
const uint8_t *ubold18_bitmap_ptr = UBOLD18_bitmap;
const uint32_t ubold18_bitmap_size = sizeof(UBOLD18_bitmap);

const uint16_t *blocks_gw_ptr     = BLOCKS_gw;
const uint16_t *blocks_gh_ptr     = BLOCKS_gh;
const int8_t  *blocks_xo_ptr      = BLOCKS_xo;
const int8_t  *blocks_yo_ptr      = BLOCKS_yo;
const uint16_t *blocks_xa_ptr     = BLOCKS_xa;
const uint32_t *blocks_bo_ptr     = BLOCKS_bo;
const uint8_t *blocks_bitmap_ptr  = BLOCKS_bitmap;
const uint32_t blocks_bitmap_size = sizeof(BLOCKS_bitmap);