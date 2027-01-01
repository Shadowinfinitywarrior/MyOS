/*
 * Bare CPU-Optimized C GUI Engine
 * Window management, drawing primitives, surfaces, and input dispatch,
 * accelerated with x86-64 SSE2 intrinsics.
 */

#include "../include/c_gui.h"
#include "surface.h"
#include "blit.h"
#include "rect.h"
#include "text.h"
#include "wm.h"
#include "../kernel/heap.h"
#include "../lib/string.h"
#include "../drivers/framebuffer.h"
#include "../include/emmintrin.h"

#define C_GUI_MAX_WINDOWS 16
#define C_GUI_MAX_SURFACES 32

/* ---- Global Framebuffer & State ------------------------------------------ */
static uint32_t *g_fb = NULL;
static uint32_t  g_fb_width = 0;
static uint32_t  g_fb_height = 0;
static uint32_t  g_fb_pitch = 0;

static window_t     g_windows[C_GUI_MAX_WINDOWS];
static int          g_window_count = 0;
static window_id_t  g_next_window_id = 1;

static surface_t   *g_surfaces[C_GUI_MAX_SURFACES];

static int32_t  g_mouse_x = 0;
static int32_t  g_mouse_y = 0;
static uint8_t  g_key_pressed[32]; /* 256-bit bitmask for scancodes */

/* ---- Helper: Clipping ---------------------------------------------------- */
static inline void get_target_buffer(void *surface, uint32_t **out_pixels,
                                     int32_t *out_w, int32_t *out_h, int32_t *out_pitch) {
    if (surface) {
        surface_t *s = (surface_t *)surface;
        *out_pixels = s->pixels;
        *out_w = s->w;
        *out_h = s->h;
        *out_pitch = s->pitch;
    } else {
        *out_pixels = g_fb ? g_fb : fb_get_backbuffer();
        *out_w = (int32_t)g_fb_width;
        *out_h = (int32_t)g_fb_height;
        *out_pitch = (int32_t)g_fb_pitch;
    }
}

/* ---- Helper: single-pixel blending -------------------------------------- */

/* Blend one channel of src over dst with alpha in 0..255 (same straight-alpha
 * math the theme renderer uses, so primitives match ui_* visually). */
static inline uint32_t blend_chan(uint32_t s, uint32_t d, uint32_t a) {
    return (s * a + d * (255 - a)) / 255;
}

static inline uint32_t blend_over(uint32_t color, uint32_t dst, uint32_t alpha) {
    if (alpha >= 255) return color;
    if (alpha == 0)   return dst;
    return (blend_chan((color >> 16) & 0xFF, (dst >> 16) & 0xFF, alpha) << 16) |
           (blend_chan((color >> 8) & 0xFF, (dst >> 8) & 0xFF, alpha) << 8) |
           blend_chan(color & 0xFF, dst & 0xFF, alpha);
}

/* Pointer to one target pixel, or NULL when outside the buffer. */
static inline uint32_t *target_px(uint32_t *pixels, int32_t pitch, int32_t x,
                                  int32_t y, int32_t w, int32_t h) {
    if (x < 0 || y < 0 || x >= w || y >= h) return NULL;
    return (uint32_t *)((uint8_t *)pixels + (size_t)y * pitch) + x;
}

/* Integer square root (Newton iteration), for filled-ellipse half widths. */
static int32_t isqrt_i64(int64_t v) {
    if (v <= 0) return 0;
    int64_t x = v, y = (x + 1) / 2;
    while (y < x) { x = y; y = (x + v / x) / 2; }
    return (int32_t)x;
}

/* ---- Core Initialization ------------------------------------------------- */
int c_gui_init(uint32_t width, uint32_t height) {
    g_fb_width = width;
    g_fb_height = height;
    g_fb_pitch = width * 4;
    g_fb = fb_get_backbuffer();

    memset(g_windows, 0, sizeof(g_windows));
    g_window_count = 0;
    g_next_window_id = 1;
    memset(g_surfaces, 0, sizeof(g_surfaces));
    memset(g_key_pressed, 0, sizeof(g_key_pressed));
    return 0;
}

void c_gui_set_framebuffer(uint32_t *fb, uint32_t width, uint32_t height, uint32_t pitch) {
    g_fb = fb;
    g_fb_width = width;
    g_fb_height = height;
    g_fb_pitch = pitch;
}

void c_gui_get_fb_info(int32_t *width, int32_t *height, int32_t *pitch) {
    if (width)  *width = (int32_t)g_fb_width;
    if (height) *height = (int32_t)g_fb_height;
    if (pitch)  *pitch = (int32_t)g_fb_pitch;
}

/* ---- Window Management --------------------------------------------------- */

/* The client area is what's left of the frame after the 1px border and the
 * 24px title bar: the space apps may draw into. A minimized window keeps no
 * client area at all; a maximized frame already covers the screen, so the
 * same inset hands the app the full work area. */
static void window_client_rect(const rect_t *frame, uint32_t flags, rect_t *out) {
    if (!out) return;
    if (flags & WF_MINIMIZED) {
        *out = rect_make(frame->x + 1, frame->y + 24, 1, 1);
        return;
    }
    int32_t w = (frame->w > 2) ? (frame->w - 2) : 1;
    int32_t h = (frame->h > 25) ? (frame->h - 25) : 1;
    *out = rect_make(frame->x + 1, frame->y + 24, w, h);
}

/* Clamp a frame so it lies fully inside the render target. Only applied once
 * the engine knows the framebuffer size (before c_gui_init it does not). */
static void clamp_frame_to_fb(rect_t *r) {
    if (g_fb_width == 0 || g_fb_height == 0) return;
    if (r->w > (int32_t)g_fb_width)  r->w = (int32_t)g_fb_width;
    if (r->h > (int32_t)g_fb_height) r->h = (int32_t)g_fb_height;
    if (r->x < 0) r->x = 0;
    if (r->y < 0) r->y = 0;
    if (r->x > (int32_t)g_fb_width  - r->w) r->x = (int32_t)g_fb_width  - r->w;
    if (r->y > (int32_t)g_fb_height - r->h) r->y = (int32_t)g_fb_height - r->h;
}

window_id_t c_gui_create_window(const char *title, int32_t x, int32_t y, int32_t w, int32_t h) {
    if (g_window_count >= C_GUI_MAX_WINDOWS) return 0;
    if (w <= 0 || h <= 0) return 0;

    int idx = g_window_count++;
    window_t *win = &g_windows[idx];
    memset(win, 0, sizeof(window_t));

    win->id = g_next_window_id++;
    if (title) {
        strncpy((char *)win->title, title, sizeof(win->title) - 1);
    } else {
        strncpy((char *)win->title, "Untitled", sizeof(win->title) - 1);
    }

    win->frame = rect_make(x, y, w, h);
    clamp_frame_to_fb(&win->frame);
    window_client_rect(&win->frame, win->flags, &win->client);
    win->flags = 0;
    win->visible = 1;
    win->focused = 1;

    /* Defocus any other window */
    for (int i = 0; i < g_window_count - 1; i++) {
        g_windows[i].focused = 0;
    }

    /* The frame is fresh: whatever is under it must be repainted. */
    fb_add_damage(win->frame.x, win->frame.y, win->frame.w, win->frame.h);
    return win->id;
}

void c_gui_destroy_window(window_id_t id) {
    int idx = -1;
    for (int i = 0; i < g_window_count; i++) {
        if (g_windows[i].id == id) {
            idx = i;
            break;
        }
    }
    if (idx < 0) return;

    for (int i = idx; i < g_window_count - 1; i++) {
        g_windows[i] = g_windows[i + 1];
    }
    g_window_count--;
    memset(&g_windows[g_window_count], 0, sizeof(window_t));
}

void c_gui_invalidate_window(window_id_t id, int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)id;
    if (w > 0 && h > 0) {
        fb_add_damage(x, y, w, h);
    } else {
        fb_add_damage(0, 0, g_fb_width, g_fb_height);
    }
}

int c_gui_window_count(void) {
    return g_window_count;
}

window_t *c_gui_get_window(int32_t index) {
    if (index < 0 || index >= g_window_count) return NULL;
    return &g_windows[index];
}

int c_gui_focus_window(window_id_t id) {
    int found = -1;
    for (int i = 0; i < g_window_count; i++) {
        if (g_windows[i].id == id) {
            found = i;
            break;
        }
    }
    if (found < 0) return 0;

    rect_t prev = rect_make(0, 0, 0, 0);
    for (int i = 0; i < g_window_count; i++) {
        if (g_windows[i].focused && i != found) prev = g_windows[i].frame;
        g_windows[i].focused = (i == found);
    }

    /* Raise: the window at the back of the array paints last (topmost), the
     * same z-order convention the compositor's window array uses. */
    if (found != g_window_count - 1) {
        window_t w = g_windows[found];
        for (int i = found; i < g_window_count - 1; i++) {
            g_windows[i] = g_windows[i + 1];
        }
        g_windows[g_window_count - 1] = w;
    }

    const window_t *win = &g_windows[g_window_count - 1];
    fb_add_damage(win->frame.x, win->frame.y, win->frame.w, win->frame.h);
    /* The window it covered also changed chrome and may now show through. */
    if (prev.w > 0 && prev.h > 0) {
        fb_add_damage(prev.x, prev.y, prev.w, prev.h);
    }
    return 1;
}

int c_gui_set_focus(window_id_t id) {
    return c_gui_focus_window(id);
}

int c_gui_set_window_title(window_id_t id, const char *title) {
    for (int i = 0; i < g_window_count; i++) {
        if (g_windows[i].id == id) {
            memset(g_windows[i].title, 0, sizeof(g_windows[i].title));
            if (title) {
                strncpy((char *)g_windows[i].title, title, sizeof(g_windows[i].title) - 1);
            }
            return 1;
        }
    }
    return 0;
}

int c_gui_get_window_rect(window_id_t id, rect_t *rect) {
    if (!rect) return 0;
    for (int i = 0; i < g_window_count; i++) {
        if (g_windows[i].id == id) {
            *rect = g_windows[i].frame;
            return 1;
        }
    }
    return 0;
}

int c_gui_set_window_rect(window_id_t id, const rect_t *rect) {
    if (!rect) return 0;
    for (int i = 0; i < g_window_count; i++) {
        if (g_windows[i].id != id) continue;

        rect_t frame = *rect;
        /* Enforce the smallest interactive window size (matches the WM's
         * WM_MIN_W/WM_MIN_H) and keep the frame on-screen. */
        if (frame.w < WM_MIN_W) frame.w = WM_MIN_W;
        if (frame.h < WM_MIN_H) frame.h = WM_MIN_H;
        clamp_frame_to_fb(&frame);

        rect_t old = g_windows[i].frame;
        g_windows[i].frame = frame;
        window_client_rect(&g_windows[i].frame, g_windows[i].flags, &g_windows[i].client);

        /* Repair the old position and mark the new one. */
        fb_add_damage(old.x, old.y, old.w, old.h);
        fb_add_damage(frame.x, frame.y, frame.w, frame.h);
        return 1;
    }
    return 0;
}

int c_gui_render_frame(void) {
    /* The whole frame was already drawn into the cached back buffer by the
     * caller: push only the rectangles the damage system recorded. Without a
     * back buffer (direct-to-LFB boot) there is nothing to source from, so
     * fall back to pushing the whole screen. */
    uint32_t *bb = fb_get_backbuffer();
    if (!bb) {
        fb_flush_all();
        return 0;
    }
    if (fb_has_damage()) {
        fb_flush();
    }
    return 0;
}

/* ---- Bare CPU Optimized SIMD 2D Drawing Primitives ------------------------ */

void c_gui_fill_rect(void *surface, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
    if (w <= 0 || h <= 0) return;

    uint32_t *pixels;
    int32_t target_w, target_h, pitch;
    get_target_buffer(surface, &pixels, &target_w, &target_h, &pitch);
    if (!pixels || target_w <= 0 || target_h <= 0 || pitch <= 0) return;

    int32_t x0 = (x < 0) ? 0 : x;
    int32_t y0 = (y < 0) ? 0 : y;
    int32_t x1 = (x + w > target_w) ? target_w : (x + w);
    int32_t y1 = (y + h > target_h) ? target_h : (y + h);
    if (x0 >= x1 || y0 >= y1) return;

    uint32_t alpha = (color >> 24) & 0xFF;
    if (alpha == 0) return;   /* fully translucent fill: nothing to composite */

    int32_t fill_w = x1 - x0;
    uint8_t *base = (uint8_t *)pixels;

#if defined(__x86_64__)
    if (alpha >= 0xFF) {
        __m128i val128 = _mm_set1_epi32((int)color);
        for (int32_t r = y0; r < y1; r++) {
            uint32_t *row = (uint32_t *)(base + (size_t)r * pitch) + x0;
            int32_t c = 0;
            for (; c + 4 <= fill_w; c += 4) {
                _mm_storeu_si128((__m128i *)(row + c), val128);
            }
            for (; c < fill_w; c++) {
                row[c] = color;
            }
        }
        return;
    }
#endif
    /* Translucent color: blend over what is already there. */
    for (int32_t r = y0; r < y1; r++) {
        uint32_t *row = (uint32_t *)(base + (size_t)r * pitch) + x0;
        for (int32_t c = 0; c < fill_w; c++) {
            row[c] = blend_over(color, row[c], alpha);
        }
    }
}

void c_gui_draw_rect(void *surface, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color, int32_t width) {
    if (w <= 0 || h <= 0 || width <= 0) return;
    if (width * 2 >= w || width * 2 >= h) {
        c_gui_fill_rect(surface, x, y, w, h, color);
        return;
    }
    /* Top, Bottom, Left, Right */
    c_gui_fill_rect(surface, x, y, w, width, color);
    c_gui_fill_rect(surface, x, y + h - width, w, width, color);
    c_gui_fill_rect(surface, x, y + width, width, h - (width * 2), color);
    c_gui_fill_rect(surface, x + w - width, y + width, width, h - (width * 2), color);
}

void c_gui_draw_line(void *surface, int32_t x1, int32_t y1, int32_t x2, int32_t y2, uint32_t color, int32_t width) {
    if (width <= 0) return;

    uint32_t *pixels;
    int32_t target_w, target_h, pitch;
    get_target_buffer(surface, &pixels, &target_w, &target_h, &pitch);
    if (!pixels) return;

    int32_t dx = (x2 >= x1) ? (x2 - x1) : (x1 - x2);
    int32_t dy = (y2 >= y1) ? (y2 - y1) : (y1 - y2);
    int32_t sx = (x1 < x2) ? 1 : -1;
    int32_t sy = (y1 < y2) ? 1 : -1;
    int32_t err = dx - dy;

    int32_t x = x1;
    int32_t y = y1;
    int32_t hw = width / 2;

    while (1) {
        if (width <= 1) {
            if (x >= 0 && x < target_w && y >= 0 && y < target_h) {
                *(uint32_t *)((uint8_t *)pixels + (size_t)y * pitch + (size_t)x * 4) = color;
            }
        } else {
            c_gui_fill_rect(surface, x - hw, y - hw, width, width, color);
        }

        if (x == x2 && y == y2) break;
        int32_t e2 = 2 * err;
        if (e2 > -dy) {
            err -= dy;
            x += sx;
        }
        if (e2 < dx) {
            err += dx;
            y += sy;
        }
    }
}

void c_gui_draw_ellipse(void *surface, int32_t cx, int32_t cy, int32_t rx, int32_t ry, uint32_t color, int32_t width) {
    if (rx <= 0 || ry <= 0) return;
    (void)width;

    uint32_t *pixels;
    int32_t target_w, target_h, pitch;
    get_target_buffer(surface, &pixels, &target_w, &target_h, &pitch);
    if (!pixels) return;

    /* Integer midpoint ellipse algorithm */
    int64_t rx2 = (int64_t)rx * rx;
    int64_t ry2 = (int64_t)ry * ry;
    int64_t two_rx2 = 2 * rx2;
    int64_t two_ry2 = 2 * ry2;

    /* Region 1 */
    int64_t x = 0;
    int64_t y = ry;
    int64_t px = 0;
    int64_t py = two_rx2 * y;
    int64_t p = (int64_t)(ry2 - (rx2 * ry) + (0.25 * rx2 + 0.5));

    while (px < py) {
        int pts[4][2] = {
            { (int)(cx + x), (int)(cy + y) },
            { (int)(cx - x), (int)(cy + y) },
            { (int)(cx + x), (int)(cy - y) },
            { (int)(cx - x), (int)(cy - y) }
        };
        for (int i = 0; i < 4; i++) {
            if (pts[i][0] >= 0 && pts[i][0] < target_w && pts[i][1] >= 0 && pts[i][1] < target_h) {
                *(uint32_t *)((uint8_t *)pixels + (size_t)pts[i][1] * pitch + (size_t)pts[i][0] * 4) = color;
            }
        }
        x++;
        px += two_ry2;
        if (p < 0) {
            p += ry2 + px;
        } else {
            y--;
            py -= two_rx2;
            p += ry2 + px - py;
        }
    }

    /* Region 2 */
    p = (int64_t)(ry2 * (x * x + x) + rx2 * (y - 1) * (y - 1) - rx2 * ry2);
    while (y >= 0) {
        int pts[4][2] = {
            { (int)(cx + x), (int)(cy + y) },
            { (int)(cx - x), (int)(cy + y) },
            { (int)(cx + x), (int)(cy - y) },
            { (int)(cx - x), (int)(cy - y) }
        };
        for (int i = 0; i < 4; i++) {
            if (pts[i][0] >= 0 && pts[i][0] < target_w && pts[i][1] >= 0 && pts[i][1] < target_h) {
                *(uint32_t *)((uint8_t *)pixels + (size_t)pts[i][1] * pitch + (size_t)pts[i][0] * 4) = color;
            }
        }
        y--;
        py -= two_rx2;
        if (p > 0) {
            p += rx2 - py;
        } else {
            x++;
            px += two_ry2;
            p += rx2 - py + px;
        }
    }
}

void c_gui_fill_rounded_rect(void *surface, int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius, uint32_t color) {
    if (w <= 0 || h <= 0) return;
    if (radius <= 1) {
        c_gui_fill_rect(surface, x, y, w, h, color);
        return;
    }
    if (radius * 2 > w) radius = w / 2;
    if (radius * 2 > h) radius = h / 2;
    if (radius <= 1) {
        c_gui_fill_rect(surface, x, y, w, h, color);
        return;
    }

    /* Body and the four edge strips stay on the opaque fast path. */
    c_gui_fill_rect(surface, x, y + radius, w, h - radius * 2, color);
    c_gui_fill_rect(surface, x + radius, y, w - radius * 2, radius, color);
    c_gui_fill_rect(surface, x + radius, y + h - radius, w - radius * 2, radius, color);

    uint32_t *pixels;
    int32_t target_w, target_h, pitch;
    get_target_buffer(surface, &pixels, &target_w, &target_h, &pitch);
    if (!pixels) return;

    /* Corner boxes: 4x subpixel coverage, four taps per pixel, the same scheme
     * surface_rounded_fill and the theme renderer's AA helpers use. Only the
     * radius-by-radius corner squares differ from a plain rect. */
    int32_t r4 = radius * 4;
    int64_t r4_sq = (int64_t)r4 * r4;
    uint32_t base_alpha = (color >> 24) & 0xFF;
    for (int k = 0; k < 4; k++) {
        int32_t cx = (k & 1) ? (x + w - radius) : (x + radius);
        int32_t cy = (k & 2) ? (y + h - radius) : (y + radius);
        for (int32_t dy = 0; dy < radius; dy++) {
            int32_t py = (k & 2) ? (cy + dy) : (cy - 1 - dy);
            for (int32_t dx = 0; dx < radius; dx++) {
                int32_t px = (k & 1) ? (cx + dx) : (cx - 1 - dx);
                int32_t sx = dx * 4;
                int32_t sy = dy * 4;
                int cov = 0;
                if ((int64_t)(sx + 1) * (sx + 1) + (int64_t)(sy + 1) * (sy + 1) <= r4_sq) cov++;
                if ((int64_t)(sx + 3) * (sx + 3) + (int64_t)(sy + 1) * (sy + 1) <= r4_sq) cov++;
                if ((int64_t)(sx + 1) * (sx + 1) + (int64_t)(sy + 3) * (sy + 3) <= r4_sq) cov++;
                if ((int64_t)(sx + 3) * (sx + 3) + (int64_t)(sy + 3) * (sy + 3) <= r4_sq) cov++;
                if (cov == 0) continue;
                uint32_t *p = target_px(pixels, pitch, px, py, target_w, target_h);
                if (!p) continue;
                *p = blend_over(color, *p, (uint32_t)cov * base_alpha / 4);
            }
        }
    }
}

void c_gui_fill_gradient(void *surface, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t top, uint32_t bottom) {
    if (w <= 0 || h <= 0) return;

    uint32_t *pixels;
    int32_t target_w, target_h, pitch;
    get_target_buffer(surface, &pixels, &target_w, &target_h, &pitch);
    if (!pixels || target_w <= 0 || target_h <= 0 || pitch <= 0) return;

    rect_t r = rect_make(x, y, w, h);
    rect_t clip = rect_make(0, 0, target_w, target_h);
    rect_t vis;
    if (!rect_intersect(&r, &clip, &vis)) return;
    blit_vertical_gradient(pixels, pitch, &vis, top, bottom);
}

void c_gui_draw_ellipse_filled(void *surface, int32_t cx, int32_t cy, int32_t rx, int32_t ry, uint32_t color) {
    if (rx <= 0 || ry <= 0) return;

    /* Scanline fill: solve the ellipse equation for each row's half width
     * with an integer sqrt; clipping and alpha stay c_gui_fill_rect's job. */
    int64_t rx2 = (int64_t)rx * rx;
    int64_t ry2 = (int64_t)ry * ry;
    for (int32_t dy = -ry; dy <= ry; dy++) {
        int64_t dy2 = (int64_t)dy * dy;
        int32_t hw = isqrt_i64(rx2 * (ry2 - dy2) / ry2);
        int32_t fw = hw * 2;
        if (fw < 1) fw = 1;     /* keep the 1px tips at dy == +-ry */
        c_gui_fill_rect(surface, cx - hw, cy + dy, fw, 1, color);
    }
}

void c_gui_draw_text_on_surface(void *surface, int32_t x, int32_t y, const char *text, uint32_t color, int32_t font_size) {
    if (!text) return;
    const baked_font_t *font = (font_size > 0) ? font_ui_sized(font_size) : font_ui();
    if (!font) font = font_ui();

    if (surface) {
        text_draw((surface_t *)surface, font, x, y, text, color);
    } else {
        surface_t fb_surf;
        memset(&fb_surf, 0, sizeof(fb_surf));
        fb_surf.pixels = g_fb ? g_fb : fb_get_backbuffer();
        fb_surf.w = g_fb_width;
        fb_surf.h = g_fb_height;
        fb_surf.pitch = g_fb_pitch;
        text_draw(&fb_surf, font, x, y, text, color);
    }
}

void c_gui_test_clear(color_t color) {
    c_gui_fill_rect(NULL, 0, 0, g_fb_width, g_fb_height, color);
}

void c_gui_test_pattern(void) {
    if (g_fb_width == 0 || g_fb_height == 0) return;
    uint32_t colors[8] = {
        0xFF000000, 0xFFFF0000, 0xFF00FF00, 0xFF0000FF,
        0xFFFFFF00, 0xFFFF00FF, 0xFF00FFFF, 0xFFFFFFFF
    };
    int32_t bar_w = g_fb_width / 8;
    for (int i = 0; i < 8; i++) {
        c_gui_fill_rect(NULL, i * bar_w, 0, bar_w, g_fb_height, colors[i]);
    }
}

/* ---- Surface Management (for Go shell and userland) ---------------------- */

void *c_gui_create_surface(int32_t width, int32_t height) {
    if (width <= 0 || height <= 0) return NULL;
    surface_t *s = surface_create(width, height);
    if (!s) return NULL;

    for (int i = 0; i < C_GUI_MAX_SURFACES; i++) {
        if (!g_surfaces[i]) {
            g_surfaces[i] = s;
            break;
        }
    }
    return s;
}

int c_gui_blit_surface(void *surface, int32_t x, int32_t y) {
    if (!surface) return -1;
    surface_t *s = (surface_t *)surface;

    uint32_t *dst = g_fb ? g_fb : fb_get_backbuffer();
    if (!dst) return -1;

    int32_t dx = x;
    int32_t dy = y;
    int32_t sx = 0;
    int32_t sy = 0;
    int32_t w = s->w;
    int32_t h = s->h;

    /* Clip destination */
    if (dx < 0) {
        w += dx;
        sx -= dx;
        dx = 0;
    }
    if (dy < 0) {
        h += dy;
        sy -= dy;
        dy = 0;
    }
    if (dx + w > (int32_t)g_fb_width)  w = (int32_t)g_fb_width - dx;
    if (dy + h > (int32_t)g_fb_height) h = (int32_t)g_fb_height - dy;

    if (w <= 0 || h <= 0) return 0;

    blit_copy_offset(dst, g_fb_pitch, dx, dy, s->pixels, s->pitch, sx, sy, w, h);
    fb_add_damage(dx, dy, w, h);
    return 0;
}

void c_gui_destroy_surface(void *surface) {
    if (!surface) return;
    surface_t *s = (surface_t *)surface;
    for (int i = 0; i < C_GUI_MAX_SURFACES; i++) {
        if (g_surfaces[i] == s) {
            g_surfaces[i] = NULL;
            break;
        }
    }
    surface_destroy(s);
}

/* ---- Input Handling ------------------------------------------------------ */

void c_gui_push_key_event(uint8_t event_type, uint8_t scancode, uint8_t ascii, uint32_t modifiers) {
    (void)ascii; (void)modifiers;
    if (event_type == 1) { /* Down */
        g_key_pressed[scancode >> 3] |= (uint8_t)(1u << (scancode & 7));
    } else if (event_type == 2) { /* Up */
        g_key_pressed[scancode >> 3] &= (uint8_t)~(1u << (scancode & 7));
    }
}

void c_gui_push_mouse_event(uint8_t event_type, int32_t x, int32_t y, uint8_t button, int32_t delta) {
    (void)event_type; (void)button; (void)delta;
    g_mouse_x = x;
    g_mouse_y = y;
}

void c_gui_get_mouse_position(int32_t *x, int32_t *y) {
    if (x) *x = g_mouse_x;
    if (y) *y = g_mouse_y;
}

bool c_gui_is_key_pressed(uint8_t scancode) {
    return (g_key_pressed[scancode >> 3] & (1u << (scancode & 7))) != 0;
}

/* ---- Font API Wrappers --------------------------------------------------- */

void c_gui_init_fonts(
    const uint16_t *ui_gw, const uint16_t *ui_gh, const int8_t *ui_xo, const int8_t *ui_yo,
    const uint16_t *ui_xa, const uint32_t *ui_bo, const uint8_t *ui_bitmap, uint32_t ui_bitmap_size,
    const uint16_t *mono_gw, const uint16_t *mono_gh, const int8_t *mono_xo, const int8_t *mono_yo,
    const uint16_t *mono_xa, const uint32_t *mono_bo, const uint8_t *mono_bitmap, uint32_t mono_bitmap_size,
    const uint16_t *bold_gw, const uint16_t *bold_gh, const int8_t *bold_xo, const int8_t *bold_yo,
    const uint16_t *bold_xa, const uint32_t *bold_bo, const uint8_t *bold_bitmap, uint32_t bold_bitmap_size,
    const uint16_t *blocks_gw, const uint16_t *blocks_gh, const int8_t *blocks_xo, const int8_t *blocks_yo,
    const uint16_t *blocks_xa, const uint32_t *blocks_bo, const uint8_t *blocks_bitmap, uint32_t blocks_bitmap_size
) {
    /* Fonts in C are compiled in gui/fonts/font_ptrs.c directly */
    (void)ui_gw; (void)ui_gh; (void)ui_xo; (void)ui_yo;
    (void)ui_xa; (void)ui_bo; (void)ui_bitmap; (void)ui_bitmap_size;
    (void)mono_gw; (void)mono_gh; (void)mono_xo; (void)mono_yo;
    (void)mono_xa; (void)mono_bo; (void)mono_bitmap; (void)mono_bitmap_size;
    (void)bold_gw; (void)bold_gh; (void)bold_xo; (void)bold_yo;
    (void)bold_xa; (void)bold_bo; (void)bold_bitmap; (void)bold_bitmap_size;
    (void)blocks_gw; (void)blocks_gh; (void)blocks_xo; (void)blocks_yo;
    (void)blocks_xa; (void)blocks_bo; (void)blocks_bitmap; (void)blocks_bitmap_size;
}

const void *c_gui_font_ui(void) {
    return font_ui();
}

const void *c_gui_font_mono(void) {
    return font_mono();
}

const void *c_gui_font_bold(void) {
    return font_bold();
}

const void *c_gui_font_blocks(void) {
    return font_blocks();
}

void c_gui_draw_text(int32_t x, int32_t y, const uint8_t *text, uint32_t color) {
    c_gui_draw_text_on_surface(NULL, x, y, (const char *)text, color, 15);
}

void c_gui_draw_text_bg(int32_t x, int32_t y, const uint8_t *text, uint32_t fg, uint32_t bg) {
    if (!text) return;
    int w = text_width(font_ui(), (const char *)text);
    int h = font_ui()->line_height;
    c_gui_fill_rect(NULL, x, y, w, h, bg);
    c_gui_draw_text_on_surface(NULL, x, y, (const char *)text, fg, 15);
}

int32_t c_gui_text_width(const uint8_t *text) {
    if (!text) return 0;
    return (int32_t)text_width(font_ui(), (const char *)text);
}

void c_gui_draw_text_font(const void *font, int32_t x, int32_t y, const uint8_t *text, uint32_t color) {
    if (!text) return;
    const baked_font_t *f = font ? (const baked_font_t *)font : font_ui();
    surface_t fb_surf;
    memset(&fb_surf, 0, sizeof(fb_surf));
    fb_surf.pixels = g_fb ? g_fb : fb_get_backbuffer();
    fb_surf.w = g_fb_width;
    fb_surf.h = g_fb_height;
    fb_surf.pitch = g_fb_pitch;
    text_draw(&fb_surf, f, x, y, (const char *)text, color);
}

/* ---- Clipped text -------------------------------------------------------- */

/* Gamma-aware blending LUTs, mirroring gui/text.c so clipped glyphs keep the
 * same antialiasing quality as unclipped text. Built lazily, once. */
static uint8_t cgui_srgb_to_lin[256];
static uint8_t cgui_lin_to_srgb[256];
static bool    cgui_gamma_ready;

static unsigned cgui_isqrt(unsigned v) {
    if (v == 0) return 0;
    unsigned x = v, y = (x + 1) / 2;
    while (y < x) { x = y; y = (x + v / x) / 2; }
    return x;
}

static void cgui_gamma_init(void) {
    for (int i = 0; i < 256; i++) {
        cgui_srgb_to_lin[i] = (uint8_t)(((unsigned)i * (unsigned)i * 255u + 32512u) / 65025u);
        cgui_lin_to_srgb[i] = (uint8_t)cgui_isqrt((unsigned)i * 255u);
    }
    cgui_gamma_ready = true;
}

static int cgui_kern_of(const baked_font_t *f, int prev_index, int index) {
    if (!f->kern) return 0;
    int cp1 = f->first_cp + prev_index;
    int cp2 = f->first_cp + index;
    if (cp1 < 32 || cp1 > 126 || cp2 < 32 || cp2 > 126) return 0;
    return f->kern[(cp1 - 32) * 95 + (cp2 - 32)];
}

/* Draw a string onto the raw framebuffer honoring a clip rect (screen
 * coordinates): glyph bitmaps that miss the rect are skipped entirely, and
 * coverage-map pixels that fall outside it are never blended. Same glyph
 * walk and gamma blending as text.c's back-buffer path. */
static void cgui_draw_clipped_bb(uint32_t *bb, int32_t pitch, const baked_font_t *f,
                                 int x, int y, const char *str, color_t color,
                                 const rect_t *clip, int32_t scr_w, int32_t scr_h) {
    if (!bb || !f || !str || !clip) return;
    int cx0 = clip->x > 0 ? clip->x : 0;
    int cy0 = clip->y > 0 ? clip->y : 0;
    int cx1 = clip->x + clip->w < scr_w ? clip->x + clip->w : scr_w;
    int cy1 = clip->y + clip->h < scr_h ? clip->y + clip->h : scr_h;
    if (cx0 >= cx1 || cy0 >= cy1) return;

    if (!cgui_gamma_ready) cgui_gamma_init();

    int pen = x;
    int prev_index = -1;
    uint32_t end = (uint32_t)(f->first_cp + f->glyph_count);
    for (int i = 0; str[i]; ) {
        uint32_t cp;
        i += utf8_decode(str + i, &cp);
        if (cp == '\n') { y += f->line_height; prev_index = -1; continue; }
        if (cp < (uint32_t)f->first_cp || cp >= end) { prev_index = -1; continue; }
        int idx = (int)cp - f->first_cp;
        if (prev_index >= 0) pen += cgui_kern_of(f, prev_index, idx);

        int gw = f->gw[idx], gh = f->gh[idx];
        int gx = pen + f->xo[idx];
        int gy = y + f->yo[idx];
        /* Per-glyph bounds check against the clip. */
        if (gw > 0 && gh > 0 && gx < cx1 && gy < cy1 && gx + gw > cx0 && gy + gh > cy0) {
            int col0 = 0, col1 = gw, row0 = 0, row1 = gh;
            if (gx < cx0) col0 = cx0 - gx;
            if (gx + gw > cx1) col1 = cx1 - gx;
            if (gy < cy0) row0 = cy0 - gy;
            if (gy + gh > cy1) row1 = cy1 - gy;
            int stride = f->gw[idx];
            const uint8_t *bits = f->bitmap + f->bo[idx] + (size_t)row0 * stride;
            uint32_t fr = cgui_srgb_to_lin[(color >> 16) & 0xFF];
            uint32_t fgc = cgui_srgb_to_lin[(color >> 8) & 0xFF];
            uint32_t fbc = cgui_srgb_to_lin[color & 0xFF];
            for (int row = 0; row < row1 - row0; row++) {
                const uint8_t *brow = bits + (size_t)row * stride + col0;
                uint32_t *d = (uint32_t *)((uint8_t *)bb +
                                 (size_t)(gy + row0 + row) * pitch) + gx + col0;
                for (int col = 0; col < col1 - col0; col++) {
                    uint32_t cov = brow[col];
                    if (cov == 0) continue;
                    if (cov >= 255) { d[col] = color; continue; }
                    uint32_t dst = d[col];
                    uint32_t dr = cgui_srgb_to_lin[(dst >> 16) & 0xFF];
                    uint32_t dg = cgui_srgb_to_lin[(dst >> 8) & 0xFF];
                    uint32_t db = cgui_srgb_to_lin[dst & 0xFF];
                    uint32_t ia = 255 - cov;
                    uint32_t or_ = cgui_lin_to_srgb[(fr * cov + dr * ia) / 255];
                    uint32_t og = cgui_lin_to_srgb[(fgc * cov + dg * ia) / 255];
                    uint32_t ob = cgui_lin_to_srgb[(fbc * cov + db * ia) / 255];
                    d[col] = (or_ << 16) | (og << 8) | ob;
                }
            }
        }
        pen += f->xa[idx];
        prev_index = idx;
    }
}

void c_gui_draw_text_clipped(const void *font, int32_t x, int32_t y, const uint8_t *text, uint32_t color, const rect_t *clip) {
    if (!text) return;
    const baked_font_t *f = font ? (const baked_font_t *)font : font_ui();
    if (!f) return;
    uint32_t *bb = g_fb ? g_fb : fb_get_backbuffer();
    if (!bb) return;
    if (!clip) {
        text_draw_bb(bb, fb_get_stride(), f, x, y, (const char *)text, color);
        return;
    }
    fb_info_t *info = fb_get_info();
    int32_t scr_w = info ? (int32_t)info->width : (int32_t)g_fb_width;
    int32_t scr_h = info ? (int32_t)info->height : (int32_t)g_fb_height;
    cgui_draw_clipped_bb(bb, g_fb_pitch, f, x, y, (const char *)text, color,
                         clip, scr_w, scr_h);
}

/* ---- Desktop Shell Stubs ------------------------------------------------- */

void c_gui_init_desktop(int32_t width, int32_t height) {
    (void)width; (void)height;
}

void c_gui_compose_desktop(void) {
}

void c_gui_desktop_mouse_move(int32_t x, int32_t y) {
    g_mouse_x = x;
    g_mouse_y = y;
}

void c_gui_desktop_mouse_click(int32_t x, int32_t y, uint8_t button) {
    (void)x; (void)y; (void)button;
}

void c_gui_desktop_key(uint8_t key, bool pressed) {
    if (pressed) {
        g_key_pressed[key >> 3] |= (uint8_t)(1u << (key & 7));
    } else {
        g_key_pressed[key >> 3] &= (uint8_t)~(1u << (key & 7));
    }
}
