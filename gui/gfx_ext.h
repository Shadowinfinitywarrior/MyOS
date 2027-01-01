#ifndef GFX_EXT_H
#define GFX_EXT_H

#include "../include/types.h"

#define GFX_MAX_MONITORS 4
#define GFX_SHADER_MAX_INSNS 32

/* 3D API & Shader Compiler */
typedef struct gfx_vec4 {
    int32_t x, y, z, w; /* Q16.16 fixed-point */
} gfx_vec4_t;

typedef struct gfx_shader_prog {
    uint8_t  valid;
    uint32_t insn_count;
    uint32_t bytecode[GFX_SHADER_MAX_INSNS];
} gfx_shader_prog_t;

typedef struct gfx_3d_ctx {
    uint32_t width;
    uint32_t height;
    uint32_t clear_color;
    uint64_t draw_calls;
    gfx_shader_prog_t active_prog;
} gfx_3d_ctx_t;

/* Multi-monitor, Mode & Fractional Scaling */
typedef struct display_output {
    uint8_t  connected;
    uint8_t  primary;
    char     name[16];
    int32_t  x;
    int32_t  y;
    uint32_t width;
    uint32_t height;
    uint16_t refresh_hz;
    uint32_t scale_q16; /* 0x10000 = 1.0x, 0x18000 = 1.5x */
} display_output_t;

/* Color Management & HDR */
typedef struct color_profile {
    int32_t  matrix_3x3[9]; /* Q16.16 */
    uint8_t  hdr_enabled;
    uint32_t max_nits;
} color_profile_t;

void gfx_ext_init(void);
int  gfx_shader_compile(const char *src, gfx_shader_prog_t *out);
void gfx_3d_init(gfx_3d_ctx_t *ctx, uint32_t w, uint32_t h);
int  gfx_3d_draw_triangle(gfx_3d_ctx_t *ctx, const gfx_vec4_t v[3], uint32_t color);

int  display_hotplug(int idx, const char *name, int connected, int32_t x, int32_t y,
                     uint32_t w, uint32_t h, uint16_t hz, uint32_t scale_q16);
int  display_connected_count(void);
const display_output_t *display_get_output(int idx);
uint32_t display_scale_px(uint32_t logical_px, uint32_t scale_q16);

uint8_t  color_hdr_tonemap(uint16_t hdr_val_nits, uint32_t max_nits);
uint32_t color_apply_srgb_gamma(uint8_t linear);

/* Unicode Text Shaping (Tamil/Indic reordering & RTL BiDi) */
int text_decode_utf8(const uint8_t *s, size_t len, uint32_t *cp_out, size_t *consumed);
int text_shape_utf8(const char *utf8, uint32_t *glyphs_out, size_t max_glyphs,
                    int *is_rtl_out);

#endif
