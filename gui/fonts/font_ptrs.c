// Font initialization - includes all baked font headers and provides external symbols
// This file must be compiled separately to get external linkage for the font data

#include "../text.h"

#include "ui_11.h"
#include "ui_12.h"
#include "ui_13.h"
#include "ui_15.h"
#include "ui_18.h"
#include "ui_24.h"
#include "ubold_11.h"
#include "ubold_12.h"
#include "ubold_13.h"
#include "ubold_15.h"
#include "ubold_18.h"
#include "ubold_24.h"
#include "mono_11.h"
#include "mono_12.h"
#include "mono_13.h"
#include "mono_15.h"
#include "mono_18.h"
#include "mono_24.h"
#include "blocks.h"

/* Baking sizes, ascending; keep in sync with FONT_SIZES in the Makefile. */
static const int font_sizes[6] = { 11, 12, 13, 15, 18, 24 };

#define FONT_ENTRY(pfx, s) \
    { pfx##s##_FIRST_CP, pfx##s##_GLYPH_COUNT, pfx##s##_LINE_HEIGHT, \
      pfx##s##_gw, pfx##s##_gh, pfx##s##_xo, pfx##s##_yo, pfx##s##_xa, \
      pfx##s##_bo, pfx##s##_bitmap, pfx##s##_kern }

#define FONT_ENTRY_NOKERN(pfx, s) \
    { pfx##s##_FIRST_CP, pfx##s##_GLYPH_COUNT, pfx##s##_LINE_HEIGHT, \
      pfx##s##_gw, pfx##s##_gh, pfx##s##_xo, pfx##s##_yo, pfx##s##_xa, \
      pfx##s##_bo, pfx##s##_bitmap, NULL }

static const baked_font_t ui_faces[6] = {
    FONT_ENTRY(UI, 11), FONT_ENTRY(UI, 12), FONT_ENTRY(UI, 13),
    FONT_ENTRY(UI, 15), FONT_ENTRY(UI, 18), FONT_ENTRY(UI, 24)
};
static const baked_font_t ubold_faces[6] = {
    FONT_ENTRY(UBOLD, 11), FONT_ENTRY(UBOLD, 12), FONT_ENTRY(UBOLD, 13),
    FONT_ENTRY(UBOLD, 15), FONT_ENTRY(UBOLD, 18), FONT_ENTRY(UBOLD, 24)
};
static const baked_font_t mono_faces[6] = {
    FONT_ENTRY_NOKERN(MONO, 11), FONT_ENTRY_NOKERN(MONO, 12), FONT_ENTRY_NOKERN(MONO, 13),
    FONT_ENTRY_NOKERN(MONO, 15), FONT_ENTRY_NOKERN(MONO, 18), FONT_ENTRY_NOKERN(MONO, 24)
};

/* Block Elements and box-drawing live outside the 32..255 range the three text
 * faces cover, so they get their own face. Block Elements are baked
 * cell-filling: every glyph is exactly one character cell, which is what lets
 * them tile into a banner. Box drawing uses the tight glyph box. */
static const baked_font_t blocks_font = {
    BLOCKS_FIRST_CP, BLOCKS_GLYPH_COUNT, BLOCKS_LINE_HEIGHT,
    BLOCKS_gw, BLOCKS_gh, BLOCKS_xo, BLOCKS_yo, BLOCKS_xa, BLOCKS_bo, BLOCKS_bitmap, NULL
};

static const baked_font_t *pick(const baked_font_t *faces, int want) {
    const baked_font_t *best = &faces[2];  /* 13px, near the old default */
    for (int i = 0; i < 6; i++) {
        int px = font_sizes[i];
        if (px == want) return &faces[i];
        if (px < want) best = &faces[i];
    }
    return best;
}

const baked_font_t *font_ui(void)         { return &ui_faces[3]; }    /* 15px */
const baked_font_t *font_mono(void)       { return &mono_faces[3]; }  /* 15px */
const baked_font_t *font_bold(void)       { return &ubold_faces[3]; } /* 15px */
const baked_font_t *font_blocks(void)     { return &blocks_font; }

const baked_font_t *font_ui_sized(int px)   { return pick(ui_faces, px); }
const baked_font_t *font_bold_sized(int px) { return pick(ubold_faces, px); }
const baked_font_t *font_mono_sized(int px) { return pick(mono_faces, px); }

/* The face that actually contains a codepoint, or NULL if none does. Callers
 * that draw a whole string stay on a single face; the terminal, which picks a
 * face per cell, needs this to fall back for block characters. */
const baked_font_t *font_for_cp(uint32_t cp) {
    const baked_font_t *mono_font = &mono_faces[3];
    if (cp >= (uint32_t)mono_font->first_cp &&
        cp < (uint32_t)(mono_font->first_cp + mono_font->glyph_count))
        return mono_font;
    if (cp >= (uint32_t)blocks_font.first_cp &&
        cp < (uint32_t)(blocks_font.first_cp + blocks_font.glyph_count))
        return &blocks_font;
    return NULL;
}

/* Extern symbols used by gui/desktop_boot.c to hand the font data to the Rust
 * GUI core (rust_gui_init_fonts). They mirror the 15px faces. */
const uint16_t *ui_gw_ptr     = UI15_gw;
const uint16_t *ui_gh_ptr     = UI15_gh;
const int8_t  *ui_xo_ptr      = UI15_xo;
const int8_t  *ui_yo_ptr      = UI15_yo;
const uint16_t *ui_xa_ptr     = UI15_xa;
const uint32_t *ui_bo_ptr     = UI15_bo;
const uint8_t *ui_bitmap_ptr  = UI15_bitmap;
const uint32_t ui_bitmap_size = sizeof(UI15_bitmap);

const uint16_t *mono_gw_ptr     = MONO15_gw;
const uint16_t *mono_gh_ptr     = MONO15_gh;
const int8_t  *mono_xo_ptr      = MONO15_xo;
const int8_t  *mono_yo_ptr      = MONO15_yo;
const uint16_t *mono_xa_ptr     = MONO15_xa;
const uint32_t *mono_bo_ptr     = MONO15_bo;
const uint8_t *mono_bitmap_ptr  = MONO15_bitmap;
const uint32_t mono_bitmap_size = sizeof(MONO15_bitmap);

const uint16_t *ubold_gw_ptr     = UBOLD15_gw;
const uint16_t *ubold_gh_ptr     = UBOLD15_gh;
const int8_t  *ubold_xo_ptr      = UBOLD15_xo;
const int8_t  *ubold_yo_ptr      = UBOLD15_yo;
const uint16_t *ubold_xa_ptr     = UBOLD15_xa;
const uint32_t *ubold_bo_ptr     = UBOLD15_bo;
const uint8_t *ubold_bitmap_ptr  = UBOLD15_bitmap;
const uint32_t ubold_bitmap_size = sizeof(UBOLD15_bitmap);

const uint16_t *blocks_gw_ptr     = BLOCKS_gw;
const uint16_t *blocks_gh_ptr     = BLOCKS_gh;
const int8_t  *blocks_xo_ptr      = BLOCKS_xo;
const int8_t  *blocks_yo_ptr      = BLOCKS_yo;
const uint16_t *blocks_xa_ptr     = BLOCKS_xa;
const uint32_t *blocks_bo_ptr     = BLOCKS_bo;
const uint8_t *blocks_bitmap_ptr  = BLOCKS_bitmap;
const uint32_t blocks_bitmap_size = sizeof(BLOCKS_bitmap);
