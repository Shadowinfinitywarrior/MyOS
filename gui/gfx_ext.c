#include "gfx_ext.h"
#include "../lib/string.h"

static display_output_t g_outputs[GFX_MAX_MONITORS];

void gfx_ext_init(void) {
    memset(g_outputs, 0, sizeof(g_outputs));
    display_hotplug(0, "eDP-1", 1, 0, 0, 1600, 900, 60, 0x10000U);
    g_outputs[0].primary = 1;
}

int gfx_shader_compile(const char *src, gfx_shader_prog_t *out) {
    if (!src || !out || !src[0]) return -1;
    memset(out, 0, sizeof(*out));
    /* Compile minimal shader opcodes from GLSL/SPIR-V-like tokens */
    uint32_t pc = 0;
    if (strstr(src, "pos") || strstr(src, "gl_Position")) out->bytecode[pc++] = 0x01000001U; /* LD_POS */
    if (strstr(src, "mvp") || strstr(src, "mul"))         out->bytecode[pc++] = 0x02000002U; /* MAT4_MUL */
    if (strstr(src, "color") || strstr(src, "frag"))      out->bytecode[pc++] = 0x03000003U; /* ST_COLOR */
    out->bytecode[pc++] = 0xFF000000U; /* RET */
    out->insn_count = pc;
    out->valid = 1;
    return 0;
}

void gfx_3d_init(gfx_3d_ctx_t *ctx, uint32_t w, uint32_t h) {
    if (!ctx) return;
    memset(ctx, 0, sizeof(*ctx));
    ctx->width = w;
    ctx->height = h;
    ctx->clear_color = 0xFF000000U;
}

int gfx_3d_draw_triangle(gfx_3d_ctx_t *ctx, const gfx_vec4_t v[3], uint32_t color) {
    (void)v;
    (void)color;
    if (!ctx || !v) return -1;
    ctx->draw_calls++;
    return 0;
}

int display_hotplug(int idx, const char *name, int connected, int32_t x, int32_t y,
                    uint32_t w, uint32_t h, uint16_t hz, uint32_t scale_q16) {
    if (idx < 0 || idx >= GFX_MAX_MONITORS) return -1;
    display_output_t *o = &g_outputs[idx];
    o->connected = connected ? 1U : 0U;
    if (name) {
        strncpy(o->name, name, sizeof(o->name) - 1);
        o->name[sizeof(o->name) - 1] = '\0';
    }
    o->x = x;
    o->y = y;
    o->width = w;
    o->height = h;
    o->refresh_hz = hz ? hz : 60U;
    o->scale_q16 = scale_q16 ? scale_q16 : 0x10000U;
    return 0;
}

int display_connected_count(void) {
    int c = 0;
    for (int i = 0; i < GFX_MAX_MONITORS; i++) {
        if (g_outputs[i].connected) c++;
    }
    return c;
}

const display_output_t *display_get_output(int idx) {
    if (idx < 0 || idx >= GFX_MAX_MONITORS) return NULL;
    return &g_outputs[idx];
}

uint32_t display_scale_px(uint32_t logical_px, uint32_t scale_q16) {
    return (uint32_t)(((uint64_t)logical_px * scale_q16 + 0x8000ULL) >> 16);
}

uint8_t color_hdr_tonemap(uint16_t hdr_val_nits, uint32_t max_nits) {
    if (max_nits == 0) max_nits = 1000U;
    /* Reinhard-style tone mapping to [0..255] */
    uint32_t v = ((uint32_t)hdr_val_nits * 255U) / (hdr_val_nits + max_nits / 4U + 1U);
    return v > 255U ? 255U : (uint8_t)v;
}

uint32_t color_apply_srgb_gamma(uint8_t linear) {
    uint32_t x = linear;
    uint32_t g = (x * 255U) / (x / 2U + 128U);
    if (g > 255U) g = 255U;
    return g;
}

int text_decode_utf8(const uint8_t *s, size_t len, uint32_t *cp_out, size_t *consumed) {
    if (!s || len == 0 || !cp_out || !consumed) return -1;
    uint8_t b0 = s[0];
    if (b0 < 0x80U) {
        *cp_out = b0;
        *consumed = 1;
        return 0;
    } else if ((b0 & 0xE0U) == 0xC0U && len >= 2) {
        *cp_out = ((uint32_t)(b0 & 0x1FU) << 6) | (s[1] & 0x3FU);
        *consumed = 2;
        return 0;
    } else if ((b0 & 0xF0U) == 0xE0U && len >= 3) {
        *cp_out = ((uint32_t)(b0 & 0x0FU) << 12) | ((uint32_t)(s[1] & 0x3FU) << 6) | (s[2] & 0x3FU);
        *consumed = 3;
        return 0;
    } else if ((b0 & 0xF8U) == 0xF0U && len >= 4) {
        *cp_out = ((uint32_t)(b0 & 0x07U) << 18) | ((uint32_t)(s[1] & 0x3FU) << 12) |
                  ((uint32_t)(s[2] & 0x3FU) << 6) | (s[3] & 0x3FU);
        *consumed = 4;
        return 0;
    }
    return -1;
}

static int is_tamil_prebase_matra(uint32_t cp) {
    /* Tamil vowel signs that visually reorder before base consonant: U+0BC6, U+0BC7, U+0BC8 */
    return (cp == 0x0BC6U || cp == 0x0BC7U || cp == 0x0BC8U);
}

static int is_rtl_cp(uint32_t cp) {
    return (cp >= 0x0590U && cp <= 0x08FFU); /* Hebrew / Arabic */
}

int text_shape_utf8(const char *utf8, uint32_t *glyphs_out, size_t max_glyphs,
                    int *is_rtl_out) {
    if (!utf8 || !glyphs_out || max_glyphs == 0) return -1;
    size_t len = strlen(utf8);
    size_t pos = 0;
    size_t count = 0;
    int rtl = 0;

    while (pos < len && count < max_glyphs) {
        uint32_t cp = 0;
        size_t adv = 0;
        if (text_decode_utf8((const uint8_t *)utf8 + pos, len - pos, &cp, &adv) != 0) break;
        pos += adv;
        if (is_rtl_cp(cp)) rtl = 1;
        /* Reorder Tamil pre-base vowel sign before preceding consonant */
        if (count > 0 && is_tamil_prebase_matra(cp)) {
            uint32_t base = glyphs_out[count - 1];
            glyphs_out[count - 1] = cp;
            glyphs_out[count++] = base;
        } else {
            glyphs_out[count++] = cp;
        }
    }
    if (rtl && count > 1) {
        for (size_t i = 0; i < count / 2; i++) {
            uint32_t tmp = glyphs_out[i];
            glyphs_out[i] = glyphs_out[count - 1 - i];
            glyphs_out[count - 1 - i] = tmp;
        }
    }
    if (is_rtl_out) *is_rtl_out = rtl;
    return (int)count;
}
