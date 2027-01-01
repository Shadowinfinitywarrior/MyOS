#include "camera_app.h"
#include "apps.h"
#include "wm.h"
#include "theme.h"
#include "text.h"
#include "surface.h"
#include "rect.h"
#include "input.h"
#include "../drivers/camera.h"
#include "../kernel/timer.h"
#include "../kernel/heap.h"
#include "../fs/vfs.h"
#include "../fs/ramfs.h"
#include "../lib/printf.h"
#include "../lib/string.h"

#define CAM_APP_W 560
#define CAM_APP_H 460
#define CAM_VF_W  160
#define CAM_VF_H  120
#define CAM_GAL_MAX 6

static wm_window_t *g_cam_win;
static uint32_t     g_cam_fb[CAM_VF_W * CAM_VF_H];
static char         g_cam_gal_names[CAM_GAL_MAX][24];
static int          g_cam_gal_count = 0;
static int          g_cam_gal_head = 0;
static int          g_cam_filter = CAM_FILTER_NORMAL;
static bool         g_cam_mirror = false;
static bool         g_cam_grid = true;
static int          g_cam_timer_sec = 0; /* 0, 3, 5 */
static uint32_t     g_cam_countdown_end = 0;
static uint32_t     g_cam_flash_until = 0;
static int          g_cam_photo_idx = 1;
static char         g_cam_msg[80] = "Ready (/dev/video0)";

static const char *const g_filter_names[4] = { "Normal", "Gray", "Sepia", "Invert" };

static void cam_scan_gallery(void) {
    vfs_node_t *dir = vfs_resolve_path("/nova");
    if (!dir || !dir->readdir) return;
    g_cam_gal_count = 0;
    g_cam_gal_head = 0;
    int max_idx = 0;
    for (uint32_t i = 0; i < 64; i++) {
        vfs_node_t *de = dir->readdir(dir, i);
        if (!de) break;
        if (strncmp(de->name, "photo_", 6) == 0 && strlen(de->name) >= 13 &&
            strcmp(de->name + strlen(de->name) - 4, ".ppm") == 0) {
            int num = 0;
            for (int k = 6; k < 9 && de->name[k] >= '0' && de->name[k] <= '9'; k++)
                num = num * 10 + (de->name[k] - '0');
            if (num > max_idx) max_idx = num;
            int gidx = g_cam_gal_head % CAM_GAL_MAX;
            strncpy(g_cam_gal_names[gidx], de->name, sizeof(g_cam_gal_names[gidx]) - 1);
            g_cam_gal_names[gidx][sizeof(g_cam_gal_names[gidx]) - 1] = '\0';
            g_cam_gal_head = (gidx + 1) % CAM_GAL_MAX;
            if (g_cam_gal_count < CAM_GAL_MAX) g_cam_gal_count++;
        }
    }
    if (max_idx >= g_cam_photo_idx) g_cam_photo_idx = max_idx + 1;
}

static void cam_save_snapshot(void) {
    vfs_node_t *dir = vfs_resolve_path("/nova");
    if (!dir) {
        snprintf(g_cam_msg, sizeof(g_cam_msg), "Error: /nova unavailable");
        return;
    }
    char fname[32];
    snprintf(fname, sizeof(fname), "photo_%03d.ppm", g_cam_photo_idx++);

    uint32_t pix_bytes = CAM_VF_W * CAM_VF_H * 3u;
    uint8_t *buf = (uint8_t *)kmalloc(32u + pix_bytes);
    if (!buf) {
        snprintf(g_cam_msg, sizeof(g_cam_msg), "Error: out of memory");
        return;
    }
    int hlen = snprintf((char *)buf, 32, "P6\n%d %d\n255\n", CAM_VF_W, CAM_VF_H);
    uint8_t *p = buf + hlen;
    for (int i = 0; i < CAM_VF_W * CAM_VF_H; i++) {
        uint32_t c = g_cam_fb[i];
        *p++ = (uint8_t)((c >> 16) & 0xFFu);
        *p++ = (uint8_t)((c >> 8) & 0xFFu);
        *p++ = (uint8_t)(c & 0xFFu);
    }

    vfs_node_t *f = NULL;
    if (dir->finddir) f = dir->finddir(dir, fname);
    if (!f) {
        if (dir->create && dir->create(dir, fname, 0644) == 0 && dir->finddir)
            f = dir->finddir(dir, fname);
        else
            f = ramfs_create_file(dir, fname);
    }
    if (f && f->write) {
        uint32_t total = (uint32_t)hlen + pix_bytes;
        vfs_write(f, 0, total, buf);
        snprintf(g_cam_msg, sizeof(g_cam_msg), "Saved /nova/%s (%u B)", fname, (unsigned)total);
        int gidx = g_cam_gal_head % CAM_GAL_MAX;
        strncpy(g_cam_gal_names[gidx], fname, sizeof(g_cam_gal_names[gidx]) - 1);
        g_cam_gal_names[gidx][sizeof(g_cam_gal_names[gidx]) - 1] = '\0';
        g_cam_gal_head = (gidx + 1) % CAM_GAL_MAX;
        if (g_cam_gal_count < CAM_GAL_MAX) g_cam_gal_count++;
        kprintf("[CAMERA] captured /nova/%s (%u bytes)\n", fname, (unsigned)total);
    } else {
        snprintf(g_cam_msg, sizeof(g_cam_msg), "Save failed: %s", fname);
    }
    kfree(buf);
    g_cam_flash_until = timer_get_ms() + 180u;
}

static void cam_paint(wm_window_t *win, surface_t *s, const rect_t *client) {
    (void)win;
    int ox = client ? client->x : 0;
    int oy = client ? client->y : 0;
    int cw = client ? client->w : s->w;
    int ch = client ? client->h : s->h;

    rect_t bg = { ox, oy, cw, ch };
    surface_fill_rect(s, &bg, ui_theme.bg);

    /* Capture live frame */
    camera_capture_frame(g_cam_fb, CAM_VF_W, CAM_VF_H, g_cam_filter, g_cam_mirror);

    /* Viewfinder rect (scales up cleanly to window) */
    int vfx = ox + 16;
    int vfy = oy + 14;
    int vfw = cw - 32;
    int vfh = ch - 116;
    if (vfw < 160) vfw = 160;
    if (vfh < 120) vfh = 120;

    int stride_px = s->pitch / 4;
    uint32_t now = timer_get_ms();
    bool flash = (now < g_cam_flash_until);

    for (int y = 0; y < vfh; y++) {
        int dy = vfy + y;
        if (dy < 0 || dy >= s->h) continue;
        int sy = (y * CAM_VF_H) / vfh;
        uint32_t *dst_row = s->pixels + (size_t)dy * (size_t)stride_px;
        const uint32_t *src_row = g_cam_fb + (size_t)sy * CAM_VF_W;
        for (int x = 0; x < vfw; x++) {
            int dx = vfx + x;
            if (dx < 0 || dx >= s->w) continue;
            if (flash) {
                dst_row[dx] = 0xFFFFFFu;
            } else {
                int sx = (x * CAM_VF_W) / vfw;
                dst_row[dx] = src_row[sx];
            }
        }
    }

    rect_t vfr = { vfx, vfy, vfw, vfh };
    surface_rect_outline(s, &vfr, ui_theme.border, 1);

    /* Rule-of-thirds grid overlay */
    if (g_cam_grid && !flash) {
        rect_t g1 = { vfx + vfw / 3, vfy, 1, vfh };
        rect_t g2 = { vfx + (vfw * 2) / 3, vfy, 1, vfh };
        rect_t g3 = { vfx, vfy + vfh / 3, vfw, 1 };
        rect_t g4 = { vfx, vfy + (vfh * 2) / 3, vfw, 1 };
        surface_fill_rect(s, &g1, 0x505058u);
        surface_fill_rect(s, &g2, 0x505058u);
        surface_fill_rect(s, &g3, 0x505058u);
        surface_fill_rect(s, &g4, 0x505058u);
    }

    /* Countdown check */
    if (g_cam_countdown_end > 0) {
        if (now >= g_cam_countdown_end) {
            g_cam_countdown_end = 0;
            cam_save_snapshot();
        } else {
            uint32_t rem = (g_cam_countdown_end - now + 999u) / 1000u;
            char cbuf[8];
            snprintf(cbuf, sizeof(cbuf), "%u", (unsigned)rem);
            text_draw(s, font_bold(), vfx + vfw / 2 - 4, vfy + vfh / 2 - 8, cbuf, 0xFFFFFFu);
        }
    }

    /* Top badge inside viewfinder */
    text_draw(s, font_ui(), vfx + 8, vfy + 6, camera_status_text(), 0xECECECu);

    /* Controls bar */
    int by = vfy + vfh + 12;
    rect_t b_snap   = { ox + 16,  by, 76, 28 };
    rect_t b_src    = { ox + 98,  by, 120, 28 };
    rect_t b_filter = { ox + 224, by, 72, 28 };
    rect_t b_mirror = { ox + 302, by, 60, 28 };
    rect_t b_grid   = { ox + 368, by, 52, 28 };
    rect_t b_timer  = { ox + 426, by, 78, 28 };

    char flbl[24], tlbl[16];
    snprintf(flbl, sizeof(flbl), "%s", g_filter_names[g_cam_filter & 3]);
    snprintf(tlbl, sizeof(tlbl), g_cam_timer_sec ? "Timer %ds" : "Timer Off", g_cam_timer_sec);

    ui_surface_button(s, &b_snap, "Capture", font_bold(), false, true, ui_theme.text);
    ui_surface_button(s, &b_src, camera_get_source() == CAM_SRC_VIRTUAL ? "Source: Virtual" : "Source: Host",
                      font_ui(), false, false, ui_theme.text);
    ui_surface_button(s, &b_filter, flbl, font_ui(), false, g_cam_filter != 0, ui_theme.text);
    ui_surface_button(s, &b_mirror, "Mirror", font_ui(), false, g_cam_mirror, ui_theme.text);
    ui_surface_button(s, &b_grid, "Grid", font_ui(), false, g_cam_grid, ui_theme.text);
    ui_surface_button(s, &b_timer, tlbl, font_ui(), false, g_cam_timer_sec != 0, ui_theme.text);

    /* Status line + mini gallery strip of captured photos */
    text_draw(s, font_ui(), ox + 16, by + 36, g_cam_msg, ui_theme.text_muted);
    if (g_cam_gal_count > 0) {
        int gx = ox + 16;
        int gy = by + 56;
        for (int i = 0; i < g_cam_gal_count; i++) {
            rect_t chip = { gx, gy, 84, 20 };
            surface_rounded_fill(s, &chip, 3, ui_theme.surface_alt);
            surface_rounded_outline(s, &chip, 3, ui_theme.border, 1);
            text_draw_n(s, font_ui(), chip.x + 4, chip.y + 3, g_cam_gal_names[i], 76, ui_theme.text_muted);
            gx += 88;
            if (gx + 84 > ox + cw - 8) break;
        }
    }
}

static bool cam_event(wm_window_t *win, const gui_event_t *ev) {
    if (!win || !ev || ev->type != EV_MOUSE_DOWN) return false;
    int cw = win->client.w > 0 ? win->client.w : CAM_APP_W;
    int ch = win->client.h > 0 ? win->client.h : CAM_APP_H;
    int lx = ev->x - win->client.x;
    int ly = ev->y - win->client.y;
    int vfh = ch - 116;
    if (vfh < 120) vfh = 120;
    int by = 14 + vfh + 12;
    (void)cw;

    rect_t b_snap   = { 16,  by, 76, 28 };
    rect_t b_src    = { 98,  by, 120, 28 };
    rect_t b_filter = { 224, by, 72, 28 };
    rect_t b_mirror = { 302, by, 60, 28 };
    rect_t b_grid   = { 368, by, 52, 28 };
    rect_t b_timer  = { 426, by, 78, 28 };

    if (rect_contains_point(&b_snap, lx, ly)) {
        if (g_cam_timer_sec > 0) {
            g_cam_countdown_end = timer_get_ms() + (uint32_t)g_cam_timer_sec * 1000u;
            snprintf(g_cam_msg, sizeof(g_cam_msg), "Capturing in %ds...", g_cam_timer_sec);
        } else {
            cam_save_snapshot();
        }
        wm_invalidate(win);
        return true;
    }
    if (rect_contains_point(&b_src, lx, ly)) {
        int next = (camera_get_source() == CAM_SRC_VIRTUAL) ? CAM_SRC_HOST_BRIDGE : CAM_SRC_VIRTUAL;
        camera_set_source(next);
        snprintf(g_cam_msg, sizeof(g_cam_msg), "%s", camera_status_text());
        wm_invalidate(win);
        return true;
    }
    if (rect_contains_point(&b_filter, lx, ly)) {
        g_cam_filter = (g_cam_filter + 1) & 3;
        snprintf(g_cam_msg, sizeof(g_cam_msg), "Filter: %s", g_filter_names[g_cam_filter]);
        wm_invalidate(win);
        return true;
    }
    if (rect_contains_point(&b_mirror, lx, ly)) {
        g_cam_mirror = !g_cam_mirror;
        wm_invalidate(win);
        return true;
    }
    if (rect_contains_point(&b_grid, lx, ly)) {
        g_cam_grid = !g_cam_grid;
        wm_invalidate(win);
        return true;
    }
    if (rect_contains_point(&b_timer, lx, ly)) {
        g_cam_timer_sec = (g_cam_timer_sec == 0) ? 3 : (g_cam_timer_sec == 3) ? 5 : 0;
        wm_invalidate(win);
        return true;
    }
    if (g_cam_gal_count > 0) {
        int gx = 16;
        int gy = by + 56;
        for (int i = 0; i < g_cam_gal_count; i++) {
            rect_t chip = { gx, gy, 84, 20 };
            if (rect_contains_point(&chip, lx, ly)) {
                char fpath[48];
                snprintf(fpath, sizeof(fpath), "/nova/%s", g_cam_gal_names[i]);
                app_open_imageviewer_path(fpath);
                return true;
            }
            gx += 88;
            if (gx + 84 > cw - 8) break;
        }
    }
    return false;
}

static void cam_close(wm_window_t *win) {
    if (win == g_cam_win) g_cam_win = NULL;
}

void app_open_camera(void) {
    cam_scan_gallery();
    if (g_cam_win) {
        wm_restore(g_cam_win);
        wm_raise(g_cam_win);
        wm_focus(g_cam_win);
        wm_invalidate(g_cam_win);
        return;
    }
    wm_window_t *w = wm_create("Camera", 210, 96, CAM_APP_W, CAM_APP_H);
    if (!w) return;
    w->paint = cam_paint;
    w->event = cam_event;
    w->on_close = cam_close;
    g_cam_win = w;
    wm_raise(w);
    wm_focus(w);
    wm_invalidate(w);
}
