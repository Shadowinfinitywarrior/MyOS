/* gui/demo3d.c — compact Q16.16 fixed-point 3D benchmark/demo window. */
#include "demo3d.h"
#include "wm.h"
#include "theme.h"
#include "text.h"
#include "surface.h"
#include "rect.h"
#include "input.h"
#include "../graphics/gfx3d.h"
#include "../drivers/virtio_gpu.h"
#include "../kernel/timer.h"
#include "../lib/printf.h"
#include "../lib/string.h"

#define D3D_WIN_W 420
#define D3D_WIN_H 340
#define D3D_REN_W 280
#define D3D_REN_H 200

static wm_window_t *g_d3d_win;
static uint32_t     g_d3d_fb[D3D_REN_W * D3D_REN_H]; /* .bss */
static int          g_d3d_shape = GFX3D_SHAPE_CUBE;
static bool         g_d3d_wire = false;
static bool         g_d3d_paused = false;
static int          g_d3d_ax = 24;
static int          g_d3d_ay = 36;
static uint32_t     g_d3d_fps_tick = 0;
static uint32_t     g_d3d_frames = 0;
static uint32_t     g_d3d_fps = 0;

static const char *const g_shape_names[3] = { "Cube", "Pyramid", "Grid" };

static void d3d_paint(wm_window_t *win, surface_t *s, const rect_t *client) {
    (void)win;
    int ox = client ? client->x : 0;
    int oy = client ? client->y : 0;
    int cw = client ? client->w : s->w;
    int ch = client ? client->h : s->h;

    rect_t bg = { ox, oy, cw, ch };
    surface_fill_rect(s, &bg, ui_theme.bg);

    if (!g_d3d_paused) {
        g_d3d_ax = (g_d3d_ax + 2) & 255;
        g_d3d_ay = (g_d3d_ay + 3) & 255;
    }

    uint32_t now = timer_get_ms();
    if (g_d3d_fps_tick == 0) g_d3d_fps_tick = now;
    g_d3d_frames++;
    if (now - g_d3d_fps_tick >= 1000u) {
        g_d3d_fps = g_d3d_frames;
        g_d3d_frames = 0;
        g_d3d_fps_tick = now;
    }

    gfx3d_render_scene(g_d3d_fb, D3D_REN_W, D3D_REN_W, D3D_REN_H,
                       g_d3d_shape, g_d3d_ax, g_d3d_ay, g_d3d_wire, 0x16161Au);

    int vx = ox + 16;
    int vy = oy + 14;
    int vw = cw - 32;
    int vh = ch - 96;
    if (vw < 120) vw = 120;
    if (vh < 100) vh = 100;

    int stride_px = s->pitch / 4;
    for (int y = 0; y < vh; y++) {
        int dy = vy + y;
        if (dy < 0 || dy >= s->h) continue;
        int sy = (y * D3D_REN_H) / vh;
        uint32_t *drow = s->pixels + (size_t)dy * (size_t)stride_px;
        const uint32_t *srow = g_d3d_fb + (size_t)sy * D3D_REN_W;
        for (int x = 0; x < vw; x++) {
            int dx = vx + x;
            if (dx < 0 || dx >= s->w) continue;
            drow[dx] = srow[(x * D3D_REN_W) / vw];
        }
    }
    rect_t vr = { vx, vy, vw, vh };
    surface_rect_outline(s, &vr, ui_theme.border, 1);

    gpu_info_t gi;
    gpu_get_info(&gi);
    char hud[96];
    snprintf(hud, sizeof(hud), "%s | %u FPS | Q16.16%s",
             gi.backend, (unsigned)g_d3d_fps,
             gi.virgl_enabled ? " + VirGL" : "");
    text_draw(s, font_ui(), vx + 8, vy + 6, hud, 0xECECECu);

    int by = vy + vh + 12;
    rect_t b_shape = { ox + 16,  by, 112, 28 };
    rect_t b_wire  = { ox + 136, by, 108, 28 };
    rect_t b_pause = { ox + 252, by, 88,  28 };

    char slbl[24];
    snprintf(slbl, sizeof(slbl), "Shape: %s", g_shape_names[g_d3d_shape % 3]);
    ui_surface_button(s, &b_shape, slbl, font_ui(), false, false, ui_theme.text);
    ui_surface_button(s, &b_wire, g_d3d_wire ? "Wireframe" : "Solid",
                      font_ui(), false, g_d3d_wire, ui_theme.text);
    ui_surface_button(s, &b_pause, g_d3d_paused ? "Resume" : "Pause",
                      font_ui(), false, g_d3d_paused, ui_theme.text);

    char info[96];
    snprintf(info, sizeof(info), "Mode: %ux%u | virgl=%d ctx=%d capsets=%u",
             (unsigned)gi.width, (unsigned)gi.height,
             gi.virgl_enabled ? 1 : 0, gi.ctx_active ? 1 : 0,
             (unsigned)gi.num_capsets);
    text_draw(s, font_ui(), ox + 16, by + 36, info, ui_theme.text_muted);
}

static bool d3d_event(wm_window_t *win, const gui_event_t *ev) {
    if (!win || !ev || ev->type != EV_MOUSE_DOWN) return false;
    int ch = win->client.h > 0 ? win->client.h : D3D_WIN_H;
    int lx = ev->x - win->client.x;
    int ly = ev->y - win->client.y;
    int vh = ch - 96;
    if (vh < 100) vh = 100;
    int by = 14 + vh + 12;

    rect_t b_shape = { 16,  by, 112, 28 };
    rect_t b_wire  = { 136, by, 108, 28 };
    rect_t b_pause = { 252, by, 88,  28 };

    if (rect_contains_point(&b_shape, lx, ly)) {
        g_d3d_shape = (g_d3d_shape + 1) % 3;
        wm_invalidate(win);
        return true;
    }
    if (rect_contains_point(&b_wire, lx, ly)) {
        g_d3d_wire = !g_d3d_wire;
        wm_invalidate(win);
        return true;
    }
    if (rect_contains_point(&b_pause, lx, ly)) {
        g_d3d_paused = !g_d3d_paused;
        wm_invalidate(win);
        return true;
    }
    return false;
}

static void d3d_close(wm_window_t *win) {
    if (win == g_d3d_win) g_d3d_win = NULL;
}

void app_open_demo3d(void) {
    if (g_d3d_win) {
        wm_restore(g_d3d_win);
        wm_raise(g_d3d_win);
        wm_focus(g_d3d_win);
        wm_invalidate(g_d3d_win);
        return;
    }
    wm_window_t *w = wm_create("3D Demo", 240, 110, D3D_WIN_W, D3D_WIN_H);
    if (!w) return;
    w->paint = d3d_paint;
    w->event = d3d_event;
    w->on_close = d3d_close;
    g_d3d_win = w;
    wm_raise(w);
    wm_focus(w);
    wm_invalidate(w);
}
