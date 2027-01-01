#include "graphics.h"
#include "../gui/myos_logo_baked.h"
#include "../lib/string.h"
extern char font8x8_basic[128][8];
#include "../drivers/framebuffer.h"

#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

static fb_info_t *g_fb = NULL;
static bool g_graphics_initialized = false;

static inline int gfx_imin(int a, int b) { return a < b ? a : b; }
static inline int gfx_imax(int a, int b) { return a > b ? a : b; }
static inline int gfx_iabs(int a) { return a < 0 ? -a : a; }
static inline int gfx_iclamp(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static inline uint32_t gfx_isqrt32(uint32_t n) {
    uint32_t root = 0;
    uint32_t bit = 1u << 30;
    while (bit > n) bit >>= 2;
    while (bit != 0) {
        if (n >= root + bit) {
            n -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
        bit >>= 2;
    }
    return root;
}

static inline uint32_t gfx_blend_rgb(uint32_t dst, uint32_t src, int a255) {
    if (a255 <= 0) return dst;
    if (a255 >= 255) return src;
    int inv = 255 - a255;
    int dr = (int)((dst >> 16) & 0xFFu);
    int dg = (int)((dst >> 8) & 0xFFu);
    int db = (int)(dst & 0xFFu);
    int sr = (int)((src >> 16) & 0xFFu);
    int sg = (int)((src >> 8) & 0xFFu);
    int sb = (int)(src & 0xFFu);
    int r = (dr * inv + sr * a255 + 127) / 255;
    int g = (dg * inv + sg * a255 + 127) / 255;
    int b = (db * inv + sb * a255 + 127) / 255;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static inline uint32_t gfx_lerp_rgb(uint32_t c0, uint32_t c1, int t255) {
    t255 = gfx_iclamp(t255, 0, 255);
    int r0 = (int)((c0 >> 16) & 0xFFu);
    int g0 = (int)((c0 >> 8) & 0xFFu);
    int b0 = (int)(c0 & 0xFFu);
    int r1 = (int)((c1 >> 16) & 0xFFu);
    int g1 = (int)((c1 >> 8) & 0xFFu);
    int b1 = (int)(c1 & 0xFFu);
    int r = r0 + ((r1 - r0) * t255) / 255;
    int g = g0 + ((g1 - g0) * t255) / 255;
    int b = b0 + ((b1 - b0) * t255) / 255;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static void gfx_damage_clipped(int x, int y, int w, int h) {
    if (!g_fb || w <= 0 || h <= 0) return;
    int fb_w = (int)g_fb->width;
    int fb_h = (int)g_fb->height;
    int x1 = gfx_imax(x, 0);
    int y1 = gfx_imax(y, 0);
    int x2 = gfx_imin(x + w, fb_w);
    int y2 = gfx_imin(y + h, fb_h);
    if (x1 < x2 && y1 < y2) {
        fb_add_damage(x1, y1, x2 - x1, y2 - y1);
    }
}

void gui_graphics_init(void) {
    if (g_graphics_initialized) return;
    
    fb_init();
    g_fb = fb_get_info();
    g_graphics_initialized = true;
}

fb_info_t *gui_get_fb_info(void) {
    return g_fb;
}

void gui_clear(gui_color_t color) {
    if (!g_graphics_initialized) return;
    
    // Use backbuffer if available
    uint32_t *target = (uint32_t *)fb_get_backbuffer();
    if (!target) target = (uint32_t *)g_fb->virt_addr;
    
    uint32_t fb_color = (color.r << 16) | (color.g << 8) | color.b;
    
    for (uint32_t i = 0; i < g_fb->width * g_fb->height; i++) {
        target[i] = fb_color;
    }
    
    // Mark full screen as damaged
    fb_add_damage(0, 0, g_fb->width, g_fb->height);
}

void gui_put_pixel(int x, int y, gui_color_t color) {
    if (!g_graphics_initialized || !g_fb) return;
    if (x < 0 || x >= (int)g_fb->width || y < 0 || y >= (int)g_fb->height) return;
    
    // Use backbuffer if available
    uint32_t *target = (uint32_t *)fb_get_backbuffer();
    if (!target) target = (uint32_t *)g_fb->virt_addr;
    
    uint32_t fb_color = (color.r << 16) | (color.g << 8) | color.b;
    target[y * g_fb->width + x] = fb_color;
    
    // Mark single pixel as damaged
    fb_add_damage(x, y, 1, 1);
}

gui_color_t gui_get_pixel(int x, int y) {
    gui_color_t c = {0, 0, 0, 0};
    if (!g_graphics_initialized || !g_fb) return c;
    if (x < 0 || x >= (int)g_fb->width || y < 0 || y >= (int)g_fb->height) return c;
    uint32_t fb_color = fb_get_pixel(x, y);
    c.r = (fb_color >> 16) & 0xFF;
    c.g = (fb_color >> 8) & 0xFF;
    c.b = fb_color & 0xFF;
    c.a = 255;
    return c;
}

void gui_fill_rect(int x, int y, int w, int h, gui_color_t color) {
    if (!g_graphics_initialized || !g_fb) return;
    if (w <= 0 || h <= 0) return;
    
    int x1 = x < 0 ? 0 : x;
    int y1 = y < 0 ? 0 : y;
    int x2 = (x + w > (int)g_fb->width) ? (int)g_fb->width : (x + w);
    int y2 = (y + h > (int)g_fb->height) ? (int)g_fb->height : (y + h);
    
    if (x1 >= x2 || y1 >= y2) return;
    
    // Use backbuffer if available
    uint32_t *target = (uint32_t *)fb_get_backbuffer();
    if (!target) target = (uint32_t *)g_fb->virt_addr;
    
    uint32_t fb_color = (color.r << 16) | (color.g << 8) | color.b;
    
    for (int yy = y1; yy < y2; yy++) {
        uint32_t *row = target + yy * g_fb->width + x1;
        for (int xx = x1; xx < x2; xx++) {
            *row++ = fb_color;
        }
    }
    
    // Mark region as damaged
    fb_add_damage(x1, y1, x2 - x1, y2 - y1);
}

void gui_draw_rect(int x, int y, int w, int h, gui_color_t color) {
    if (w <= 0 || h <= 0) return;
    gui_draw_hline(x, y, w, color);
    gui_draw_hline(x, y + h - 1, w, color);
    gui_draw_vline(x, y, h, color);
    gui_draw_vline(x + w - 1, y, h, color);
}

void gui_draw_hline(int x, int y, int w, gui_color_t color) {
    if (!g_graphics_initialized || !g_fb || w <= 0) return;
    int x1 = x < 0 ? 0 : x;
    int x2 = (x + w > (int)g_fb->width) ? (int)g_fb->width : (x + w);
    if (y < 0 || y >= (int)g_fb->height || x1 >= x2) return;
    
    // Use backbuffer if available
    uint32_t *target = (uint32_t *)fb_get_backbuffer();
    if (!target) target = (uint32_t *)g_fb->virt_addr;
    if (!target) return;
    
    uint32_t fb_color = (color.r << 16) | (color.g << 8) | color.b;
    uint32_t *row = target + y * g_fb->width + x1;
    for (int i = x1; i < x2; i++) {
        *row++ = fb_color;
    }
    
    // Mark region as damaged
    fb_add_damage(x1, y, x2 - x1, 1);
}

void gui_draw_vline(int x, int y, int h, gui_color_t color) {
    if (!g_graphics_initialized || !g_fb || h <= 0) return;
    int y1 = y < 0 ? 0 : y;
    int y2 = (y + h > (int)g_fb->height) ? (int)g_fb->height : (y + h);
    if (x < 0 || x >= (int)g_fb->width || y1 >= y2) return;
    
    // Use backbuffer if available
    uint32_t *target = (uint32_t *)fb_get_backbuffer();
    if (!target) target = (uint32_t *)g_fb->virt_addr;
    if (!target) return;
    
    uint32_t fb_color = (color.r << 16) | (color.g << 8) | color.b;
    for (int yy = y1; yy < y2; yy++) {
        target[yy * g_fb->width + x] = fb_color;
    }
    
    // Mark region as damaged
    fb_add_damage(x, y1, 1, y2 - y1);
}

void gui_draw_line(int x1, int y1, int x2, int y2, gui_color_t color) {
    int dx = x2 > x1 ? x2 - x1 : x1 - x2;
    int dy = y2 > y1 ? y2 - y1 : y1 - y2;
    int sx = x1 < x2 ? 1 : -1;
    int sy = y1 < y2 ? 1 : -1;
    int err = dx - dy;
    
    // Calculate bounding box for damage
    int min_x = (x1 < x2) ? x1 : x2;
    int min_y = (y1 < y2) ? y1 : y2;
    int max_x = (x1 > x2) ? x1 : x2;
    int max_y = (y1 > y2) ? y1 : y2;
    
    while (true) {
        gui_put_pixel(x1, y1, color);
        if (x1 == x2 && y1 == y2) break;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x1 += sx; }
        if (e2 < dx) { err += dx; y1 += sy; }
    }
    
    // Mark bounding box as damaged
    fb_add_damage(min_x, min_y, max_x - min_x + 1, max_y - min_y + 1);
}

void gui_draw_char(int x, int y, char c, gui_color_t fg, gui_color_t bg) {
    if (!g_graphics_initialized || !g_fb) return;
    if ((unsigned char)c >= 128) c = '?';
    char *bitmap = font8x8_basic[(int)c];
    uint32_t fg_color = (fg.r << 16) | (fg.g << 8) | fg.b;
    uint32_t bg_color = (bg.r << 16) | (bg.g << 8) | bg.b;
    
    // Use backbuffer if available
    uint32_t *target = (uint32_t *)fb_get_backbuffer();
    if (!target) target = (uint32_t *)g_fb->virt_addr;
    if (!target) return;
    
    int fb_w = (int)g_fb->width;
    int fb_h = (int)g_fb->height;
    for (int r = 0; r < 8; r++) {
        int fy = y + r;
        if (fy < 0 || fy >= fb_h) continue;
        for (int c_bit = 0; c_bit < 8; c_bit++) {
            int fx = x + c_bit;
            if (fx >= 0 && fx < fb_w) {
                uint32_t color = (bitmap[r] & (1 << c_bit)) ? fg_color : bg_color;
                target[fy * fb_w + fx] = color;
            }
        }
    }
    
    // Mark character area as damaged
    gfx_damage_clipped(x, y, 8, 8);
}

void gui_draw_text(int x, int y, const char *text, gui_color_t fg, gui_color_t bg) {
    if (!g_graphics_initialized || !g_fb || !text) return;
    int cx = x;
    int cy = y;
    int max_cx = x;
    while (*text) {
        if (*text == '\n') {
            if (cx > max_cx) max_cx = cx;
            cx = x;
            cy += GUI_FONT_HEIGHT;
        } else {
            gui_draw_char(cx, cy, *text, fg, bg);
            cx += GUI_FONT_WIDTH;
        }
        text++;
    }
    if (cx > max_cx) max_cx = cx;
    gfx_damage_clipped(x, y, max_cx - x, (cy - y) + GUI_FONT_HEIGHT);
}

int gui_text_width(const char *text) {
    int len = 0;
    while (*text && *text != '\n') { len++; text++; }
    return len * GUI_FONT_WIDTH;
}

int gui_text_height(void) {
    return GUI_FONT_HEIGHT;
}

void gui_blit(int dst_x, int dst_y, int src_x, int src_y, int w, int h, uint32_t *src_buffer) {
    if (!g_graphics_initialized || !g_fb || !src_buffer) return;
    if (w <= 0 || h <= 0) return;
    
    int x1 = dst_x < 0 ? 0 : dst_x;
    int y1 = dst_y < 0 ? 0 : dst_y;
    int x2 = (dst_x + w > (int)g_fb->width) ? (int)g_fb->width : (dst_x + w);
    int y2 = (dst_y + h > (int)g_fb->height) ? (int)g_fb->height : (dst_y + h);
    
    if (x1 >= x2 || y1 >= y2) return;
    
    int src_w = x2 - x1;
    int src_h = y2 - y1;
    int src_x_adj = src_x + (x1 - dst_x);
    int src_y_adj = src_y + (y1 - dst_y);
    
    // Use backbuffer if available
    uint32_t *target = (uint32_t *)fb_get_backbuffer();
    if (!target) target = (uint32_t *)g_fb->virt_addr;
    
    for (int yy = 0; yy < src_h; yy++) {
        uint32_t *dst_row = target + (y1 + yy) * g_fb->width + x1;
        uint32_t *src_row = src_buffer + (src_y_adj + yy) * w + src_x_adj;
        for (int xx = 0; xx < src_w; xx++) {
            *dst_row++ = src_row[xx];
        }
    }
    
    // Mark blitted region as damaged
    fb_add_damage(x1, y1, src_w, src_h);
}

// ============================================================================
// Modern UI Primitives
// ============================================================================

void gui_draw_rounded_rect(int x, int y, int w, int h, int radius, gui_color_t color) {
    if (!g_graphics_initialized || !g_fb) return;
    if (w <= 0 || h <= 0 || radius < 0) return;

    int max_radius = (w < h ? w : h) / 2;
    if (radius > max_radius) radius = max_radius;
    if (radius == 0) {
        gui_draw_rect(x, y, w, h, color);
        return;
    }

    uint32_t *target = (uint32_t *)fb_get_backbuffer();
    if (!target) target = (uint32_t *)g_fb->virt_addr;
    if (!target) return;

    int fb_w = (int)g_fb->width;
    int fb_h = (int)g_fb->height;
    int x0 = gfx_imax(x, 0);
    int y0 = gfx_imax(y, 0);
    int x1 = gfx_imin(x + w, fb_w);
    int y1 = gfx_imin(y + h, fb_h);
    if (x0 >= x1 || y0 >= y1) return;

    uint32_t color32 = ((uint32_t)color.r << 16) | ((uint32_t)color.g << 8) | (uint32_t)color.b;
    int r_outer2 = radius * radius;
    int r_inner = radius - 1;
    int r_inner2 = r_inner > 0 ? r_inner * r_inner : -1;

    /* Draw rounded corner outline pixels with full [0, fb_w) x [0, fb_h) clipping */
    for (int r = 0; r < radius; r++) {
        for (int c = 0; c < radius; c++) {
            int dx = radius - 1 - c;
            int dy = radius - 1 - r;
            int d2 = dx * dx + dy * dy;
            if (d2 <= r_outer2 && d2 >= r_inner2) {
                int px, py;
                px = x + c;         py = y + r;
                if (px >= x0 && px < x1 && py >= y0 && py < y1)
                    target[py * fb_w + px] = color32;
                px = x + w - 1 - c; py = y + r;
                if (px >= x0 && px < x1 && py >= y0 && py < y1)
                    target[py * fb_w + px] = color32;
                px = x + c;         py = y + h - 1 - r;
                if (px >= x0 && px < x1 && py >= y0 && py < y1)
                    target[py * fb_w + px] = color32;
                px = x + w - 1 - c; py = y + h - 1 - r;
                if (px >= x0 && px < x1 && py >= y0 && py < y1)
                    target[py * fb_w + px] = color32;
            }
        }
    }

    /* Draw straight top, bottom, left, and right edges with full clipping */
    int ec0 = gfx_imax(x + radius, x0);
    int ec1 = gfx_imin(x + w - radius, x1);
    if (y >= y0 && y < y1) {
        for (int px = ec0; px < ec1; px++)
            target[y * fb_w + px] = color32;
    }
    int by = y + h - 1;
    if (by >= y0 && by < y1) {
        for (int px = ec0; px < ec1; px++)
            target[by * fb_w + px] = color32;
    }

    int er0 = gfx_imax(y + radius, y0);
    int er1 = gfx_imin(y + h - radius, y1);
    if (x >= x0 && x < x1) {
        for (int py = er0; py < er1; py++)
            target[py * fb_w + x] = color32;
    }
    int rx = x + w - 1;
    if (rx >= x0 && rx < x1) {
        for (int py = er0; py < er1; py++)
            target[py * fb_w + rx] = color32;
    }

    gfx_damage_clipped(x0, y0, x1 - x0, y1 - y0);
}

void gui_fill_rounded_rect(int x, int y, int w, int h, int radius, gui_color_t color) {
    if (!g_graphics_initialized || !g_fb) return;
    if (w <= 0 || h <= 0 || radius < 0) return;

    int max_radius = (w < h ? w : h) / 2;
    if (radius > max_radius) radius = max_radius;
    if (radius == 0) {
        gui_fill_rect(x, y, w, h, color);
        return;
    }

    uint32_t *target = (uint32_t *)fb_get_backbuffer();
    if (!target) target = (uint32_t *)g_fb->virt_addr;
    if (!target) return;

    int fb_w = (int)g_fb->width;
    int fb_h = (int)g_fb->height;
    int x0 = gfx_imax(x, 0);
    int y0 = gfx_imax(y, 0);
    int x1 = gfx_imin(x + w, fb_w);
    int y1 = gfx_imin(y + h, fb_h);
    if (x0 >= x1 || y0 >= y1) return;

    uint32_t color32 = ((uint32_t)color.r << 16) | ((uint32_t)color.g << 8) | (uint32_t)color.b;

    /* Fill middle horizontal band */
    int mid_y0 = gfx_imax(y + radius, y0);
    int mid_y1 = gfx_imin(y + h - radius, y1);
    for (int py = mid_y0; py < mid_y1; py++) {
        uint32_t *row = target + py * fb_w;
        for (int px = x0; px < x1; px++) {
            row[px] = color32;
        }
    }

    /* Fill top and bottom middle spans */
    int span_x0 = gfx_imax(x + radius, x0);
    int span_x1 = gfx_imin(x + w - radius, x1);
    for (int r = 0; r < radius; r++) {
        int ty = y + r;
        int by = y + h - 1 - r;
        if (ty >= y0 && ty < y1) {
            uint32_t *row = target + ty * fb_w;
            for (int px = span_x0; px < span_x1; px++)
                row[px] = color32;
        }
        if (by >= y0 && by < y1 && by != ty) {
            uint32_t *row = target + by * fb_w;
            for (int px = span_x0; px < span_x1; px++)
                row[px] = color32;
        }
    }

    /* Fill four rounded corners symmetrically with full clipping */
    int r2 = radius * radius;
    for (int r = 0; r < radius; r++) {
        for (int c = 0; c < radius; c++) {
            int dx = radius - 1 - c;
            int dy = radius - 1 - r;
            if (dx * dx + dy * dy <= r2) {
                int px, py;
                px = x + c;         py = y + r;
                if (px >= x0 && px < x1 && py >= y0 && py < y1)
                    target[py * fb_w + px] = color32;
                px = x + w - 1 - c; py = y + r;
                if (px >= x0 && px < x1 && py >= y0 && py < y1)
                    target[py * fb_w + px] = color32;
                px = x + c;         py = y + h - 1 - r;
                if (px >= x0 && px < x1 && py >= y0 && py < y1)
                    target[py * fb_w + px] = color32;
                px = x + w - 1 - c; py = y + h - 1 - r;
                if (px >= x0 && px < x1 && py >= y0 && py < y1)
                    target[py * fb_w + px] = color32;
            }
        }
    }

    gfx_damage_clipped(x0, y0, x1 - x0, y1 - y0);
}

void gui_draw_shadow(int x, int y, int w, int h, int blur, gui_color_t color) {
    // Multi-layer soft shadow with proper integer alpha blending
    (void)blur;  // Kept for API compatibility

    if (!g_graphics_initialized || !g_fb) return;
    if (w <= 0 || h <= 0) return;

    uint32_t *target = (uint32_t *)fb_get_backbuffer();
    if (!target) target = (uint32_t *)g_fb->virt_addr;
    if (!target) return;

    int scr_w = (int)g_fb->width;
    int scr_h = (int)g_fb->height;
    int offset_x = 4;
    int offset_y = 4;
    uint32_t shadow32 = ((uint32_t)color.r << 16) | ((uint32_t)color.g << 8) | (uint32_t)color.b;

    int dmg_x0 = scr_w, dmg_y0 = scr_h, dmg_x1 = 0, dmg_y1 = 0;

    for (int layer = 0; layer < 3; layer++) {
        int spread = layer * 2;
        int lx0 = gfx_imax(x + offset_x, 0);
        int ly0 = gfx_imax(y + offset_y, 0);
        int lx1 = gfx_imin(x + w + offset_x + spread * 2, scr_w);
        int ly1 = gfx_imin(y + h + offset_y + spread * 2, scr_h);
        if (lx0 >= lx1 || ly0 >= ly1) continue;

        int layer_alpha = 0x30 - layer * 0x10;  // 0x30, 0x20, 0x10
        if (lx0 < dmg_x0) dmg_x0 = lx0;
        if (ly0 < dmg_y0) dmg_y0 = ly0;
        if (lx1 > dmg_x1) dmg_x1 = lx1;
        if (ly1 > dmg_y1) dmg_y1 = ly1;

        for (int sy = ly0; sy < ly1; sy++) {
            uint32_t *row = target + sy * scr_w;
            for (int sx = lx0; sx < lx1; sx++) {
                row[sx] = gfx_blend_rgb(row[sx], shadow32, layer_alpha);
            }
        }
    }

    if (dmg_x0 < dmg_x1 && dmg_y0 < dmg_y1) {
        fb_add_damage(dmg_x0, dmg_y0, dmg_x1 - dmg_x0, dmg_y1 - dmg_y0);
    }
}

void gui_draw_panel_effect(int x, int y, int w, int h, gui_color_t bg_color, int alpha) {
    if (!g_graphics_initialized || !g_fb) return;
    if (w <= 0 || h <= 0) return;

    int a = gfx_iclamp(alpha, 0, 255);
    if (a <= 0) return;

    uint32_t *target = (uint32_t *)fb_get_backbuffer();
    if (!target) target = (uint32_t *)g_fb->virt_addr;
    if (!target) return;

    int fb_w = (int)g_fb->width;
    int fb_h = (int)g_fb->height;
    int x0 = gfx_imax(x, 0);
    int y0 = gfx_imax(y, 0);
    int x1 = gfx_imin(x + w, fb_w);
    int y1 = gfx_imin(y + h, fb_h);
    if (x0 >= x1 || y0 >= y1) return;

    uint32_t bg32 = ((uint32_t)bg_color.r << 16) | ((uint32_t)bg_color.g << 8) | (uint32_t)bg_color.b;

    for (int sy = y0; sy < y1; sy++) {
        uint32_t *row = target + sy * fb_w;
        for (int sx = x0; sx < x1; sx++) {
            row[sx] = (a >= 255) ? bg32 : gfx_blend_rgb(row[sx], bg32, a);
        }
    }

    fb_add_damage(x0, y0, x1 - x0, y1 - y0);
}

// ============================================================================
// Integer Anti-Aliased Vector App Icon Renderer (Pure SDF, zero float/double)
// ============================================================================

typedef struct gfx_icon_pal {
    uint32_t top;
    uint32_t bot;
} gfx_icon_pal_t;

static const gfx_icon_pal_t g_icon_pals[GFX_ICON_COUNT] = {
    { 0x3B82F6u, 0x1D4ED8u }, /* GFX_ICON_MYOS       - cobalt blue */
    { 0x0EA5E9u, 0x0369A1u }, /* GFX_ICON_BROWSER    - ocean sky */
    { 0x60A5FAu, 0x2563EBu }, /* GFX_ICON_FILES      - sapphire */
    { 0x334155u, 0x0F172Au }, /* GFX_ICON_TERMINAL   - slate obsidian */
    { 0x64748Bu, 0x334155u }, /* GFX_ICON_SETTINGS   - titanium */
    { 0xF59E0Bu, 0xB45309u }, /* GFX_ICON_PACKAGES   - amber */
    { 0x8B5CF6u, 0x5B21B6u }, /* GFX_ICON_EDITOR     - violet */
    { 0x10B981u, 0x047857u }, /* GFX_ICON_SYSINFO    - emerald */
    { 0x475569u, 0x1E293Bu }, /* GFX_ICON_DISK       - gunmetal */
    { 0xFACC15u, 0xCA8A04u }, /* GFX_ICON_NOTES      - sunny yellow */
    { 0x4B5563u, 0x1F2937u }, /* GFX_ICON_CALCULATOR - graphite */
    { 0xF8FAFCu, 0xCBD5E1u }, /* GFX_ICON_CALENDAR   - crisp card */
    { 0xEC4899u, 0x9D174Du }, /* GFX_ICON_MUSIC      - magenta */
    { 0x14B8A6u, 0x0F766Eu }, /* GFX_ICON_IMAGES     - teal */
    { 0x38BDF8u, 0x0284C7u }, /* GFX_ICON_HELP       - cerulean */
    { 0x6366F1u, 0x4338CAu }, /* GFX_ICON_ABOUT      - indigo */
    { 0x71717Au, 0x3F3F46u }, /* GFX_ICON_TRASH      - zinc */
    { 0xEF4444u, 0x991B1Bu }, /* GFX_ICON_POWER      - crimson */
    { 0x06B6D4u, 0x0E7490u }, /* GFX_ICON_SCREENSHOT - cyan */
};

static inline int gfx_sdf_cov(int d, int aa) {
    if (aa < 1) aa = 1;
    if (d <= -aa) return 255;
    if (d >=  aa) return 0;
    return ((aa - d) * 255) / (aa * 2);
}

static inline void gfx_icon_layer(uint32_t *col, int d, int aa, uint32_t fg, int alpha) {
    if (d >= aa || alpha <= 0) return;
    int cov = gfx_sdf_cov(d, aa);
    if (alpha < 255) cov = (cov * alpha) / 255;
    *col = gfx_blend_rgb(*col, fg, cov);
}

static inline int gfx_sd_circle(int u, int v, int cx, int cy, int r) {
    int dx = u - cx;
    int dy = v - cy;
    return (int)gfx_isqrt32((uint32_t)(dx * dx + dy * dy)) - r;
}

static inline int gfx_sd_ring(int u, int v, int cx, int cy, int r, int hw) {
    return gfx_iabs(gfx_sd_circle(u, v, cx, cy, r)) - hw;
}

static inline int gfx_sd_round_rect(int u, int v, int cx, int cy, int hw, int hh, int r) {
    int qx = gfx_iabs(u - cx) - (hw - r);
    int qy = gfx_iabs(v - cy) - (hh - r);
    int ox = qx > 0 ? qx : 0;
    int oy = qy > 0 ? qy : 0;
    int outside = (int)gfx_isqrt32((uint32_t)(ox * ox + oy * oy));
    int inside = gfx_imin(gfx_imax(qx, qy), 0);
    return outside + inside - r;
}

static inline int gfx_sd_round_rect_stroke(int u, int v, int cx, int cy, int hw, int hh, int r, int sw) {
    return gfx_iabs(gfx_sd_round_rect(u, v, cx, cy, hw, hh, r)) - sw;
}

static int gfx_sd_segment(int u, int v, int ax, int ay, int bx, int by) {
    int pax = u - ax;
    int pay = v - ay;
    int bax = bx - ax;
    int bay = by - ay;
    int len2 = bax * bax + bay * bay;
    int h = 0;
    if (len2 > 0) {
        int64_t num = ((int64_t)pax * bax + (int64_t)pay * bay) * 1024;
        h = (int)(num / len2);
        h = gfx_iclamp(h, 0, 1024);
    }
    int dx = pax - ((bax * h) >> 10);
    int dy = pay - ((bay * h) >> 10);
    return (int)gfx_isqrt32((uint32_t)(dx * dx + dy * dy));
}

static int gfx_sd_tri(int u, int v, int ax, int ay, int bx, int by, int cx, int cy) {
    int d0 = gfx_sd_segment(u, v, ax, ay, bx, by);
    int d1 = gfx_sd_segment(u, v, bx, by, cx, cy);
    int d2 = gfx_sd_segment(u, v, cx, cy, ax, ay);
    int d = gfx_imin(d0, gfx_imin(d1, d2));
    int c0 = (bx - ax) * (v - ay) - (by - ay) * (u - ax);
    int c1 = (cx - bx) * (v - by) - (cy - by) * (u - bx);
    int c2 = (ax - cx) * (v - cy) - (ay - cy) * (u - cx);
    if ((c0 >= 0 && c1 >= 0 && c2 >= 0) || (c0 <= 0 && c1 <= 0 && c2 <= 0)) {
        return -d;
    }
    return d;
}

static void gfx_render_icon_symbol(int icon_id, int u, int v, int aa, int min_hw, uint32_t *col) {
    int sw;
    switch (icon_id) {
    case GFX_ICON_MYOS: {
        sw = gfx_imax(52, min_hw);
        /* Geometric stylized 'M' */
        int d = gfx_sd_segment(u, v, 272, 700, 320, 316);
        d = gfx_imin(d, gfx_sd_segment(u, v, 752, 700, 704, 316));
        d = gfx_imin(d, gfx_sd_segment(u, v, 320, 316, 512, 548));
        d = gfx_imin(d, gfx_sd_segment(u, v, 704, 316, 512, 548));
        d -= sw;
        int ds = gfx_sd_segment(u, v - 26, 272, 700, 320, 316);
        ds = gfx_imin(ds, gfx_sd_segment(u, v - 26, 752, 700, 704, 316));
        ds = gfx_imin(ds, gfx_sd_segment(u, v - 26, 320, 316, 512, 548));
        ds = gfx_imin(ds, gfx_sd_segment(u, v - 26, 704, 316, 512, 548));
        ds -= sw;
        gfx_icon_layer(col, ds, aa + 8, 0x0F172Au, 90);
        gfx_icon_layer(col, d, aa, 0xFFFFFFu, 255);
        /* Crisp cyan diamond spark at top center */
        int dd = ((gfx_iabs(u - 512) + gfx_iabs(v - 308)) * 7) / 10 - gfx_imax(44, min_hw);
        gfx_icon_layer(col, dd, aa, 0x7DD3FCu, 255);
        break;
    }
    case GFX_ICON_BROWSER: {
        sw = gfx_imax(26, min_hw);
        int sw2 = gfx_imax(20, (min_hw * 4) / 5);
        int d_globe = gfx_sd_circle(u, v, 512, 504, 286);
        gfx_icon_layer(col, d_globe, aa, 0x38BDF8u, 72);
        /* Outer globe ring */
        int d_out = gfx_iabs(d_globe) - sw;
        /* Vertical meridian ellipse (x scaled by 2) */
        int mdx = (u - 512) * 2;
        int mdy = v - 504;
        int d_mer = (gfx_iabs((int)gfx_isqrt32((uint32_t)(mdx * mdx + mdy * mdy)) - 286) * 3) / 4 - sw2;
        /* Equator line + upper/lower curved latitudes clipped to globe */
        int d_eq = gfx_imax(gfx_sd_segment(u, v, 226, 504, 798, 504) - sw2, d_globe);
        int d_lat1 = gfx_imax(gfx_sd_ring(u, v, 512, 132, 294, sw2), d_globe);
        int d_lat2 = gfx_imax(gfx_sd_ring(u, v, 512, 876, 294, sw2), d_globe);
        int d_wire = gfx_imin(d_out, gfx_imin(d_mer, gfx_imin(d_eq, gfx_imin(d_lat1, d_lat2))));
        gfx_icon_layer(col, d_wire, aa, 0xFFFFFFu, 248);
        break;
    }
    case GFX_ICON_FILES: {
        int d_back = gfx_imin(gfx_sd_round_rect(u, v, 512, 468, 296, 172, 50),
                              gfx_sd_round_rect(u, v, 344, 308, 128, 60, 36));
        gfx_icon_layer(col, d_back, aa, 0xBFDBFEu, 255);
        int d_front = gfx_sd_round_rect(u, v, 512, 560, 306, 178, 52);
        gfx_icon_layer(col, d_front + 2, aa + 10, 0x1E3A8Au, 95);
        uint32_t fcol = gfx_lerp_rgb(0xFFFFFFu, 0xDBEAFEu, gfx_iclamp(((v - 382) * 255) / 356, 0, 255));
        gfx_icon_layer(col, d_front, aa, fcol, 255);
        int d_lip = gfx_sd_segment(u, v, 296, 444, 728, 444) - gfx_imax(14, min_hw / 2);
        gfx_icon_layer(col, gfx_imax(d_lip, d_front), aa, 0x93C5FDu, 150);
        break;
    }
    case GFX_ICON_TERMINAL: {
        sw = gfx_imax(20, (min_hw * 3) / 4);
        int d_frame = gfx_sd_round_rect_stroke(u, v, 512, 504, 332, 266, 62, sw);
        gfx_icon_layer(col, d_frame, aa, 0x475569u, 190);
        int swc = gfx_imax(38, min_hw);
        /* Emerald '>' prompt chevron */
        int d_ch = gfx_imin(gfx_sd_segment(u, v, 286, 388, 434, 504),
                            gfx_sd_segment(u, v, 434, 504, 286, 620)) - swc;
        gfx_icon_layer(col, d_ch, aa, 0x34D399u, 255);
        /* Crisp white '_' cursor */
        int d_cur = gfx_sd_segment(u, v, 516, 616, 708, 616) - gfx_imax(34, min_hw);
        gfx_icon_layer(col, d_cur, aa, 0xF8FAFCu, 255);
        break;
    }
    case GFX_ICON_SETTINGS: {
        int dx = u - 512;
        int dy = v - 504;
        /* Exact 45-degree integer rotation (181/256 ≈ 0.70703) */
        int ru = (dx * 181 + dy * 181) >> 8;
        int rv = (-dx * 181 + dy * 181) >> 8;
        int d_gear = gfx_sd_circle(u, v, 512, 504, 224);
        d_gear = gfx_imin(d_gear, gfx_sd_round_rect(u, v, 512, 504, 304, 64, 30));
        d_gear = gfx_imin(d_gear, gfx_sd_round_rect(u, v, 512, 504, 64, 304, 30));
        d_gear = gfx_imin(d_gear, gfx_sd_round_rect(ru, rv, 0, 0, 304, 64, 30));
        d_gear = gfx_imin(d_gear, gfx_sd_round_rect(ru, rv, 0, 0, 64, 304, 30));
        int d_hole = gfx_sd_circle(u, v, 512, 504, 108);
        int d_out = gfx_imax(d_gear, -d_hole);
        gfx_icon_layer(col, d_out + 18, aa + 10, 0x0F172Au, 90);
        uint32_t gcol = gfx_lerp_rgb(0xF8FAFCu, 0xCBD5E1u, gfx_iclamp(((v - 200) * 255) / 608, 0, 255));
        gfx_icon_layer(col, d_out, aa, gcol, 255);
        int d_rim = gfx_sd_ring(u, v, 512, 504, 108, gfx_imax(14, min_hw / 2));
        gfx_icon_layer(col, d_rim, aa, 0x475569u, 110);
        break;
    }
    case GFX_ICON_PACKAGES: {
        /* Isometric 3D cube centered at (512, 504) */
        int d_top = gfx_imin(gfx_sd_tri(u, v, 512, 212, 248, 360, 512, 508),
                             gfx_sd_tri(u, v, 512, 212, 512, 508, 776, 360));
        int d_lft = gfx_imin(gfx_sd_tri(u, v, 248, 360, 248, 648, 512, 796),
                             gfx_sd_tri(u, v, 248, 360, 512, 796, 512, 508));
        int d_rgt = gfx_imin(gfx_sd_tri(u, v, 776, 360, 512, 508, 512, 796),
                             gfx_sd_tri(u, v, 776, 360, 512, 796, 776, 648));
        gfx_icon_layer(col, d_top, aa, 0xFEF3C7u, 255);
        gfx_icon_layer(col, d_lft, aa, 0xFCD34Du, 255);
        gfx_icon_layer(col, d_rgt, aa, 0xD97706u, 255);
        /* Packing tape strip across top */
        int d_tape = gfx_imax(gfx_sd_segment(u, v, 380, 286, 644, 434) - gfx_imax(26, min_hw), d_top);
        gfx_icon_layer(col, d_tape, aa, 0xFFFFFFu, 175);
        /* Crisp inner seam lines */
        int sws = gfx_imax(12, min_hw / 2);
        int d_seam = gfx_imin(gfx_sd_segment(u, v, 512, 508, 248, 360),
                     gfx_imin(gfx_sd_segment(u, v, 512, 508, 776, 360),
                              gfx_sd_segment(u, v, 512, 508, 512, 796))) - sws;
        gfx_icon_layer(col, d_seam, aa, 0x92400Eu, 180);
        break;
    }
    case GFX_ICON_EDITOR: {
        int d_doc = gfx_sd_round_rect(u, v, 456, 504, 224, 288, 44);
        gfx_icon_layer(col, d_doc + 18, aa + 10, 0x2E1065u, 90);
        gfx_icon_layer(col, d_doc, aa, 0xF8FAFCu, 255);
        int lsw = gfx_imax(16, min_hw / 2);
        int d_lines = gfx_imin(gfx_sd_segment(u, v, 318, 356, 560, 356),
                      gfx_imin(gfx_sd_segment(u, v, 318, 456, 536, 456),
                               gfx_sd_segment(u, v, 318, 556, 474, 556))) - lsw;
        gfx_icon_layer(col, gfx_imax(d_lines, d_doc), aa, 0xCBD5E1u, 255);
        /* Diagonal pencil oriented at 45 deg, centered at (612, 532) */
        int dx = u - 612;
        int dy = v - 532;
        int pu = (dx * 181 - dy * 181) >> 8; /* along pencil shaft: - is tip, + is eraser */
        int pv = (dx * 181 + dy * 181) >> 8;
        int d_pen = gfx_sd_round_rect(pu, pv, 10, 0, 174, 48, 22);
        int d_tip = gfx_sd_tri(pu, pv, -160, -48, -160, 48, -252, 0);
        int d_all = gfx_imin(d_pen, d_tip);
        gfx_icon_layer(col, d_all + 20, aa + 8, 0x1E1B4Bu, 100);
        gfx_icon_layer(col, d_pen, aa, 0xFBBF24u, 255);
        gfx_icon_layer(col, gfx_imax(d_pen, -(pu - 104)), aa, 0xFB7185u, 255); /* eraser */
        gfx_icon_layer(col, gfx_imax(d_pen, gfx_iabs(pu - 96) - 18), aa, 0xE2E8F0u, 255); /* ferrule */
        gfx_icon_layer(col, d_tip, aa, 0xFDE68Au, 255); /* wood cone */
        gfx_icon_layer(col, gfx_imax(d_tip, pu + 206), aa, 0x1E293Bu, 255); /* graphite nib */
        break;
    }
    case GFX_ICON_SYSINFO: {
        int d_scr = gfx_sd_round_rect(u, v, 512, 504, 336, 256, 56);
        gfx_icon_layer(col, d_scr, aa, 0x064E3Bu, 170);
        int d_bd = gfx_sd_round_rect_stroke(u, v, 512, 504, 336, 256, 56, gfx_imax(16, (min_hw * 2) / 3));
        gfx_icon_layer(col, d_bd, aa, 0xA7F3D0u, 150);
        sw = gfx_imax(30, min_hw);
        int d_ecg = gfx_sd_segment(u, v, 218, 520, 344, 520);
        d_ecg = gfx_imin(d_ecg, gfx_sd_segment(u, v, 344, 520, 404, 344));
        d_ecg = gfx_imin(d_ecg, gfx_sd_segment(u, v, 404, 344, 480, 668));
        d_ecg = gfx_imin(d_ecg, gfx_sd_segment(u, v, 480, 668, 558, 412));
        d_ecg = gfx_imin(d_ecg, gfx_sd_segment(u, v, 558, 412, 616, 520));
        d_ecg = gfx_imin(d_ecg, gfx_sd_segment(u, v, 616, 520, 792, 520));
        d_ecg -= sw;
        gfx_icon_layer(col, d_ecg, aa, 0xFFFFFFu, 255);
        int d_dot = gfx_sd_circle(u, v, 792, 520, gfx_imax(40, min_hw));
        gfx_icon_layer(col, d_dot, aa, 0x6EE7B7u, 255);
        break;
    }
    case GFX_ICON_DISK: {
        int d_body = gfx_sd_round_rect(u, v, 512, 504, 282, 314, 58);
        gfx_icon_layer(col, d_body + 16, aa + 10, 0x0F172Au, 95);
        uint32_t bcol = gfx_lerp_rgb(0xE2E8F0u, 0x94A3B8u, gfx_iclamp(((v - 190) * 255) / 628, 0, 255));
        gfx_icon_layer(col, d_body, aa, bcol, 255);
        int d_plat = gfx_sd_circle(u, v, 512, 434, 152);
        gfx_icon_layer(col, d_plat, aa, 0xCBD5E1u, 255);
        gfx_icon_layer(col, gfx_iabs(d_plat) - gfx_imax(14, min_hw / 2), aa, 0x475569u, 150);
        gfx_icon_layer(col, gfx_sd_circle(u, v, 512, 434, 48), aa, 0x334155u, 255);
        gfx_icon_layer(col, gfx_sd_circle(u, v, 512, 434, 20), aa, 0xE2E8F0u, 255);
        /* Actuator arm */
        int d_arm = gfx_sd_segment(u, v, 366, 594, 476, 484) - gfx_imax(18, (min_hw * 2) / 3);
        gfx_icon_layer(col, d_arm, aa, 0x334155u, 255);
        /* Bottom slot + emerald LED */
        gfx_icon_layer(col, gfx_sd_round_rect(u, v, 478, 706, 174, 34, 17), aa, 0x1E293Bu, 255);
        gfx_icon_layer(col, gfx_sd_circle(u, v, 696, 706, gfx_imax(28, min_hw)), aa, 0x34D399u, 255);
        break;
    }
    case GFX_ICON_NOTES: {
        int d_pad = gfx_sd_round_rect(u, v, 512, 504, 276, 312, 48);
        gfx_icon_layer(col, d_pad + 16, aa + 10, 0x713F12u, 90);
        gfx_icon_layer(col, d_pad, aa, 0xFFFBEBu, 255);
        /* Header stripe clipped to card */
        gfx_icon_layer(col, gfx_imax(d_pad, v - 328), aa, 0xD97706u, 255);
        int lsw = gfx_imax(22, (min_hw * 4) / 5);
        int d_ln = gfx_imin(gfx_sd_segment(u, v, 326, 432, 698, 432),
                   gfx_imin(gfx_sd_segment(u, v, 326, 528, 698, 528),
                   gfx_imin(gfx_sd_segment(u, v, 326, 624, 698, 624),
                            gfx_sd_segment(u, v, 326, 720, 560, 720)))) - lsw;
        gfx_icon_layer(col, d_ln, aa, 0xCA8A04u, 200);
        break;
    }
    case GFX_ICON_CALCULATOR: {
        int d_body = gfx_sd_round_rect(u, v, 512, 504, 286, 332, 54);
        gfx_icon_layer(col, d_body, aa, 0x111827u, 255);
        int d_scr = gfx_sd_round_rect(u, v, 512, 316, 220, 82, 24);
        gfx_icon_layer(col, d_scr, aa, 0x1E293Bu, 255);
        gfx_icon_layer(col, gfx_sd_segment(u, v, 524, 316, 680, 316) - gfx_imax(20, (min_hw * 2) / 3), aa, 0x6EE7B7u, 240);
        /* 2x2 tactile buttons */
        int d_b1 = gfx_sd_round_rect(u, v, 396, 520, 96, 76, 28);
        int d_b2 = gfx_sd_round_rect(u, v, 628, 520, 96, 76, 28);
        int d_b3 = gfx_sd_round_rect(u, v, 396, 704, 96, 76, 28);
        int d_b4 = gfx_sd_round_rect(u, v, 628, 704, 96, 76, 28);
        gfx_icon_layer(col, d_b1, aa, 0x64748Bu, 255);
        gfx_icon_layer(col, d_b2, aa, 0x64748Bu, 255);
        gfx_icon_layer(col, d_b3, aa, 0x64748Bu, 255);
        gfx_icon_layer(col, d_b4, aa, 0xF97316u, 255);
        int gsw = gfx_imax(18, (min_hw * 3) / 4);
        /* '+' */
        int dg = gfx_imin(gfx_sd_segment(u, v, 356, 520, 436, 520),
                          gfx_sd_segment(u, v, 396, 480, 396, 560));
        /* '-' */
        dg = gfx_imin(dg, gfx_sd_segment(u, v, 588, 520, 668, 520));
        /* 'x' */
        dg = gfx_imin(dg, gfx_sd_segment(u, v, 362, 672, 430, 736));
        dg = gfx_imin(dg, gfx_sd_segment(u, v, 430, 672, 362, 736));
        /* '=' */
        dg = gfx_imin(dg, gfx_sd_segment(u, v, 590, 686, 666, 686));
        dg = gfx_imin(dg, gfx_sd_segment(u, v, 590, 722, 666, 722));
        gfx_icon_layer(col, dg - gsw, aa, 0xFFFFFFu, 255);
        break;
    }
    case GFX_ICON_CALENDAR: {
        /* Red header band fills top of squircle */
        uint32_t hcol = gfx_lerp_rgb(0xEF4444u, 0xDC2626u, gfx_iclamp(((v - 68) * 255) / 264, 0, 255));
        gfx_icon_layer(col, v - 332, aa, hcol, 255);
        /* Binding pegs */
        int d_p1 = gfx_sd_round_rect(u, v, 326, 206, 32, 62, 24);
        int d_p2 = gfx_sd_round_rect(u, v, 698, 206, 32, 62, 24);
        gfx_icon_layer(col, gfx_imin(d_p1, d_p2), aa, 0xFFFFFFu, 245);
        /* 3x2 day squares */
        static const int16_t gx[3] = { 304, 512, 720 };
        static const int16_t gy[2] = { 512, 708 };
        for (int r = 0; r < 2; r++) {
            for (int c = 0; c < 3; c++) {
                int d_sq = gfx_sd_round_rect(u, v, gx[c], gy[r], 68, 62, 22);
                uint32_t scol = (r == 0 && c == 1) ? 0xEF4444u : 0x94A3B8u;
                gfx_icon_layer(col, d_sq, aa, scol, 255);
            }
        }
        break;
    }
    case GFX_ICON_MUSIC: {
        sw = gfx_imax(30, min_hw);
        int d_n1 = gfx_sd_circle(u, v, 356, 682, 88);
        int d_n2 = gfx_sd_circle(u, v, 650, 624, 88);
        int d_s1 = gfx_sd_segment(u, v, 422, 668, 422, 300) - sw;
        int d_s2 = gfx_sd_segment(u, v, 716, 610, 716, 242) - sw;
        int d_b1 = gfx_sd_segment(u, v, 422, 300, 716, 242) - gfx_imax(48, (min_hw * 3) / 2);
        int d_b2 = gfx_sd_segment(u, v, 422, 412, 716, 354) - gfx_imax(26, min_hw);
        int d_all = gfx_imin(gfx_imin(d_n1, d_n2), gfx_imin(gfx_imin(d_s1, d_s2), gfx_imin(d_b1, d_b2)));
        gfx_icon_layer(col, d_all + 20, aa + 8, 0x500724u, 90);
        gfx_icon_layer(col, d_all, aa, 0xFFFFFFu, 255);
        break;
    }
    case GFX_ICON_IMAGES: {
        int d_card = gfx_sd_round_rect(u, v, 512, 504, 326, 274, 48);
        gfx_icon_layer(col, d_card + 16, aa + 10, 0x042F2Eu, 90);
        gfx_icon_layer(col, d_card, aa, 0xF8FAFCu, 255);
        int d_pic = gfx_sd_round_rect(u, v, 512, 504, 274, 222, 24);
        uint32_t sky = gfx_lerp_rgb(0x38BDF8u, 0x0284C7u, gfx_iclamp(((v - 282) * 255) / 444, 0, 255));
        gfx_icon_layer(col, d_pic, aa, sky, 255);
        /* Sun */
        gfx_icon_layer(col, gfx_imax(gfx_sd_circle(u, v, 360, 404, 52), d_pic), aa, 0xFDE047u, 255);
        /* Back & front mountains clipped inside photo frame */
        int d_m2 = gfx_imax(gfx_sd_tri(u, v, 444, 738, 650, 404, 834, 738), d_pic);
        int d_m1 = gfx_imax(gfx_sd_tri(u, v, 210, 738, 412, 468, 636, 738), d_pic);
        gfx_icon_layer(col, d_m2, aa, 0x0F766Eu, 255);
        gfx_icon_layer(col, d_m1, aa, 0x2DD4BFu, 255);
        break;
    }
    case GFX_ICON_HELP: {
        sw = gfx_imax(46, min_hw);
        /* Top loop arc (open on bottom-left) */
        int d_arc = gfx_sd_ring(u, v, 512, 372, 126, sw);
        if (u < 504 && v > 392) {
            d_arc = 1000;
        }
        d_arc = gfx_imin(d_arc, gfx_sd_circle(u, v, 386, 372, sw));
        int d_neck = gfx_imin(gfx_sd_segment(u, v, 602, 462, 512, 536),
                              gfx_sd_segment(u, v, 512, 536, 512, 594)) - sw;
        int d_dot = gfx_sd_circle(u, v, 512, 728, gfx_imax(52, min_hw));
        int d_all = gfx_imin(d_arc, gfx_imin(d_neck, d_dot));
        gfx_icon_layer(col, d_all + 18, aa + 8, 0x0C4A6Eu, 85);
        gfx_icon_layer(col, d_all, aa, 0xFFFFFFu, 255);
        break;
    }
    case GFX_ICON_ABOUT: {
        sw = gfx_imax(26, min_hw);
        int d_ring = gfx_sd_ring(u, v, 512, 504, 304, sw);
        int d_dot = gfx_sd_circle(u, v, 512, 336, gfx_imax(50, min_hw));
        int d_bar = gfx_sd_segment(u, v, 512, 468, 512, 686) - gfx_imax(48, min_hw);
        int d_all = gfx_imin(d_ring, gfx_imin(d_dot, d_bar));
        gfx_icon_layer(col, d_all + 16, aa + 8, 0x1E1B4Bu, 85);
        gfx_icon_layer(col, d_all, aa, 0xFFFFFFu, 255);
        break;
    }
    case GFX_ICON_TRASH: {
        sw = gfx_imax(28, min_hw);
        int d_hdl = gfx_sd_round_rect_stroke(u, v, 512, 276, 86, 54, 24, gfx_imax(22, (min_hw * 4) / 5));
        if (v > 316) d_hdl = 1000;
        int d_lid = gfx_sd_segment(u, v, 276, 326, 748, 326) - gfx_imax(30, min_hw);
        int d_bin = gfx_sd_segment(u, v, 326, 404, 368, 726);
        d_bin = gfx_imin(d_bin, gfx_sd_segment(u, v, 698, 404, 656, 726));
        d_bin = gfx_imin(d_bin, gfx_sd_segment(u, v, 368, 726, 656, 726));
        d_bin -= sw;
        int d_slat = gfx_imin(gfx_sd_segment(u, v, 456, 446, 466, 656),
                              gfx_sd_segment(u, v, 568, 446, 558, 656)) - gfx_imax(20, (min_hw * 3) / 4);
        int d_all = gfx_imin(gfx_imin(d_hdl, d_lid), gfx_imin(d_bin, d_slat));
        gfx_icon_layer(col, d_all, aa, 0xF4F4F5u, 255);
        break;
    }
    case GFX_ICON_POWER: {
        sw = gfx_imax(44, min_hw);
        int d_ring = gfx_sd_ring(u, v, 512, 544, 248, sw);
        /* Clean ±28 deg top cutout with rounded end caps at (396, 325) & (628, 325) */
        if (v < 544 && gfx_iabs(u - 512) * 100 < (544 - v) * 53) {
            d_ring = 1000;
        }
        d_ring = gfx_imin(d_ring, gfx_sd_circle(u, v, 396, 325, sw));
        d_ring = gfx_imin(d_ring, gfx_sd_circle(u, v, 628, 325, sw));
        int d_stem = gfx_sd_segment(u, v, 512, 224, 512, 496) - sw;
        int d_all = gfx_imin(d_ring, d_stem);
        gfx_icon_layer(col, d_all + 18, aa + 8, 0x450A0Au, 90);
        gfx_icon_layer(col, d_all, aa, 0xFFFFFFu, 255);
        break;
    }
    case GFX_ICON_SCREENSHOT: {
        sw = gfx_imax(24, (min_hw * 4) / 5);
        /* Four crisp L-shaped viewfinder corner brackets */
        int d_vf = gfx_sd_round_rect_stroke(u, v, 512, 504, 296, 286, 48, sw);
        if (gfx_iabs(u - 512) <= 136 || gfx_iabs(v - 504) <= 126) {
            d_vf = 1000;
        }
        gfx_icon_layer(col, d_vf, aa, 0xE0F2FEu, 245);
        /* Central camera body + top viewfinder hump */
        int d_cam = gfx_imin(gfx_sd_round_rect(u, v, 512, 518, 178, 118, 36),
                             gfx_sd_round_rect(u, v, 512, 408, 66, 34, 18));
        gfx_icon_layer(col, d_cam, aa, 0xFFFFFFu, 255);
        gfx_icon_layer(col, gfx_sd_circle(u, v, 512, 522, 72), aa, 0x0E7490u, 255);
        gfx_icon_layer(col, gfx_sd_circle(u, v, 512, 522, 46), aa, 0x38BDF8u, 255);
        gfx_icon_layer(col, gfx_sd_circle(u, v, 496, 506, gfx_imax(16, min_hw / 2)), aa, 0xFFFFFFu, 220);
        break;
    }
    default:
        break;
    }
}

void gfx_draw_app_icon(uint32_t *fb, int stride, int fb_w, int fb_h,
                       int x, int y, int size, int icon_id) {
    if (!fb || stride <= 0 || fb_w <= 0 || fb_h <= 0 || size <= 0) return;
    if (icon_id < 0 || icon_id >= GFX_ICON_COUNT) icon_id = GFX_ICON_MYOS;
    if (icon_id == GFX_ICON_MYOS) {
        myos_logo_draw_scaled(fb, stride, fb_w, fb_h, x, y, size);
        return;
    }

    int x0 = gfx_imax(x, 0);
    int y0 = gfx_imax(y, 0);
    int x1 = gfx_imin(x + size, fb_w);
    int y1 = gfx_imin(y + size, fb_h);
    if (x0 >= x1 || y0 >= y1) return;

    const gfx_icon_pal_t *pal = &g_icon_pals[icon_id];
    int px_u = (1024 + size - 1) / size;
    int aa = gfx_imax(8, 560 / size);
    /* Ensure thin vector strokes remain crisp (>= ~1px) at 16px */
    int min_hw = (512 + size - 1) / size;
    int rim_w = gfx_imax(14, px_u);
    int shd_aa = aa * 2 + 24;

    for (int py = y0; py < y1; py++) {
        int v = ((py - y) * 2 + 1) * 512 / size;
        uint32_t *row = fb + py * stride;
        for (int px = x0; px < x1; px++) {
            int u = ((px - x) * 2 + 1) * 512 / size;

            int d_base = gfx_sd_round_rect(u, v, 512, 504, 440, 436, 210);
            int d_shd = gfx_sd_round_rect(u, v, 512, 528, 440, 436, 210);
            if (d_base >= aa && d_shd >= shd_aa) continue;

            uint32_t dst = row[px];
            /* Soft bottom ambient drop shadow inside tile box */
            if (d_base > -aa && d_shd < shd_aa) {
                int shd_a = (gfx_sdf_cov(d_shd, shd_aa) * 84) / 255;
                dst = gfx_blend_rgb(dst, 0x000000u, shd_a);
            }

            if (d_base < aa) {
                /* Vertical linear gradient */
                int gt = gfx_iclamp(((v - 68) * 255) / 872, 0, 255);
                uint32_t col = gfx_lerp_rgb(pal->top, pal->bot, gt);

                /* Subtle top-left radial sheen */
                int hdx = u - 356;
                int hdy = v - 220;
                int hd = (int)gfx_isqrt32((uint32_t)(hdx * hdx + hdy * hdy));
                if (hd < 460) {
                    col = gfx_blend_rgb(col, 0xFFFFFFu, ((460 - hd) * 32) / 460);
                }

                /* Foreground vector symbol */
                gfx_render_icon_symbol(icon_id, u, v, aa, min_hw, &col);

                /* Crisp 1px inner highlight rim */
                if (d_base > -rim_w - aa) {
                    int d_rim = gfx_iabs(d_base + rim_w / 2) - rim_w / 2;
                    int ra = gfx_sdf_cov(d_rim, aa);
                    if (icon_id == GFX_ICON_CALENDAR) {
                        int ba = (gt < 120) ? (ra * 65) / 255 : (ra * 55) / 255;
                        col = gfx_blend_rgb(col, (gt < 120) ? 0xFFFFFFu : 0x64748Bu, ba);
                    } else if (gt < 170) {
                        int top_bias = 104 - (gt * 68) / 255;
                        col = gfx_blend_rgb(col, 0xFFFFFFu, (ra * top_bias) / 255);
                    } else {
                        col = gfx_blend_rgb(col, 0x000000u, (ra * 44) / 255);
                    }
                }

                int base_a = gfx_sdf_cov(d_base, aa);
                dst = gfx_blend_rgb(dst, col, base_a);
            }

            row[px] = dst;
        }
    }
}
