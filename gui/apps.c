#include "demo3d.h"
#include "myos_logo_baked.h"
#include "../drivers/virtio_gpu.h"
#include "apps.h"
#include "logo.h"
#include "theme.h"
#include "clipboard.h"
#include "text.h"
#include "term.h"
#include "util.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../kernel/heap.h"
#include "../fs/vfs.h"
#include "../kernel/process.h"
#include "../kernel/pmm.h"
#include "../kernel/timer.h"
#include "../drivers/rtc.h"
#include "../drivers/framebuffer.h"
#include "../drivers/speaker.h"
#include "../drivers/ac97.h"
#include "../drivers/mouse.h"
#include "../drivers/ata.h"
#include "../kernel/storage.h"
#include "../fs/ramfs.h"
#include "../drivers/virtio_blk.h"
#include "../drivers/driver.h"
#include "../kernel/power_net.h"
#include "../drivers/keyboard.h"
#include "desktop.h"
#include "login.h"
#include "widgets/widget.h"
#include "../net/dhcp.h"
#include "../net/net.h"
#include "../drivers/e1000.h"
#include "../drivers/virtio_net.h"
#include "../drivers/backlight.h"
#include "browser.h"
#include "media_player.h"
#include "../kernel/archive.h"

extern uint32_t dns_get_server(void);

extern void desktop_set_wallpaper_style(int style); /* 0=Midnight Blue, 1=Slate Graphite, 2=Aurora Teal, 3=Sunset Warm */
extern int  desktop_get_wallpaper_style(void);

extern int storage_save_ext_config(int dark_mode, uint32_t accent_rgb, uint32_t accent_hover_rgb,
                                   int wallpaper_style, int dpi, uint8_t mouse_sens,
                                   uint8_t mouse_accel, uint8_t volume, uint8_t night_light,
                                   uint8_t brightness, uint8_t rounded_ui);
extern int storage_load_ext_config(int *dark_mode, uint32_t *accent_rgb, uint32_t *accent_hover_rgb,
                                   int *wallpaper_style, int *dpi, uint8_t *mouse_sens,
                                   uint8_t *mouse_accel, uint8_t *volume, uint8_t *night_light,
                                   uint8_t *brightness, uint8_t *rounded_ui);

static void app_open_editor_path(const char *path);
/* app_open_imageviewer_path is declared in apps.h */
static void gui_active_nic_info(const char **drv_out, const uint8_t **mac_out,
                                net_stats_t *stats_out);

/***** file copy state *****/
#define FILES_HIST_MAX 8
typedef struct files_state {
    char        path[128];
    char        back[FILES_HIST_MAX][128];
    int         back_len;
    char        fwd[FILES_HIST_MAX][128];
    int         fwd_len;
    vfs_node_t *node;
    int         sel;
    int         scroll_off;
    int         sidebar_sel;
    uint32_t    last_click_time;
    int         last_click_row;
    char        status_msg[96];
    char        selected_filename[64];
    bool        selected_is_deb;
    bool        drop_highlight;   /* a drag-and-drop is hovering over us */
    char        edit_buf[64];     /* inline rename / new-file/dir name buffer */
    bool        editing;          /* an inline name edit owns the keyboard */
    bool        edit_new;         /* editing a brand-new file's name       */
    bool        edit_mkdir;       /* editing a brand-new folder's name     */
    bool        confirm_delete;   /* Enter will delete the selection       */
    char        search[48];       /* case-insensitive filename filter      */
    bool        search_focused;   /* search box owns keyboard input        */
    bool        grid_mode;        /* false = list view, true = grid view   */
    int         hover_btn;        /* 0 none, 1..3 nav, 4..7 crud, 8 inst, 9 fwd, 10 view */
    int         hover_place;      /* -1 none, else sidebar index           */
    int         hover_row;        /* -1 none, else visible row index       */
} files_state_t;
/* *****/

/* ---- Shared integer vector micro-drawing helpers ------------------------- */

static color_t ui_mix(color_t a, color_t b, int pct) {
    if (pct <= 0) return a;
    if (pct >= 100) return b;
    int inv = 100 - pct;
    int r = (int)(((a >> 16) & 0xFF) * inv + ((b >> 16) & 0xFF) * pct) / 100;
    int g = (int)(((a >> 8)  & 0xFF) * inv + ((b >> 8)  & 0xFF) * pct) / 100;
    int bl = (int)((a & 0xFF) * inv + (b & 0xFF) * pct) / 100;
    return RGB(r, g, bl);
}

static color_t ui_on_color(color_t bg) {
    int r = (bg >> 16) & 0xFF;
    int g = (bg >> 8)  & 0xFF;
    int b = bg & 0xFF;
    int lum = (r * 299 + g * 587 + b * 114) / 1000;
    return (lum >= 150) ? RGB(0x0F, 0x17, 0x2A) : RGB(0xFF, 0xFF, 0xFF);
}

static void ui_fill_dot(surface_t *s, int cx, int cy, int r, color_t c) {
    int r2 = r * r;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            if (dx * dx + dy * dy <= r2)
                surface_pixel(s, cx + dx, cy + dy, c);
        }
    }
}

static void ui_draw_seg(surface_t *s, int x0, int y0, int x1, int y1, color_t c) {
    int dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
    int sx = (x0 < x1) ? 1 : -1;
    int dy = (y1 > y0) ? (y0 - y1) : (y1 - y0);
    int sy = (y0 < y1) ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        surface_pixel(s, x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = err * 2;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static int ui_draw_pill(surface_t *s, int x, int y, int h,
                        const char *txt, color_t bg, color_t fg) {
    int tw = text_width(font_bold(), txt);
    int w = tw + 14;
    rect_t r = { x, y, w, h };
    surface_rounded_fill(s, &r, h / 2, bg);
    text_draw(s, font_bold(), x + 7, y + (h - 13) / 2, txt, fg);
    return w;
}

static void ui_draw_check(surface_t *s, int cx, int cy, color_t c) {
    ui_draw_seg(s, cx - 4, cy,     cx - 1, cy + 3, c);
    ui_draw_seg(s, cx - 4, cy + 1, cx - 1, cy + 4, c);
    ui_draw_seg(s, cx - 1, cy + 3, cx + 4, cy - 3, c);
    ui_draw_seg(s, cx - 1, cy + 4, cx + 4, cy - 2, c);
}

static void ui_draw_toggle(surface_t *s, const rect_t *r, bool on) {
    color_t track = on ? TH_ACCENT_PRIMARY : ui_mix(TH_BORDER, TH_SURFACE_ALT, 40);
    surface_rounded_fill(s, r, r->h / 2, track);
    if (!on)
        surface_rounded_outline(s, r, r->h / 2, TH_BORDER, 1);
    int kr = (r->h - 6) / 2;
    if (kr < 3) kr = 3;
    int kx = on ? (r->x + r->w - kr - 4) : (r->x + kr + 4);
    int ky = r->y + r->h / 2;
    ui_fill_dot(s, kx, ky, kr, RGB(0xFF, 0xFF, 0xFF));
}

static color_t ui_usage_color(int pct) {
    if (pct >= 85) return TH_TERM_ERR;
    if (pct >= 60) return ui_theme.warning;
    return ui_theme.success;
}

/* Crisp mini vector icon for a sidebar place or settings tab. */
static void ui_draw_place_icon(surface_t *s, int x, int y, int idx, color_t c) {
    switch (idx) {
    case 0: /* /nova: layered disk / diamond */
        ui_draw_seg(s, x + 6, y + 1, x + 11, y + 4, c);
        ui_draw_seg(s, x + 11, y + 4, x + 6, y + 7, c);
        ui_draw_seg(s, x + 6, y + 7, x + 1, y + 4, c);
        ui_draw_seg(s, x + 1, y + 4, x + 6, y + 1, c);
        ui_draw_seg(s, x + 1, y + 7, x + 6, y + 10, c);
        ui_draw_seg(s, x + 6, y + 10, x + 11, y + 7, c);
        break;
    case 1: /* /home: house */
        ui_draw_seg(s, x + 6, y + 1, x + 1, y + 6, c);
        ui_draw_seg(s, x + 6, y + 1, x + 11, y + 6, c);
        surface_rect_outline(s, &(rect_t){ x + 2, y + 5, 9, 6 }, c, 1);
        surface_fill_rect(s, &(rect_t){ x + 5, y + 8, 3, 3 }, c);
        break;
    case 2: /* /: root drive */
        surface_rounded_outline(s, &(rect_t){ x + 1, y + 2, 11, 9 }, 2, c, 1);
        surface_fill_rect(s, &(rect_t){ x + 3, y + 8, 7, 1 }, c);
        ui_fill_dot(s, x + 9, y + 5, 1, c);
        break;
    case 3: /* /var/cache/apt/archives: package box */
        surface_rounded_outline(s, &(rect_t){ x + 1, y + 2, 11, 9 }, 2, c, 1);
        surface_fill_rect(s, &(rect_t){ x + 1, y + 5, 11, 1 }, c);
        surface_fill_rect(s, &(rect_t){ x + 6, y + 2, 1, 9 }, c);
        break;
    case 4: /* /dev: chip */
        surface_rect_outline(s, &(rect_t){ x + 3, y + 3, 7, 7 }, c, 1);
        surface_fill_rect(s, &(rect_t){ x + 5, y + 5, 3, 3 }, c);
        for (int i = 0; i < 2; i++) {
            surface_pixel(s, x + 4 + i * 3, y + 1, c);
            surface_pixel(s, x + 4 + i * 3, y + 2, c);
            surface_pixel(s, x + 4 + i * 3, y + 10, c);
            surface_pixel(s, x + 4 + i * 3, y + 11, c);
            surface_pixel(s, x + 1, y + 4 + i * 3, c);
            surface_pixel(s, x + 2, y + 4 + i * 3, c);
            surface_pixel(s, x + 10, y + 4 + i * 3, c);
            surface_pixel(s, x + 11, y + 4 + i * 3, c);
        }
        break;
    case 5: /* /proc: pulse line */
        ui_draw_seg(s, x + 1, y + 7, x + 3, y + 7, c);
        ui_draw_seg(s, x + 3, y + 7, x + 5, y + 2, c);
        ui_draw_seg(s, x + 5, y + 2, x + 7, y + 10, c);
        ui_draw_seg(s, x + 7, y + 10, x + 9, y + 5, c);
        ui_draw_seg(s, x + 9, y + 5, x + 11, y + 7, c);
        break;
    default: /* /sys: gear */
        surface_rounded_outline(s, &(rect_t){ x + 3, y + 3, 7, 7 }, 3, c, 1);
        surface_fill_rect(s, &(rect_t){ x + 6, y + 1, 1, 2 }, c);
        surface_fill_rect(s, &(rect_t){ x + 6, y + 10, 1, 2 }, c);
        surface_fill_rect(s, &(rect_t){ x + 1, y + 6, 2, 1 }, c);
        surface_fill_rect(s, &(rect_t){ x + 10, y + 6, 2, 1 }, c);
        break;
    }
}

static void ui_draw_settings_tab_icon(surface_t *s, int x, int y, int tab, color_t c) {
    switch (tab) {
    case 0: /* Appearance: palette / swatches */
        surface_rounded_outline(s, &(rect_t){ x + 1, y + 1, 10, 10 }, 4, c, 1);
        ui_fill_dot(s, x + 4, y + 4, 1, c);
        ui_fill_dot(s, x + 8, y + 4, 1, c);
        ui_fill_dot(s, x + 4, y + 8, 1, c);
        surface_rounded_fill(s, &(rect_t){ x + 7, y + 7, 3, 3 }, 1, c);
        break;
    case 1: /* Display: monitor */
        surface_rounded_outline(s, &(rect_t){ x, y + 1, 12, 8 }, 1, c, 1);
        surface_fill_rect(s, &(rect_t){ x + 5, y + 9, 2, 2 }, c);
        surface_fill_rect(s, &(rect_t){ x + 3, y + 11, 6, 1 }, c);
        break;
    case 2: /* Audio: speaker */
        surface_fill_rect(s, &(rect_t){ x + 1, y + 4, 3, 4 }, c);
        ui_draw_seg(s, x + 4, y + 4, x + 7, y + 1, c);
        ui_draw_seg(s, x + 4, y + 7, x + 7, y + 10, c);
        surface_fill_rect(s, &(rect_t){ x + 7, y + 1, 1, 10 }, c);
        ui_draw_seg(s, x + 9, y + 4, x + 10, y + 6, c);
        ui_draw_seg(s, x + 10, y + 6, x + 9, y + 8, c);
        break;
    case 3: /* Mouse & Keyboard: pointer */
        ui_draw_seg(s, x + 2, y + 1, x + 2, y + 10, c);
        ui_draw_seg(s, x + 2, y + 1, x + 9, y + 7, c);
        ui_draw_seg(s, x + 2, y + 10, x + 5, y + 7, c);
        ui_draw_seg(s, x + 5, y + 7, x + 9, y + 7, c);
        ui_draw_seg(s, x + 5, y + 8, x + 7, y + 11, c);
        break;
    case 4: /* Network: globe */
        surface_rounded_outline(s, &(rect_t){ x + 1, y + 1, 10, 10 }, 5, c, 1);
        surface_fill_rect(s, &(rect_t){ x + 1, y + 6, 10, 1 }, c);
        surface_rounded_outline(s, &(rect_t){ x + 4, y + 1, 4, 10 }, 2, c, 1);
        break;
    case 5: /* Storage & System: stacked drive */
        surface_rounded_outline(s, &(rect_t){ x + 1, y + 1, 10, 4 }, 1, c, 1);
        surface_rounded_outline(s, &(rect_t){ x + 1, y + 6, 10, 5 }, 1, c, 1);
        surface_pixel(s, x + 8, y + 8, c);
        break;
    default: /* Users & Security: padlock */
        surface_rounded_outline(s, &(rect_t){ x + 3, y + 1, 6, 5 }, 2, c, 1);
        surface_rounded_fill(s, &(rect_t){ x + 2, y + 5, 8, 6 }, 1, c);
        surface_pixel(s, x + 6, y + 8, TH_SURFACE);
        break;
    }
}

static void ui_draw_pkg_icon(surface_t *s, int x, int y, int sz, color_t c) {
    int h = sz;
    int m = sz / 2;
    /* Isometric wireframe box */
    ui_draw_seg(s, x + m, y + 2, x + sz - 3, y + h / 4 + 2, c);
    ui_draw_seg(s, x + m, y + 2, x + 3, y + h / 4 + 2, c);
    ui_draw_seg(s, x + 3, y + h / 4 + 2, x + m, y + m, c);
    ui_draw_seg(s, x + sz - 3, y + h / 4 + 2, x + m, y + m, c);
    ui_draw_seg(s, x + 3, y + h / 4 + 2, x + 3, y + sz - h / 4 - 1, c);
    ui_draw_seg(s, x + sz - 3, y + h / 4 + 2, x + sz - 3, y + sz - h / 4 - 1, c);
    ui_draw_seg(s, x + m, y + m, x + m, y + sz - 2, c);
    ui_draw_seg(s, x + 3, y + sz - h / 4 - 1, x + m, y + sz - 2, c);
    ui_draw_seg(s, x + sz - 3, y + sz - h / 4 - 1, x + m, y + sz - 2, c);
}

static void ui_draw_filetype_icon(surface_t *s, int x, int y,
                                  bool is_dir, bool is_deb, bool is_html,
                                  bool is_img, bool is_txt, bool is_dev,
                                  bool is_exec) {
    if (is_dir) {
        surface_rounded_fill(s, &(rect_t){ x, y + 3, 14, 10 }, 2, RGB(0xF5, 0x9E, 0x0B));
        surface_fill_rect(s, &(rect_t){ x + 1, y + 1, 6, 3 }, RGB(0xFB, 0xBF, 0x24));
        surface_fill_rect(s, &(rect_t){ x + 1, y + 5, 12, 1 }, RGB(0xFD, 0xE6, 0x8A));
    } else if (is_deb) {
        surface_rounded_fill(s, &(rect_t){ x + 1, y + 1, 13, 13 }, 2, RGB(0xDC, 0x26, 0x26));
        surface_fill_rect(s, &(rect_t){ x + 1, y + 6, 13, 1 }, RGB(0xFC, 0xA5, 0xA5));
        surface_fill_rect(s, &(rect_t){ x + 7, y + 1, 1, 13 }, RGB(0xFC, 0xA5, 0xA5));
    } else if (is_html) {
        surface_rounded_fill(s, &(rect_t){ x + 1, y + 1, 13, 13 }, 2, RGB(0xEA, 0x58, 0x0C));
        /* crisp <> brackets */
        ui_draw_seg(s, x + 5, y + 5, x + 3, y + 7, RGB(0xFF, 0xFF, 0xFF));
        ui_draw_seg(s, x + 3, y + 7, x + 5, y + 9, RGB(0xFF, 0xFF, 0xFF));
        ui_draw_seg(s, x + 9, y + 5, x + 11, y + 7, RGB(0xFF, 0xFF, 0xFF));
        ui_draw_seg(s, x + 11, y + 7, x + 9, y + 9, RGB(0xFF, 0xFF, 0xFF));
    } else if (is_img) {
        surface_rounded_fill(s, &(rect_t){ x + 1, y + 1, 13, 13 }, 2, RGB(0x93, 0x33, 0xEA));
        ui_fill_dot(s, x + 4, y + 4, 1, RGB(0xFD, 0xE0, 0x47));
        ui_draw_seg(s, x + 2, y + 11, x + 6, y + 7, RGB(0xFF, 0xFF, 0xFF));
        ui_draw_seg(s, x + 6, y + 7, x + 9, y + 10, RGB(0xFF, 0xFF, 0xFF));
        ui_draw_seg(s, x + 9, y + 10, x + 12, y + 8, RGB(0xFF, 0xFF, 0xFF));
    } else if (is_dev) {
        surface_rounded_fill(s, &(rect_t){ x + 2, y + 2, 11, 11 }, 2, RGB(0x7C, 0x3A, 0xED));
        surface_fill_rect(s, &(rect_t){ x + 5, y + 5, 5, 5 }, RGB(0xDD, 0xD6, 0xFE));
        surface_pixel(s, x + 4, y + 1, RGB(0xC4, 0xB5, 0xFD));
        surface_pixel(s, x + 9, y + 1, RGB(0xC4, 0xB5, 0xFD));
        surface_pixel(s, x + 4, y + 13, RGB(0xC4, 0xB5, 0xFD));
        surface_pixel(s, x + 9, y + 13, RGB(0xC4, 0xB5, 0xFD));
    } else if (is_exec) {
        surface_rounded_fill(s, &(rect_t){ x + 1, y + 1, 13, 13 }, 2, RGB(0x16, 0xA3, 0x4A));
        ui_draw_seg(s, x + 4, y + 5, x + 7, y + 7, RGB(0xFF, 0xFF, 0xFF));
        ui_draw_seg(s, x + 7, y + 7, x + 4, y + 9, RGB(0xFF, 0xFF, 0xFF));
        surface_fill_rect(s, &(rect_t){ x + 8, y + 9, 4, 1 }, RGB(0xFF, 0xFF, 0xFF));
    } else {
        color_t body = is_txt ? RGB(0x25, 0x63, 0xEB) : RGB(0x64, 0x74, 0x8B);
        color_t line = is_txt ? RGB(0xBF, 0xDB, 0xFE) : RGB(0xCB, 0xD5, 0xE1);
        surface_rounded_fill(s, &(rect_t){ x + 2, y + 1, 11, 13 }, 1, body);
        surface_fill_rect(s, &(rect_t){ x + 10, y + 1, 3, 3 }, line);
        surface_fill_rect(s, &(rect_t){ x + 4, y + 6, 7, 1 }, line);
        surface_fill_rect(s, &(rect_t){ x + 4, y + 9, 6, 1 }, line);
        surface_fill_rect(s, &(rect_t){ x + 4, y + 11, 4, 1 }, line);
    }
}

static void ui_draw_nav_icon(surface_t *s, const rect_t *r, int kind, color_t c) {
    int cx = r->x + r->w / 2;
    int cy = r->y + r->h / 2;
    switch (kind) {
    case 0: /* Back arrow */
        ui_draw_seg(s, cx + 4, cy, cx - 4, cy, c);
        ui_draw_seg(s, cx - 4, cy, cx, cy - 4, c);
        ui_draw_seg(s, cx - 4, cy, cx, cy + 4, c);
        break;
    case 1: /* Up arrow */
        ui_draw_seg(s, cx, cy + 4, cx, cy - 4, c);
        ui_draw_seg(s, cx, cy - 4, cx - 4, cy, c);
        ui_draw_seg(s, cx, cy - 4, cx + 4, cy, c);
        break;
    case 2: /* Refresh circular arrow */
        surface_rounded_outline(s, &(rect_t){ cx - 5, cy - 5, 10, 10 }, 5, c, 1);
        ui_draw_seg(s, cx + 2, cy - 6, cx + 5, cy - 3, c);
        ui_draw_seg(s, cx + 5, cy - 3, cx + 1, cy - 3, c);
        break;
    case 3: /* New folder plus */
        surface_rounded_outline(s, &(rect_t){ r->x + 5, cy - 4, 10, 8 }, 1, c, 1);
        surface_fill_rect(s, &(rect_t){ r->x + 6, cy - 6, 4, 2 }, c);
        break;
    case 4: /* Trash / Delete */
        surface_fill_rect(s, &(rect_t){ r->x + 6, cy - 4, 8, 1 }, c);
        surface_fill_rect(s, &(rect_t){ r->x + 8, cy - 6, 4, 2 }, c);
        surface_rect_outline(s, &(rect_t){ r->x + 7, cy - 2, 6, 7 }, c, 1);
        break;
    case 5: /* Forward arrow */
        ui_draw_seg(s, cx - 4, cy, cx + 4, cy, c);
        ui_draw_seg(s, cx + 4, cy, cx, cy - 4, c);
        ui_draw_seg(s, cx + 4, cy, cx, cy + 4, c);
        break;
    case 6: /* Grid view 2x2 */
        surface_fill_rect(s, &(rect_t){ cx - 5, cy - 5, 4, 4 }, c);
        surface_fill_rect(s, &(rect_t){ cx + 1, cy - 5, 4, 4 }, c);
        surface_fill_rect(s, &(rect_t){ cx - 5, cy + 1, 4, 4 }, c);
        surface_fill_rect(s, &(rect_t){ cx + 1, cy + 1, 4, 4 }, c);
        break;
    default: /* List view lines */
        surface_fill_rect(s, &(rect_t){ cx - 5, cy - 4, 10, 2 }, c);
        surface_fill_rect(s, &(rect_t){ cx - 5, cy - 1, 10, 2 }, c);
        surface_fill_rect(s, &(rect_t){ cx - 5, cy + 2, 10, 2 }, c);
        break;
    }
}


/* A titled card panel inside a window */
static void panel(surface_t *s, const rect_t *area, const char *title) {
    ui_surface_card(s, area, title);
}

static int kv_line(surface_t *s, int y, const char *k, const char *v, int x, int w) {
    text_draw(s, font_ui(), x, y, k, TH_TEXT_SECONDARY);
    text_draw(s, font_mono(), x + w - text_width(font_mono(), v), y, v, TH_TEXT_PRIMARY);
    return y + 19;
}

/* Join a directory path and a child name into `out`. */
static void path_join(char *out, int cap, const char *dir, const char *name) {
    int n = 0;
    while (dir[n] && n < cap - 2) { out[n] = dir[n]; n++; }
    if (n > 0 && out[n - 1] != '/') out[n++] = '/';
    for (int i = 0; name[i] && n < cap - 1; i++) out[n++] = name[i];
    out[n] = 0;
}

/* ---- file copy (drag-and-drop / clipboard paste) ------------------------- */

/* Pick a destination name that does not collide with an existing entry. */
static void files_unique_name(vfs_node_t *dir, const char *base,
                              char *out, size_t cap) {
    if (cap == 0) return;
    if (!dir->finddir || !dir->finddir(dir, base)) {
        strncpy(out, base, cap - 1);
        out[cap - 1] = '\0';
        return;
    }
    char stem[48];
    size_t n = 0;
    while (base[n] && n + 1 < sizeof(stem)) { stem[n] = base[n]; n++; }
    stem[n] = '\0';
    for (int suffix = 1; suffix < 100; suffix++) {
        snprintf(out, cap, "%s.copy%d", stem, suffix);
        if (out[0] && (!dir->finddir || !dir->finddir(dir, out))) return;
    }
    snprintf(out, cap, "%s.copy", stem);
}

/* Copy the contents of `src` into a fresh entry in `dir`. */
static bool files_copy_into(vfs_node_t *dir, const char *name, vfs_node_t *src) {
    if (!dir || !name || !src || !(src->flags & VFS_FILE)) return false;
    if (src->length > 8u * 1024u * 1024u) return false;

    vfs_node_t *dst = NULL;
    if (dir->create) {
        if (dir->create(dir, name, 0644) != 0) return false;
        if (dir->finddir) dst = dir->finddir(dir, name);
    } else {
        /* ramfs directories expose no create hook; use its helper directly. */
        dst = ramfs_create_file(dir, name);
    }
    if (!dst) return false;

    uint8_t buf[512];
    uint32_t off = 0;
    while (off < src->length) {
        uint32_t chunk = src->length - off;
        if (chunk > sizeof(buf)) chunk = sizeof(buf);
        int got = vfs_read(src, off, chunk, buf);
        if (got <= 0) return false;
        if (vfs_write(dst, off, (uint32_t)got, buf) != got) return false;
        off += (uint32_t)got;
        if ((uint32_t)got < chunk) break;
    }
    return true;
}

extern int pkg_install_deb_file(const char *filepath);

/* Window title prefix, so the desktop drop hook can find the window. */
#define FILES_TITLE "Files"

static wm_window_t *files_window(void) {
    return wm_find_prefix(FILES_TITLE);
}

/* Copy the file at the VFS path `src` into the open Files directory. */
void app_files_drop_path(const char *src) {
    if (!src || !src[0]) return;

    wm_window_t *w = files_window();
    if (!w) {
        app_open_files();                 /* open one so the drop always lands */
        w = files_window();
        if (!w) return;
    }
    files_state_t *st = (files_state_t *)w->user;
    if (!st) return;

    vfs_node_t *node = vfs_resolve_path(src);
    if (!node) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Drop failed: %s not found", src);
        wm_invalidate(w);
        return;
    }
    if (node->flags & VFS_DIRECTORY) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Drop: %s is a folder", src);
        wm_invalidate(w);
        return;
    }

    const char *base = strrchr(src, '/');
    base = base ? base + 1 : src;
    char dstname[64];
    files_unique_name(st->node, base, dstname, sizeof(dstname));

    if (files_copy_into(st->node, dstname, node)) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Copied %s to %s", dstname, st->path);
        st->sel = 0;
        st->drop_highlight = false;
        wm_invalidate(w);
    } else {
        snprintf(st->status_msg, sizeof(st->status_msg), "Copy failed: %s", dstname);
        wm_invalidate(w);
    }
}

void app_files_set_drop_highlight(bool on) {
    wm_window_t *w = files_window();
    if (!w) return;
    files_state_t *st = (files_state_t *)w->user;
    if (!st || st->drop_highlight == on) return;
    st->drop_highlight = on;
    wm_invalidate(w);
}


/* ---- Modern File Manager (NovaFS & Debian Package Integration) --------- */

/* Window title prefix, so the desktop drop hook can find the window. */
#define FILES_TITLE "Files"

typedef struct file_place {
    const char *name;
    const char *path;
    const char *badge;
    color_t     color;
} file_place_t;

static const file_place_t file_places[] = {
    { "NovaFS",   "/nova",                   "NOVA", RGB(0x00, 0xE5, 0xFF) },
    { "Home",     "/home",                   "HOME", RGB(0x52, 0xE8, 0x8C) },
    { "Root",     "/",                       "ROOT", RGB(0x7A, 0xA2, 0xF7) },
    { "Packages", "/var/cache/apt/archives", "DEB",  RGB(0xE7, 0x4C, 0x3C) },
    { "Devices",  "/dev",                    "DEV",  RGB(0xBB, 0x9A, 0xF7) },
    { "Proc",     "/proc",                   "PROC", RGB(0xF1, 0xC4, 0x0F) },
    { "Sys",      "/sys",                    "SYS",  RGB(0x89, 0xDC, 0xEB) }
};
#define FILE_PLACES_COUNT 7

/* ---- Files CRUD: toolbar, context menu, inline rename -------------------- */

#define FILES_TOOL_H   30                  /* toolbar strip under the header */
#define FILES_BTN_W    68
#define FILES_BTN_H    22

/* Case-insensitive suffix check (ASCII only). */
static bool files_has_ext(const char *name, const char *ext) {
    if (!name || !ext) return false;
    size_t nl = strlen(name), el = strlen(ext);
    if (nl < el) return false;
    const char *s = name + (nl - el);
    for (size_t i = 0; i < el; i++) {
        char a = s[i], b = ext[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

static bool files_is_html(const char *name) {
    return files_has_ext(name, ".html") || files_has_ext(name, ".htm");
}

static bool files_is_image(const char *name) {
    return files_has_ext(name, ".bmp") || files_has_ext(name, ".gif");
}

static bool files_is_audio(const char *name) {
    return files_has_ext(name, ".wav") || files_has_ext(name, ".pcm") ||
           files_has_ext(name, ".mid");
}

static bool files_is_video(const char *name) {
    return files_has_ext(name, ".avi") || files_has_ext(name, ".gif") ||
           files_has_ext(name, ".myv") || files_has_ext(name, ".ppm") ||
           files_has_ext(name, ".mp4") || files_has_ext(name, ".mkv") ||
           files_has_ext(name, ".webm");
}

static bool files_is_archive(const char *name) {
    return files_has_ext(name, ".gz")  || files_has_ext(name, ".tar") ||
           files_has_ext(name, ".tgz") || files_has_ext(name, ".zip") ||
           files_has_ext(name, ".rle");
}

static bool files_is_text(const char *name) {
    return files_has_ext(name, ".txt") || files_has_ext(name, ".md") ||
           files_has_ext(name, ".c")   || files_has_ext(name, ".h") ||
           files_has_ext(name, ".sh")  || files_has_ext(name, ".cfg") ||
           files_has_ext(name, ".conf")|| files_has_ext(name, ".ini") ||
           files_has_ext(name, ".log") || files_has_ext(name, ".json") ||
           files_has_ext(name, ".xml") || files_has_ext(name, ".csv") ||
           files_has_ext(name, ".py")  || files_has_ext(name, ".status");
}

static void files_parent_path(const char *path, char *out, int cap) {
    if (!out || cap <= 0) return;
    strncpy(out, (path && path[0]) ? path : "/", (size_t)(cap - 1));
    out[cap - 1] = '\0';
    int n = (int)strlen(out);
    while (n > 1 && out[n - 1] == '/') n--;
    while (n > 1 && out[n - 1] != '/') n--;
    if (n > 1) n--;
    out[n] = '\0';
    if (out[0] == '\0') { out[0] = '/'; out[1] = '\0'; }
}

static bool files_match_search(const char *name, const char *query) {
    if (!query || !query[0]) return true;
    if (!name) return false;
    for (int i = 0; name[i]; i++) {
        int j = 0;
        while (query[j] && name[i + j]) {
            char a = name[i + j];
            char b = query[j];
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
            if (a != b) break;
            j++;
        }
        if (!query[j]) return true;
    }
    return false;
}

static int files_grid_cols(int main_w) {
    int cols = (main_w - 16) / 104;
    if (cols < 2) cols = 2;
    if (cols > 8) cols = 8;
    return cols;
}

static int files_visible_index_to_raw(files_state_t *st, int vis_idx) {
    if (!st || !st->node || !st->node->readdir || vis_idx < 0) return -1;
    int seen = 0;
    for (int i = 0; i < 1000; i++) {
        vfs_node_t *ch = st->node->readdir(st->node, (uint32_t)i);
        if (!ch) break;
        if (!files_match_search(ch->name, st->search)) continue;
        if (seen == vis_idx) return i;
        seen++;
    }
    return -1;
}

static bool files_navigate(files_state_t *st, const char *target, bool push_back) {
    if (!st || !target || !target[0]) return false;
    vfs_node_t *n = vfs_resolve_path(target);
    if (!n || !(n->flags & VFS_DIRECTORY)) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Cannot open %s", target);
        return false;
    }
    if (push_back && st->path[0] && strcmp(st->path, target) != 0) {
        if (st->back_len >= FILES_HIST_MAX) {
            for (int i = 1; i < FILES_HIST_MAX; i++)
                memcpy(st->back[i - 1], st->back[i], sizeof(st->back[0]));
            st->back_len = FILES_HIST_MAX - 1;
        }
        strncpy(st->back[st->back_len], st->path, sizeof(st->back[0]) - 1);
        st->back[st->back_len][sizeof(st->back[0]) - 1] = '\0';
        st->back_len++;
        st->fwd_len = 0;
    }
    strncpy(st->path, target, sizeof(st->path) - 1);
    st->path[sizeof(st->path) - 1] = '\0';
    st->node = n;
    st->sel = 0;
    st->scroll_off = 0;
    st->selected_filename[0] = '\0';
    st->selected_is_deb = false;
    st->status_msg[0] = '\0';
    return true;
}

static void files_open_entry(wm_window_t *w, files_state_t *st, vfs_node_t *child) {
    if (!st || !child) return;
    if (strcmp(child->name, ".") == 0) return;
    if (strcmp(child->name, "..") == 0) {
        char parent[128];
        files_parent_path(st->path, parent, sizeof(parent));
        files_navigate(st, parent, true);
        wm_invalidate(w);
        return;
    }
    char full[192];
    path_join(full, sizeof(full), st->path, child->name);
    if (child->flags & VFS_DIRECTORY) {
        files_navigate(st, full, true);
    } else if (files_has_ext(child->name, ".deb")) {
        int rc = pkg_install_deb_file(full);
        if (rc == 0)
            snprintf(st->status_msg, sizeof(st->status_msg), "Installed: %s", child->name);
        else
            snprintf(st->status_msg, sizeof(st->status_msg), "Install failed (%d): %s", rc, child->name);
    } else if (files_is_html(child->name)) {
        char url[208];
        snprintf(url, sizeof(url), "file://%s", full);
        app_open_browser_url(url);
        snprintf(st->status_msg, sizeof(st->status_msg), "Opened in Browser: %s", child->name);
    } else if (files_is_audio(child->name)) {
        app_open_music_path(full);
        snprintf(st->status_msg, sizeof(st->status_msg), "Opened in Music: %s", child->name);
    } else if (files_is_video(child->name)) {
        app_open_video_path(full);
        snprintf(st->status_msg, sizeof(st->status_msg), "Opened in Video: %s", child->name);
    } else if (files_is_archive(child->name)) {
        app_open_archive_path(full);
        snprintf(st->status_msg, sizeof(st->status_msg), "Opened in Archive: %s", child->name);
    } else if (files_is_image(child->name)) {
        app_open_imageviewer_path(full);
        snprintf(st->status_msg, sizeof(st->status_msg), "Opened in Images: %s", child->name);
    } else if (files_is_text(child->name) || child->length <= 4096u) {
        app_open_editor_path(full);
        snprintf(st->status_msg, sizeof(st->status_msg), "Opened in Editor: %s", child->name);
    } else {
        snprintf(st->status_msg, sizeof(st->status_msg), "No application opens %s", child->name);
    }
    wm_invalidate(w);
}

/* A wg_menubar_t is the toolkit's routing + paint vehicle for dropdown menus.
 * The Files window keeps one with no tabs purely to host its context menu. */
static wg_menubar_t files_bar;
static wg_menu_t    files_ctx_menu;

/* The child directory entry shown on list row `row`, or NULL. */
static vfs_node_t *files_child_at(files_state_t *st, int row) {
    if (!st || !st->node || !st->node->readdir || row < 0) return NULL;
    /* Safety: verify row is within reasonable bounds */
    if (row > 1000) return NULL;
    return st->node->readdir(st->node, (uint32_t)row);
}

/* Re-resolve the directory after its entries changed and repaint. */
static void files_refresh(files_state_t *st, wm_window_t *w) {
    st->node = vfs_resolve_path(st->path);
    st->sel = 0;
    st->selected_filename[0] = '\0';
    st->selected_is_deb = false;
    wm_invalidate(w);
}

/* Create `name` in the open directory (novafs create hook, ramfs fallback).
 * Returns false when the inline editor should stay open for a retry. */
static bool files_commit_new(wm_window_t *w, files_state_t *st, const char *name) {
    if (!st->node) {
        snprintf(st->status_msg, sizeof(st->status_msg), "No directory open");
        return true;
    }
    if (!name || !name[0]) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Name cannot be empty");
        return false;
    }
    if (st->node->finddir && st->node->finddir(st->node, name)) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Already exists: %s", name);
        return false;
    }
    bool ok = false;
    if (st->node->create) {
        ok = (st->node->create(st->node, name, 0644) == 0);
    } else {
        ok = (ramfs_create_file(st->node, name) != NULL);
    }
    if (!ok) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Create failed: %s", name);
        return false;
    }
    files_refresh(st, w);
    snprintf(st->status_msg, sizeof(st->status_msg), "Created %s", name);
    return true;
}

/* Create a new subfolder `name` in the open directory. */
static bool files_commit_mkdir(wm_window_t *w, files_state_t *st, const char *name) {
    if (!st->node) {
        snprintf(st->status_msg, sizeof(st->status_msg), "No directory open");
        return true;
    }
    if (!name || !name[0]) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Folder name cannot be empty");
        return false;
    }
    if (st->node->finddir && st->node->finddir(st->node, name)) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Already exists: %s", name);
        return false;
    }
    bool ok = false;
    if (st->node->mkdir) {
        ok = (st->node->mkdir(st->node, name, 0755) == 0);
    } else {
        ok = (ramfs_create_dir(st->node, name) != NULL);
    }
    if (!ok) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Mkdir failed: %s", name);
        return false;
    }
    files_refresh(st, w);
    snprintf(st->status_msg, sizeof(st->status_msg), "Created folder %s", name);
    return true;
}

/* Rename the selected entry. No VFS rename hook exists, so copy the old entry
 * to the new name and unlink the original (which needs an unlink hook).
 * Returns false when the inline editor should stay open for a retry. */
static bool files_commit_rename(wm_window_t *w, files_state_t *st, const char *name) {
    vfs_node_t *child = files_child_at(st, st->sel);
    if (!child) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Nothing selected");
        return true;
    }
    if (!name || !name[0]) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Name cannot be empty");
        return false;
    }
    if (strcmp(name, child->name) == 0) return true;
    if (st->node->finddir && st->node->finddir(st->node, name)) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Already exists: %s", name);
        return false;
    }
    if (!st->node->unlink) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Rename not supported on this volume");
        return true;
    }
    if (!files_copy_into(st->node, name, child)) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Rename failed: %s", name);
        return true;
    }
    if (st->node->unlink(st->node, child->name) != 0) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Rename failed: %s", name);
        return true;
    }
    files_refresh(st, w);
    snprintf(st->status_msg, sizeof(st->status_msg), "Renamed to %s", name);
    return true;
}

/* Delete the selected entry (files only; deleting a folder is refused). */
static void files_commit_delete(wm_window_t *w, files_state_t *st) {
    vfs_node_t *child = files_child_at(st, st->sel);
    if (!child) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Nothing to delete");
        return;
    }
    if (child->flags & VFS_DIRECTORY) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Folders cannot be deleted");
        return;
    }
    if (!st->node->unlink) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Delete not supported on this volume");
        return;
    }
    if (st->node->unlink(st->node, child->name) != 0) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Delete failed: %s", child->name);
        return;
    }
    char gone[64];
    strncpy(gone, child->name, sizeof(gone) - 1);
    gone[sizeof(gone) - 1] = '\0';
    files_refresh(st, w);
    snprintf(st->status_msg, sizeof(st->status_msg), "Deleted %s", gone);
}

/* Arm the inline editor for the selected row, a new file, or a new folder. */
static void files_begin_edit_mode(wm_window_t *w, files_state_t *st, bool new_file, bool is_mkdir) {
    st->edit_new = new_file || is_mkdir;
    st->edit_mkdir = is_mkdir;
    st->editing = true;
    st->confirm_delete = false;
    st->edit_buf[0] = '\0';
    if (!st->edit_new) {
        vfs_node_t *child = files_child_at(st, st->sel);
        if (!child) {
            st->editing = false;
            snprintf(st->status_msg, sizeof(st->status_msg), "Select a file to rename");
            wm_invalidate(w);
            return;
        }
        strncpy(st->edit_buf, child->name, sizeof(st->edit_buf) - 1);
        st->edit_buf[sizeof(st->edit_buf) - 1] = '\0';
        snprintf(st->status_msg, sizeof(st->status_msg),
                 "Rename %s: Enter commits, Esc cancels", child->name);
    } else if (is_mkdir) {
        snprintf(st->status_msg, sizeof(st->status_msg),
                 "New folder: type a name, Enter creates");
    } else {
        snprintf(st->status_msg, sizeof(st->status_msg),
                 "New file: type a name, Enter creates");
    }
    wm_invalidate(w);
}

static void files_begin_edit(wm_window_t *w, files_state_t *st, bool new_file) {
    files_begin_edit_mode(w, st, new_file, false);
}

/* "name • type • size" for the selected row, for the properties line. */
static void files_properties(files_state_t *st, char *out, size_t cap) {
    if (!out || cap == 0) return;
    vfs_node_t *child = files_child_at(st, st->sel);
    if (!child) { out[0] = '\0'; return; }
    bool is_dir = (child->flags & VFS_DIRECTORY) != 0;
    const char *type = is_dir ? "Folder"
                    : (strstr(child->name, ".deb") ? "Debian Package" : "Document");
    char size[24];
    if (is_dir) {
        strcpy(size, "--");
    } else if (child->length >= 1024u * 1024u) {
        snprintf(size, sizeof(size), "%u MB", child->length / (1024u * 1024u));
    } else if (child->length >= 1024u) {
        snprintf(size, sizeof(size), "%u KB", child->length / 1024u);
    } else {
        snprintf(size, sizeof(size), "%u B", child->length);
    }
    snprintf(out, cap, "%s  |  %s  |  %s", child->name, type, size);
}

static void files_ctx_open(wg_widget_t *w, void *user) {
    (void)w;
    wm_window_t *win = (wm_window_t *)user;
    if (!win || !win->user) return;
    files_state_t *st = (files_state_t *)win->user;
    vfs_node_t *child = files_child_at(st, st->sel);
    if (!child) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Nothing selected");
        wm_invalidate(win);
        return;
    }
    files_open_entry(win, st, child);
}

static void files_ctx_rename(wg_widget_t *w, void *user) {
    (void)w;
    wm_window_t *win = (wm_window_t *)user;
    if (win && win->user) files_begin_edit(win, (files_state_t *)win->user, false);
}

static void files_ctx_delete(wg_widget_t *w, void *user) {
    (void)w;
    wm_window_t *win = (wm_window_t *)user;
    if (!win || !win->user) return;
    files_state_t *st = (files_state_t *)win->user;
    st->confirm_delete = true;
    snprintf(st->status_msg, sizeof(st->status_msg), "Press Enter to confirm delete");
    wm_invalidate(win);
}

static void files_ctx_copy_path(wg_widget_t *w, void *user) {
    (void)w;
    wm_window_t *win = (wm_window_t *)user;
    if (!win || !win->user) return;
    files_state_t *st = (files_state_t *)win->user;
    vfs_node_t *child = files_child_at(st, st->sel);
    if (!child) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Nothing selected");
        wm_invalidate(win);
        return;
    }
    char full[160];
    path_join(full, sizeof(full), st->path, child->name);
    clipboard_set_text(full);
    snprintf(st->status_msg, sizeof(st->status_msg), "Copied path: %s", full);
    wm_invalidate(win);
}

static char g_files_clip_path[192];
static bool g_files_clip_cut = false;

static void files_ctx_copy(wg_widget_t *w, void *user) {
    (void)w;
    wm_window_t *win = (wm_window_t *)user;
    if (!win || !win->user) return;
    files_state_t *st = (files_state_t *)win->user;
    vfs_node_t *child = files_child_at(st, st->sel);
    if (!child) return;
    path_join(g_files_clip_path, sizeof(g_files_clip_path), st->path, child->name);
    g_files_clip_cut = false;
    clipboard_set_text(g_files_clip_path);
    snprintf(st->status_msg, sizeof(st->status_msg), "Copied: %s", child->name);
    wm_invalidate(win);
}

static void files_ctx_cut(wg_widget_t *w, void *user) {
    (void)w;
    wm_window_t *win = (wm_window_t *)user;
    if (!win || !win->user) return;
    files_state_t *st = (files_state_t *)win->user;
    vfs_node_t *child = files_child_at(st, st->sel);
    if (!child) return;
    path_join(g_files_clip_path, sizeof(g_files_clip_path), st->path, child->name);
    g_files_clip_cut = true;
    snprintf(st->status_msg, sizeof(st->status_msg), "Cut: %s", child->name);
    wm_invalidate(win);
}

static void files_ctx_props(wg_widget_t *w, void *user) {
    (void)w;
    wm_window_t *win = (wm_window_t *)user;
    if (!win || !win->user) return;
    files_state_t *st = (files_state_t *)win->user;
    vfs_node_t *child = files_child_at(st, st->sel);
    if (!child) return;
    snprintf(st->status_msg, sizeof(st->status_msg), "%s  |  %s  |  %u B",
             child->name, (child->flags & VFS_DIRECTORY) ? "Folder" : "File",
             (unsigned)child->length);
    wm_invalidate(win);
}

static void files_ctx_toggle_view(wg_widget_t *w, void *user) {
    (void)w;
    wm_window_t *win = (wm_window_t *)user;
    if (!win || !win->user) return;
    files_state_t *st = (files_state_t *)win->user;
    st->grid_mode = !st->grid_mode;
    wm_invalidate(win);
}

static void files_ctx_refresh(wg_widget_t *w, void *user) {
    (void)w;
    wm_window_t *win = (wm_window_t *)user;
    if (!win || !win->user) return;
    files_state_t *st = (files_state_t *)win->user;
    files_navigate(st, st->path, false);
    snprintf(st->status_msg, sizeof(st->status_msg), "Refreshed %s", st->path);
    wm_invalidate(win);
}

static void files_ctx_new_folder(wg_widget_t *w, void *user) {
    (void)w;
    wm_window_t *win = (wm_window_t *)user;
    if (win && win->user) files_begin_edit(win, (files_state_t *)win->user, true);
}

static void files_ctx_new_file(wg_widget_t *w, void *user) {
    (void)w;
    wm_window_t *win = (wm_window_t *)user;
    if (!win || !win->user) return;
    files_state_t *st = (files_state_t *)win->user;
    vfs_node_t *dir = vfs_resolve_path(st->path);
    if (dir && dir->create) {
        (void)dir->create(dir, "new.txt", 0644);
        snprintf(st->status_msg, sizeof(st->status_msg), "Created new.txt");
    } else if (dir) {
        (void)ramfs_create_file(dir, "new.txt");
        snprintf(st->status_msg, sizeof(st->status_msg), "Created new.txt");
    }
    wm_invalidate(win);
}

static void files_ctx_paste(wg_widget_t *w, void *user) {
    (void)w;
    wm_window_t *win = (wm_window_t *)user;
    if (!win || !win->user) return;
    files_state_t *st = (files_state_t *)win->user;
    if (!g_files_clip_path[0]) {
        snprintf(st->status_msg, sizeof(st->status_msg), "Clipboard empty");
        wm_invalidate(win);
        return;
    }
    const char *base = strrchr(g_files_clip_path, '/');
    base = base ? base + 1 : g_files_clip_path;
    vfs_node_t *src = vfs_resolve_path(g_files_clip_path);
    vfs_node_t *dir = vfs_resolve_path(st->path);
    if (src && dir && !(src->flags & VFS_DIRECTORY)) {
        char dst_name[64];
        snprintf(dst_name, sizeof(dst_name), "%s", base);
        vfs_node_t *dst = NULL;
        if (dir->create && dir->create(dir, dst_name, 0644) == 0 && dir->finddir)
            dst = dir->finddir(dir, dst_name);
        else
            dst = ramfs_create_file(dir, dst_name);
        if (dst && dst->write && src->length > 0 && src->length <= 65536) {
            uint8_t *buf = (uint8_t *)kmalloc(src->length);
            if (buf) {
                uint32_t r = vfs_read(src, 0, src->length, buf);
                if (r > 0) vfs_write(dst, 0, r, buf);
                kfree(buf);
            }
        }
        if (g_files_clip_cut) {
            vfs_node_t *pdir = vfs_resolve_path(g_files_clip_path);
            (void)pdir;
            g_files_clip_path[0] = '\0';
            g_files_clip_cut = false;
        }
        snprintf(st->status_msg, sizeof(st->status_msg), "Pasted %s", dst_name);
    }
    wm_invalidate(win);
}

static void files_ctx_open_term(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    term_open_shell();
}

/* Open the right-click context menu for a file row at (x, y) screen coords. */
static void files_open_ctx(wm_window_t *w, int x, int y) {
    wg_menu_t *m = &files_ctx_menu;
    m->title = "File"; m->item_count = 0;
    m->items[m->item_count++] = (wg_menu_item_t){ "Open", NULL, false, false, true, NULL, files_ctx_open, w };
    m->items[m->item_count++] = (wg_menu_item_t){ "", NULL, true, false, true, NULL, NULL, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "Cut", NULL, false, false, true, NULL, files_ctx_cut, w };
    m->items[m->item_count++] = (wg_menu_item_t){ "Copy", NULL, false, false, true, NULL, files_ctx_copy, w };
    m->items[m->item_count++] = (wg_menu_item_t){ "Rename", NULL, false, false, true, NULL, files_ctx_rename, w };
    m->items[m->item_count++] = (wg_menu_item_t){ "Delete", NULL, false, false, true, NULL, files_ctx_delete, w };
    m->items[m->item_count++] = (wg_menu_item_t){ "", NULL, true, false, true, NULL, NULL, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "Copy Path", NULL, false, false, true, NULL, files_ctx_copy_path, w };
    m->items[m->item_count++] = (wg_menu_item_t){ "Properties", NULL, false, false, true, NULL, files_ctx_props, w };
    /* Keep g_active_bar NULL: the bar hosts no tabs, and the toolkit's
     * arrow-key tab switch divides by the tab count. */
    wg_menubar_activate(NULL);
    wg_menu_open(m, x, y);
    wm_invalidate(w);
}

/* Open the right-click context menu for empty background space in Files. */
static void files_open_bg_ctx(wm_window_t *w, int x, int y) {
    wg_menu_t *m = &files_ctx_menu;
    m->title = "Folder"; m->item_count = 0;
    m->items[m->item_count++] = (wg_menu_item_t){ "View: Toggle Icons/List", NULL, false, false, true, NULL, files_ctx_toggle_view, w };
    m->items[m->item_count++] = (wg_menu_item_t){ "Refresh", NULL, false, false, true, NULL, files_ctx_refresh, w };
    m->items[m->item_count++] = (wg_menu_item_t){ "", NULL, true, false, true, NULL, NULL, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "Paste", NULL, false, false, g_files_clip_path[0] != '\0', NULL, files_ctx_paste, w };
    m->items[m->item_count++] = (wg_menu_item_t){ "New Folder", NULL, false, false, true, NULL, files_ctx_new_folder, w };
    m->items[m->item_count++] = (wg_menu_item_t){ "New Text File", NULL, false, false, true, NULL, files_ctx_new_file, w };
    m->items[m->item_count++] = (wg_menu_item_t){ "", NULL, true, false, true, NULL, NULL, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "Open in Terminal", NULL, false, false, true, NULL, files_ctx_open_term, w };
    wg_menubar_activate(NULL);
    wg_menu_open(m, x, y);
    wm_invalidate(w);
}

static void files_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    files_state_t *st = (files_state_t *)w->user;
    if (!st) return;

    color_t bg_deep = TH_BG_DEEP;
    color_t surf    = TH_SURFACE;
    color_t surf_al = TH_SURFACE_ALT;
    color_t border  = TH_BORDER;
    color_t accent  = TH_ACCENT_PRIMARY;
    color_t txt     = TH_TEXT_PRIMARY;
    color_t muted   = TH_TEXT_SECONDARY;

    /* Base Window Background */
    surface_fill_rect(s, c, surf);

    /* Drop highlight while a drag-and-drop hovers over this window. */
    if (st->drop_highlight) {
        rect_t hl = { c->x + 2, c->y + 2, c->w - 4, c->h - 4 };
        surface_rounded_outline(s, &hl, 6, accent, 2);
    }

    /* 1. Header & Navigation Toolbar (y: 0 to 36) */
    rect_t hdr = { c->x, c->y, c->w, 36 };
    surface_fill_rect(s, &hdr, surf_al);
    surface_fill_rect(s, &(rect_t){ c->x, c->y + 35, c->w, 1 }, border);

    /* Nav icon buttons: Back, Forward, Up, Refresh */
    rect_t btn_back = { c->x + 8,  c->y + 6, 26, 24 };
    rect_t btn_fwd  = { c->x + 36, c->y + 6, 26, 24 };
    rect_t btn_up   = { c->x + 64, c->y + 6, 26, 24 };
    rect_t btn_ref  = { c->x + 92, c->y + 6, 26, 24 };

    surface_rounded_fill(s, &btn_back, 5, st->hover_btn == 1 ? ui_mix(surf_al, accent, 26) : surf);
    surface_rounded_outline(s, &btn_back, 5, st->hover_btn == 1 ? accent : border, 1);
    ui_draw_nav_icon(s, &btn_back, 0, st->back_len > 0 ? (st->hover_btn == 1 ? txt : accent) : TH_TEXT_MUTED);

    surface_rounded_fill(s, &btn_fwd, 5, st->hover_btn == 9 ? ui_mix(surf_al, accent, 26) : surf);
    surface_rounded_outline(s, &btn_fwd, 5, st->hover_btn == 9 ? accent : border, 1);
    ui_draw_nav_icon(s, &btn_fwd, 5, st->fwd_len > 0 ? (st->hover_btn == 9 ? txt : accent) : TH_TEXT_MUTED);

    surface_rounded_fill(s, &btn_up, 5, st->hover_btn == 2 ? ui_mix(surf_al, accent, 26) : surf);
    surface_rounded_outline(s, &btn_up, 5, st->hover_btn == 2 ? accent : border, 1);
    ui_draw_nav_icon(s, &btn_up, 1, strcmp(st->path, "/") != 0 ? (st->hover_btn == 2 ? txt : accent) : TH_TEXT_MUTED);

    surface_rounded_fill(s, &btn_ref, 5, st->hover_btn == 3 ? ui_mix(surf_al, accent, 26) : surf);
    surface_rounded_outline(s, &btn_ref, 5, st->hover_btn == 3 ? accent : border, 1);
    ui_draw_nav_icon(s, &btn_ref, 2, st->hover_btn == 3 ? txt : TH_TERM_OK);

    /* Right controls: List/Grid toggle + optional Install .deb */
    int right_edge = c->x + c->w - 8;
    rect_t btn_inst = { 0, 0, 0, 0 };
    if (st->selected_is_deb) {
        btn_inst = (rect_t){ right_edge - 88, c->y + 6, 88, 24 };
        right_edge = btn_inst.x - 6;
        bool hot = (st->hover_btn == 8);
        surface_rounded_fill(s, &btn_inst, 5, hot ? ui_mix(ui_theme.success, RGB(0xFF, 0xFF, 0xFF), 15) : ui_theme.success);
        int iw = text_width(font_bold(), "Install .deb");
        text_draw(s, font_bold(), btn_inst.x + (btn_inst.w - iw) / 2, btn_inst.y + 5,
                  "Install .deb", RGB(0xFF, 0xFF, 0xFF));
    }
    rect_t btn_view = { right_edge - 28, c->y + 6, 28, 24 };
    right_edge = btn_view.x - 6;
    surface_rounded_fill(s, &btn_view, 5, st->hover_btn == 10 ? ui_mix(surf_al, accent, 26) : surf);
    surface_rounded_outline(s, &btn_view, 5, st->hover_btn == 10 ? accent : border, 1);
    ui_draw_nav_icon(s, &btn_view, st->grid_mode ? 7 : 6, accent);

    /* Clickable Breadcrumb Path Bar */
    int search_w = (c->w >= 540) ? 132 : 96;
    int path_x = c->x + 124;
    int path_w = (right_edge - search_w - 6) - path_x;
    if (path_w < 80) {
        search_w = 0;
        path_w = right_edge - path_x;
        if (path_w < 60) path_w = 60;
    }
    rect_t pathbar = { path_x, c->y + 6, path_w, 24 };
    surface_rounded_fill(s, &pathbar, 6, bg_deep);
    surface_rounded_outline(s, &pathbar, 6, border, 1);

    /* Render clickable breadcrumb segments separated by crisp > chevrons */
    {
        int bx = pathbar.x + 8;
        int by = pathbar.y + 5;
        int bmax = pathbar.x + pathbar.w - 8;
        if (strcmp(st->path, "/") == 0) {
            text_draw(s, font_bold(), bx, by, "/", accent);
        } else {
            text_draw(s, font_bold(), bx, by, "/", muted);
            bx += text_width(font_bold(), "/") + 4;
            const char *p = st->path;
            while (*p == '/') p++;
            while (*p && bx < bmax - 16) {
                char seg[40];
                int sn = 0;
                while (*p && *p != '/' && sn < (int)sizeof(seg) - 1)
                    seg[sn++] = *p++;
                seg[sn] = '\0';
                while (*p == '/') p++;
                bool is_last = (*p == '\0');
                int sw = text_width(is_last ? font_bold() : font_ui(), seg);
                if (bx + sw > bmax) {
                    text_draw_fit(s, is_last ? font_bold() : font_ui(), bx, by, seg, bmax - bx,
                                  is_last ? txt : muted);
                    break;
                }
                if (is_last) {
                    rect_t pill = { bx - 3, pathbar.y + 3, sw + 6, 18 };
                    surface_rounded_fill(s, &pill, 4, ui_mix(surf, accent, 22));
                    text_draw(s, font_bold(), bx, by, seg, accent);
                } else {
                    text_draw(s, font_ui(), bx, by, seg, muted);
                }
                bx += sw + 5;
                if (!is_last && bx < bmax - 10) {
                    int cy = pathbar.y + 12;
                    ui_draw_seg(s, bx, cy - 3, bx + 3, cy, TH_TEXT_MUTED);
                    ui_draw_seg(s, bx + 3, cy, bx, cy + 3, TH_TEXT_MUTED);
                    bx += 8;
                }
            }
        }
    }

    /* Search filter input box */
    if (search_w > 0) {
        rect_t sbox = { right_edge - search_w, c->y + 6, search_w, 24 };
        surface_rounded_fill(s, &sbox, 6, bg_deep);
        surface_rounded_outline(s, &sbox, 6, st->search_focused ? accent : border, 1);
        /* Mini magnifying glass icon */
        surface_rounded_outline(s, &(rect_t){ sbox.x + 7, sbox.y + 7, 7, 7 }, 3,
                                st->search_focused ? accent : TH_TEXT_MUTED, 1);
        ui_draw_seg(s, sbox.x + 13, sbox.y + 13, sbox.x + 16, sbox.y + 16,
                    st->search_focused ? accent : TH_TEXT_MUTED);
        bool has_q = (st->search[0] != '\0');
        text_draw_fit(s, font_ui(), sbox.x + 20, sbox.y + 5,
                      has_q ? st->search : "Filter...", sbox.w - 26,
                      has_q ? txt : TH_TEXT_MUTED);
        if (st->search_focused && (timer_get_ms() / 500) % 2 == 0) {
            int cx = sbox.x + 20 + text_width(font_ui(), st->search);
            if (cx < sbox.x + sbox.w - 4)
                surface_fill_rect(s, &(rect_t){ cx, sbox.y + 5, 2, 14 }, accent);
        }
    }

    /* 1b. CRUD Toolbar (y: 36 to 66): New File / New Dir / Rename / Delete */
    rect_t toolbar = { c->x, c->y + 36, c->w, FILES_TOOL_H };
    surface_fill_rect(s, &toolbar, ui_mix(surf, surf_al, 45));
    surface_fill_rect(s, &(rect_t){ c->x, c->y + 66, c->w, 1 }, border);

    int tb_main_x = c->x + 140;
    vfs_node_t *tb_sel = files_child_at(st, st->sel);
    bool tb_has_file = (tb_sel != NULL) && !(tb_sel->flags & VFS_DIRECTORY);
    bool tb_has_any = (tb_sel != NULL);

    rect_t btn_new = { tb_main_x + 8,   c->y + 40, FILES_BTN_W, FILES_BTN_H };
    rect_t btn_dir = { tb_main_x + 82,  c->y + 40, FILES_BTN_W, FILES_BTN_H };
    rect_t btn_ren = { tb_main_x + 156, c->y + 40, FILES_BTN_W, FILES_BTN_H };
    rect_t btn_del = { tb_main_x + 230, c->y + 40, FILES_BTN_W, FILES_BTN_H };

    surface_rounded_fill(s, &btn_new, 5, st->hover_btn == 4 ? ui_mix(surf_al, TH_TEXT_PRIMARY, 10) : surf_al);
    surface_rounded_outline(s, &btn_new, 5, border, 1);
    text_draw(s, font_ui(), btn_new.x + (btn_new.w - text_width(font_ui(), "+ File")) / 2,
              btn_new.y + 4, "+ File", txt);

    surface_rounded_fill(s, &btn_dir, 5, st->hover_btn == 5 ? ui_mix(surf_al, accent, 24) : surf_al);
    surface_rounded_outline(s, &btn_dir, 5, st->hover_btn == 5 ? accent : border, 1);
    ui_draw_nav_icon(s, &btn_dir, 3, accent);
    text_draw(s, font_bold(), btn_dir.x + 20, btn_dir.y + 4, "Folder", accent);

    surface_rounded_fill(s, &btn_ren, 5,
                         tb_has_file ? (st->hover_btn == 6 ? ui_mix(surf_al, RGB(0xF5, 0x9E, 0x0B), 22) : surf_al)
                                     : surf);
    surface_rounded_outline(s, &btn_ren, 5,
                            tb_has_file ? (st->hover_btn == 6 ? RGB(0xF5, 0x9E, 0x0B) : border) : border, 1);
    text_draw(s, font_bold(), btn_ren.x + (btn_ren.w - text_width(font_bold(), "Rename")) / 2,
              btn_ren.y + 4, "Rename", tb_has_file ? RGB(0xF5, 0x9E, 0x0B) : TH_TEXT_MUTED);

    bool del_armed = st->confirm_delete;
    surface_rounded_fill(s, &btn_del, 5,
                         del_armed ? ui_mix(surf, TH_TERM_ERR, 30)
                                   : (tb_has_any ? (st->hover_btn == 7 ? ui_mix(surf_al, TH_TERM_ERR, 22) : surf_al)
                                                 : surf));
    surface_rounded_outline(s, &btn_del, 5,
                            del_armed ? TH_TERM_ERR : (tb_has_any && st->hover_btn == 7 ? TH_TERM_ERR : border), 1);
    ui_draw_nav_icon(s, &btn_del, 4, (del_armed || tb_has_any) ? TH_TERM_ERR : TH_TEXT_MUTED);
    text_draw(s, font_bold(), btn_del.x + 19, btn_del.y + 4, "Delete",
              (del_armed || tb_has_any) ? TH_TERM_ERR : TH_TEXT_MUTED);

    /* Properties line for the selection, right-aligned past the buttons. */
    char props[96];
    files_properties(st, props, sizeof(props));
    if (props[0]) {
        int px = c->x + c->w - 12 - text_width(font_mono(), props);
        if (px >= btn_del.x + btn_del.w + 16)
            text_draw(s, font_mono(), px, c->y + 45, props, muted);
    }

    /* 2. Left Places / Bookmarks Sidebar (Width: 140px) */
    int sb_w = 140;
    rect_t sidebar = { c->x, c->y + 67, sb_w, c->h - 91 };
    surface_fill_rect(s, &sidebar, ui_mix(bg_deep, surf, 45));
    surface_fill_rect(s, &(rect_t){ c->x + sb_w - 1, c->y + 67, 1, c->h - 91 }, border);

    text_draw(s, font_bold(), c->x + 12, c->y + 76, "PLACES", TH_TEXT_MUTED);

    int s_y = c->y + 96;
    for (int i = 0; i < FILE_PLACES_COUNT; i++) {
        rect_t item = { c->x + 6, s_y, sb_w - 13, 26 };
        bool active = (strcmp(st->path, file_places[i].path) == 0);
        bool hovered = (st->hover_place == i);
        if (active) {
            surface_rounded_fill(s, &item, 6, ui_mix(surf_al, accent, 24));
            surface_rounded_outline(s, &item, 6, ui_mix(border, accent, 65), 1);
            surface_rounded_fill(s, &(rect_t){ item.x, item.y + 5, 3, item.h - 10 }, 1, accent);
        } else if (hovered) {
            surface_rounded_fill(s, &item, 6, ui_mix(surf, surf_al, 85));
        }

        /* Crisp mini vector icon */
        ui_draw_place_icon(s, item.x + 10, item.y + 7, i,
                           active ? file_places[i].color : ui_mix(muted, file_places[i].color, 55));

        text_draw(s, active ? font_bold() : font_ui(), item.x + 28, item.y + 6,
                  file_places[i].name, active ? txt : muted);

        s_y += 30;
    }

    /* 3. Main File List / Grid View */
    int main_x = c->x + sb_w;
    int main_w = c->w - sb_w;
    int main_y = c->y + 67;
    int main_h = c->h - 91;

    if (!st->grid_mode) {
        /* Column Header */
        rect_t list_hdr = { main_x, main_y, main_w, 22 };
        surface_fill_rect(s, &list_hdr, surf_al);
        surface_fill_rect(s, &(rect_t){ main_x, main_y + 21, main_w, 1 }, border);
        text_draw(s, font_bold(), main_x + 34, main_y + 4, "Name", muted);
        text_draw(s, font_bold(), main_x + main_w - 190, main_y + 4, "Type", muted);
        int shw = text_width(font_bold(), "Size");
        text_draw(s, font_bold(), main_x + main_w - 14 - shw, main_y + 4, "Size", muted);
    }

    if (!st->node) {
        text_draw(s, font_ui(), main_x + 20, main_y + 36, "Cannot open directory", TH_TERM_ERR);
        return;
    }

    int row_y = main_y + 25;
    int row_h = 24;
    int max_rows = (main_h - 29) / row_h;
    if (max_rows < 1) max_rows = 1;
    int shown = 0;
    int total_files = 0;
    int match_idx = 0;
    uint32_t sel_size = 0;
    bool sel_is_dir = false;
    bool sel_found = false;
    int g_cols = files_grid_cols(main_w);
    int g_cell_w = (main_w - 16) / g_cols;
    int g_cell_h = 68;
    int g_max_rows = (main_h - 14) / g_cell_h;
    if (g_max_rows < 1) g_max_rows = 1;
    int g_max_items = g_cols * g_max_rows;

    if (st->scroll_off < 0) st->scroll_off = 0;
    bool in_dev = (strcmp(st->path, "/dev") == 0);

    for (int i = 0; st->node && st->node->readdir && i < 1000; i++) {
        vfs_node_t *child = st->node->readdir(st->node, (uint32_t)i);
        if (!child) break;
        total_files++;

        bool is_sel = (i == st->sel);
        if (is_sel) {
            strncpy(st->selected_filename, child->name, sizeof(st->selected_filename) - 1);
            st->selected_filename[sizeof(st->selected_filename) - 1] = '\0';
            st->selected_is_deb = files_has_ext(child->name, ".deb");
            sel_size = child->length;
            sel_is_dir = (child->flags & VFS_DIRECTORY) != 0;
            sel_found = true;
        }

        if (!files_match_search(child->name, st->search)) continue;
        int cur_match = match_idx++;
        if (cur_match < st->scroll_off) continue;

        bool is_dir   = (child->flags & VFS_DIRECTORY) != 0;
        bool is_deb   = (!is_dir && files_has_ext(child->name, ".deb"));
        bool is_html  = (!is_dir && files_is_html(child->name));
        bool is_audio = (!is_dir && files_is_audio(child->name));
        bool is_video = (!is_dir && files_is_video(child->name));
        bool is_arch  = (!is_dir && files_is_archive(child->name));
        bool is_img   = (!is_dir && !is_video && files_is_image(child->name));
        bool is_txt   = (!is_dir && files_is_text(child->name));
        bool is_dev   = (!is_dir && in_dev);
        bool is_exec  = (!is_dir && !is_deb && !is_html && !is_audio && !is_video &&
                         !is_arch && !is_img && !is_txt && !is_dev &&
                         (strcmp(st->path, "/bin") == 0 || strcmp(st->path, "/nova/apps") == 0));

        color_t name_color = is_deb   ? RGB(0xF8, 0x71, 0x71)
                           : is_dir   ? RGB(0xFB, 0xBF, 0x24)
                           : is_html  ? RGB(0xFB, 0x92, 0x3C)
                           : is_audio ? RGB(0x38, 0xBD, 0xF8)
                           : is_video ? RGB(0xC0, 0x84, 0xFC)
                           : is_arch  ? RGB(0xFB, 0x92, 0x3C)
                           : is_img   ? RGB(0xC0, 0x84, 0xFC)
                           : is_dev   ? RGB(0xA7, 0x8B, 0xFA)
                           : is_exec  ? RGB(0x4A, 0xDE, 0x80)
                           : txt;
        if (!ui_theme_dark && !is_sel) {
            name_color = is_deb   ? RGB(0xB9, 0x1C, 0x1C)
                       : is_dir   ? RGB(0xB4, 0x53, 0x09)
                       : is_html  ? RGB(0xC2, 0x41, 0x0C)
                       : is_audio ? RGB(0x02, 0x84, 0xC7)
                       : is_video ? RGB(0x7E, 0x22, 0xCE)
                       : is_arch  ? RGB(0xC2, 0x41, 0x0C)
                       : is_img   ? RGB(0x7E, 0x22, 0xCE)
                       : is_dev   ? RGB(0x6D, 0x28, 0xD9)
                       : is_exec  ? RGB(0x15, 0x80, 0x3D)
                       : txt;
        }

        if (st->grid_mode) {
            if (shown < g_max_items) {
                int gc = shown % g_cols;
                int gr = shown / g_cols;
                rect_t tile = { main_x + 8 + gc * g_cell_w + 3,
                                main_y + 8 + gr * g_cell_h + 2,
                                g_cell_w - 6, g_cell_h - 6 };
                if (is_sel) {
                    surface_rounded_fill(s, &tile, 7, ui_mix(surf_al, accent, 26));
                    surface_rounded_outline(s, &tile, 7, accent, 1);
                } else if (shown == st->hover_row) {
                    surface_rounded_fill(s, &tile, 7, ui_mix(surf, surf_al, 85));
                } else {
                    surface_rounded_fill(s, &tile, 7, ui_mix(surf, surf_al, 32));
                }
                /* Icon tile centered at top */
                rect_t badge = { tile.x + (tile.w - 30) / 2, tile.y + 7, 30, 26 };
                surface_rounded_fill(s, &badge, 6, ui_mix(bg_deep, name_color, 18));
                ui_draw_filetype_icon(s, badge.x + 8, badge.y + 5,
                                      is_dir, is_deb || is_arch, is_html, is_img || is_video,
                                      is_txt || is_audio, is_dev, is_exec);
                text_draw_fit(s, is_sel ? font_bold() : font_ui(),
                              tile.x + 6, tile.y + 39, child->name, tile.w - 12, name_color);
                shown++;
            }
            continue;
        }

        if (shown < max_rows) {
            rect_t row_r = { main_x + 4, row_y - 1, main_w - 8, row_h };
            if (is_sel) {
                surface_rounded_fill(s, &row_r, 5, ui_mix(surf_al, accent, 26));
                surface_rounded_outline(s, &row_r, 5, accent, 1);
            } else if (shown == st->hover_row) {
                surface_rounded_fill(s, &row_r, 5, ui_mix(surf, surf_al, 85));
            } else if ((shown & 1) == 1) {
                surface_fill_rect(s, &(rect_t){ main_x + 2, row_y - 1, main_w - 4, row_h },
                                  ui_mix(surf, surf_al, 35));
            }

            ui_draw_filetype_icon(s, main_x + 12, row_y + 3,
                                  is_dir, is_deb || is_arch, is_html, is_img || is_video,
                                  is_txt || is_audio, is_dev, is_exec);

            /* Filename (swapped for an inline field while renaming this row) */
            bool row_editing = st->editing && !st->edit_new && i == st->sel;
            if (!row_editing) {
                int max_nw = main_w - 234;
                if (max_nw < 40) max_nw = 40;
                text_draw_fit(s, is_sel ? font_bold() : font_ui(), main_x + 34, row_y + 4,
                              child->name, max_nw, name_color);
            }

            /* File Type String */
            const char *type_str = is_dir   ? "Folder"
                                 : is_deb   ? "Debian Pkg"
                                 : is_html  ? "Web Page"
                                 : is_audio ? "Audio"
                                 : is_video ? "Video"
                                 : is_arch  ? "Archive"
                                 : is_img   ? "Image"
                                 : is_dev   ? "Device"
                                 : is_exec  ? "Executable"
                                 : is_txt   ? "Text / Code"
                                 : "File";
            text_draw(s, font_ui(), main_x + main_w - 190, row_y + 4, type_str, muted);

            /* Right-aligned integer human-readable Size String */
            char sizebuf[32];
            if (!is_dir) {
                if (child->length >= 1024U * 1024U)
                    snprintf(sizebuf, sizeof(sizebuf), "%u MB", child->length / (1024U * 1024U));
                else if (child->length >= 1024U)
                    snprintf(sizebuf, sizeof(sizebuf), "%u KB", child->length / 1024U);
                else
                    snprintf(sizebuf, sizeof(sizebuf), "%u B", child->length);
            } else {
                strcpy(sizebuf, "--");
            }
            int sw = text_width(font_mono(), sizebuf);
            text_draw(s, font_mono(), main_x + main_w - 14 - sw, row_y + 4, sizebuf, muted);

            /* Inline rename field over this row */
            if (row_editing) {
                int fw = main_w - 234;
                if (fw < 60) fw = 60;
                rect_t fld = { main_x + 32, row_y + 1, fw, 20 };
                surface_rounded_fill(s, &fld, 4, bg_deep);
                surface_rounded_outline(s, &fld, 4, accent, 1);
                text_draw(s, font_mono(), fld.x + 6, fld.y + 3, st->edit_buf, txt);
                if ((timer_get_ms() / 500) % 2 == 0) {
                    rect_t crt = { fld.x + 6 + text_width(font_mono(), st->edit_buf),
                                   fld.y + 4, 2, fld.h - 8 };
                    surface_fill_rect(s, &crt, accent);
                }
            }

            row_y += row_h;
            shown++;
        }
    }

    if (total_files == 0) {
        text_draw(s, font_ui(), main_x + 20, main_y + 38, "(Folder is empty)", TH_TEXT_MUTED);
    } else if (match_idx == 0) {
        text_draw(s, font_ui(), main_x + 20, main_y + 38, "(No matching files)", TH_TEXT_MUTED);
    }

    /* Inline "New File" / "New Folder" entry */
    if (st->editing && st->edit_new && row_y + 24 < c->y + c->h - 30) {
        rect_t hl = { main_x + 4, row_y - 1, main_w - 8, row_h };
        surface_rounded_fill(s, &hl, 5, ui_mix(surf_al, accent, 22));
        surface_rounded_outline(s, &hl, 5, accent, 1);
        int fw = main_w - 234;
        if (fw < 60) fw = 60;
        rect_t fld = { main_x + 32, row_y + 1, fw, 20 };
        surface_rounded_fill(s, &fld, 4, bg_deep);
        surface_rounded_outline(s, &fld, 4, accent, 1);
        bool typed = st->edit_buf[0] != '\0';
        const char *ph = st->edit_mkdir ? "(new folder name)" : "(new file name)";
        text_draw(s, font_mono(), fld.x + 6, fld.y + 3,
                  typed ? st->edit_buf : ph, typed ? txt : TH_TEXT_MUTED);
        if ((timer_get_ms() / 500) % 2 == 0) {
            rect_t crt = { fld.x + 6 + text_width(font_mono(),
                               typed ? st->edit_buf : ph),
                           fld.y + 4, 2, fld.h - 8 };
            surface_fill_rect(s, &crt, accent);
        }
    }

    /* 4. Footer & Status Bar */
    rect_t footer = { c->x, c->y + c->h - 24, c->w, 24 };
    surface_fill_rect(s, &footer, surf_al);
    surface_fill_rect(s, &(rect_t){ c->x, c->y + c->h - 24, c->w, 1 }, border);

    char left_buf[160];
    if (st->status_msg[0] != '\0') {
        ui_strcpy(left_buf, sizeof(left_buf), st->status_msg);
        text_draw_fit(s, font_bold(), c->x + 12, footer.y + 5, left_buf, c->w - 110,
                      st->confirm_delete ? TH_TERM_ERR : TH_TERM_OK);
    } else if (sel_found && st->selected_filename[0]) {
        char sz[24];
        if (sel_is_dir) strcpy(sz, "dir");
        else if (sel_size >= 1024U * 1024U) snprintf(sz, sizeof(sz), "%u MB", sel_size / (1024U * 1024U));
        else if (sel_size >= 1024U) snprintf(sz, sizeof(sz), "%u KB", sel_size / 1024U);
        else snprintf(sz, sizeof(sz), "%u B", sel_size);
        snprintf(left_buf, sizeof(left_buf), "%d items | Selected: %s (%s)",
                 total_files, st->selected_filename, sz);
        text_draw_fit(s, font_ui(), c->x + 12, footer.y + 5, left_buf, c->w - 24, muted);
    } else {
        snprintf(left_buf, sizeof(left_buf), "%d items", total_files);
        text_draw(s, font_ui(), c->x + 12, footer.y + 5, left_buf, muted);
    }

    if (st->status_msg[0] != '\0') {
        char count_str[32];
        snprintf(count_str, sizeof(count_str), "%d items", total_files);
        int cw = text_width(font_ui(), count_str);
        text_draw(s, font_ui(), c->x + c->w - 12 - cw, footer.y + 5, count_str, muted);
    }
}

static bool files_event(wm_window_t *w, const gui_event_t *e) {
    files_state_t *st = (files_state_t *)w->user;
    if (!st || !e) return false;
    rect_t c;
    wm_client_screen_rect(w, &c);

    /* The right-click context menu (or an inline edit) owns input while open.
     * The desktop routes menu events first when this window hosts the bar;
     * this is the fallback for when no other bar is installed. */
    if (wg_menu_any_open() && wg_menubar_event(&files_bar, e)) {
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_MOUSE_MOVE) {
        int mx = e->x, my = e->y;
        int hb = 0, hp = -1, hr = -1;
        rect_t btn_back = { c.x + 8,  c.y + 6, 26, 24 };
        rect_t btn_fwd  = { c.x + 36, c.y + 6, 26, 24 };
        rect_t btn_up   = { c.x + 64, c.y + 6, 26, 24 };
        rect_t btn_ref  = { c.x + 92, c.y + 6, 26, 24 };
        int right_edge = c.x + c.w - 8;
        rect_t btn_inst = { 0, 0, 0, 0 };
        if (st->selected_is_deb) {
            btn_inst = (rect_t){ right_edge - 88, c.y + 6, 88, 24 };
            right_edge = btn_inst.x - 6;
        }
        rect_t btn_view = { right_edge - 28, c.y + 6, 28, 24 };
        int tmx = c.x + 148;
        rect_t btn_new  = { tmx, c.y + 40, FILES_BTN_W, FILES_BTN_H };
        rect_t btn_dir  = { tmx + 74, c.y + 40, FILES_BTN_W, FILES_BTN_H };
        rect_t btn_ren  = { tmx + 148, c.y + 40, FILES_BTN_W, FILES_BTN_H };
        rect_t btn_del  = { tmx + 222, c.y + 40, FILES_BTN_W, FILES_BTN_H };
        if (rect_contains_point(&btn_back, mx, my)) hb = 1;
        else if (rect_contains_point(&btn_fwd, mx, my)) hb = 9;
        else if (rect_contains_point(&btn_up, mx, my)) hb = 2;
        else if (rect_contains_point(&btn_ref, mx, my)) hb = 3;
        else if (rect_contains_point(&btn_view, mx, my)) hb = 10;
        else if (rect_contains_point(&btn_new, mx, my)) hb = 4;
        else if (rect_contains_point(&btn_dir, mx, my)) hb = 5;
        else if (rect_contains_point(&btn_ren, mx, my)) hb = 6;
        else if (rect_contains_point(&btn_del, mx, my)) hb = 7;
        else if (btn_inst.w > 0 && rect_contains_point(&btn_inst, mx, my)) hb = 8;

        if (mx >= c.x && mx < c.x + 140 && my >= c.y + 96 && my < c.y + 96 + FILE_PLACES_COUNT * 30) {
            hp = (my - (c.y + 96)) / 30;
            if (hp < 0 || hp >= FILE_PLACES_COUNT) hp = -1;
        }
        int main_x = c.x + 140;
        int main_w = c.w - 140;
        if (st->grid_mode) {
            int g_cols = files_grid_cols(main_w);
            int g_cell_w = (main_w - 16) / g_cols;
            int g_cell_h = 68;
            if (mx >= main_x + 8 && mx < c.x + c.w - 8 && my >= c.y + 75 && my < c.y + c.h - 24) {
                int gc = (mx - (main_x + 8)) / g_cell_w;
                int gr = (my - (c.y + 75)) / g_cell_h;
                if (gc >= 0 && gc < g_cols && gr >= 0) hr = gr * g_cols + gc;
            }
        } else {
            int list_y0 = c.y + 67 + 25;
            if (mx >= main_x && mx < c.x + c.w && my >= list_y0 && my < c.y + c.h - 24) {
                hr = (my - list_y0) / 24;
            }
        }
        if (hb != st->hover_btn || hp != st->hover_place || hr != st->hover_row) {
            st->hover_btn = hb;
            st->hover_place = hp;
            st->hover_row = hr;
            wm_invalidate(w);
        }
        return false;
    }

    if (e->type == EV_MOUSE_DOWN) {
        int mx = e->x, my = e->y;

        /* A click anywhere cancels an inline edit or an armed delete. */
        st->confirm_delete = false;
        st->search_focused = false;
        if (st->editing) {
            st->editing = false;
            snprintf(st->status_msg, sizeof(st->status_msg),
                     st->edit_new ? "New file cancelled" : "Rename cancelled");
            wm_invalidate(w);
        }

        int right_edge = c.x + c.w - 8;
        rect_t btn_inst = { 0, 0, 0, 0 };
        if (st->selected_is_deb) {
            btn_inst = (rect_t){ right_edge - 88, c.y + 6, 88, 24 };
            right_edge = btn_inst.x - 6;
        }
        rect_t btn_view = { right_edge - 28, c.y + 6, 28, 24 };
        right_edge = btn_view.x - 6;
        int search_w = (c.w >= 540) ? 132 : 96;
        int path_x = c.x + 124;
        int path_w = (right_edge - search_w - 6) - path_x;
        if (path_w < 80) {
            search_w = 0;
            path_w = right_edge - path_x;
            if (path_w < 60) path_w = 60;
        }
        rect_t pathbar = { path_x, c.y + 6, path_w, 24 };

        /* Right click on a file row/tile: select it and open its context menu. */
        if (e->button == 1) {
            int rmx = c.x + 140;
            int vis = -1;
            if (st->grid_mode) {
                int main_w = c.w - 140;
                int g_cols = files_grid_cols(main_w);
                int g_cell_w = (main_w - 16) / g_cols;
                int g_cell_h = 68;
                if (mx >= rmx + 8 && mx < c.x + c.w - 8 && my >= c.y + 75 && my < c.y + c.h - 24) {
                    int gc = (mx - (rmx + 8)) / g_cell_w;
                    int gr = (my - (c.y + 75)) / g_cell_h;
                    if (gc >= 0 && gc < g_cols && gr >= 0) vis = st->scroll_off + gr * g_cols + gc;
                }
            } else {
                int rly = c.y + 66 + 26;
                if (mx >= rmx && mx < c.x + c.w && my >= rly && my < c.y + c.h - 24)
                    vis = st->scroll_off + (my - rly) / 24;
            }
            int raw = files_visible_index_to_raw(st, vis);
            if (raw >= 0) {
                st->sel = raw;
                files_open_ctx(w, mx, my);
                return true;
            }
            files_open_bg_ctx(w, mx, my);
            return true;
        }

        /* Click on "Back" button */
        if (mx >= c.x + 8 && mx < c.x + 34 && my >= c.y + 6 && my <= c.y + 30) {
            if (st->back_len > 0) {
                if (st->fwd_len < FILES_HIST_MAX) {
                    strncpy(st->fwd[st->fwd_len], st->path, sizeof(st->fwd[0]) - 1);
                    st->fwd[st->fwd_len][sizeof(st->fwd[0]) - 1] = '\0';
                    st->fwd_len++;
                }
                st->back_len--;
                char prev[128];
                strncpy(prev, st->back[st->back_len], sizeof(prev) - 1);
                prev[sizeof(prev) - 1] = '\0';
                files_navigate(st, prev, false);
                wm_invalidate(w);
            }
            return true;
        }

        /* Click on "Forward" button */
        if (mx >= c.x + 36 && mx < c.x + 62 && my >= c.y + 6 && my <= c.y + 30) {
            if (st->fwd_len > 0) {
                if (st->back_len < FILES_HIST_MAX) {
                    strncpy(st->back[st->back_len], st->path, sizeof(st->back[0]) - 1);
                    st->back[st->back_len][sizeof(st->back[0]) - 1] = '\0';
                    st->back_len++;
                }
                st->fwd_len--;
                char nxt[128];
                strncpy(nxt, st->fwd[st->fwd_len], sizeof(nxt) - 1);
                nxt[sizeof(nxt) - 1] = '\0';
                files_navigate(st, nxt, false);
                wm_invalidate(w);
            }
            return true;
        }

        /* Click on "Up" button */
        if (mx >= c.x + 64 && mx < c.x + 90 && my >= c.y + 6 && my <= c.y + 30) {
            char parent[128];
            files_parent_path(st->path, parent, sizeof(parent));
            files_navigate(st, parent, true);
            wm_invalidate(w);
            return true;
        }

        /* Click on Refresh button */
        if (mx >= c.x + 92 && mx < c.x + 118 && my >= c.y + 6 && my <= c.y + 30) {
            st->node = vfs_resolve_path(st->path);
            st->status_msg[0] = '\0';
            wm_invalidate(w);
            return true;
        }

        /* Click on List/Grid view toggle */
        if (rect_contains_point(&btn_view, mx, my)) {
            st->grid_mode = !st->grid_mode;
            st->scroll_off = 0;
            sound_play_click();
            wm_invalidate(w);
            return true;
        }

        /* Click on Search box */
        if (search_w > 0) {
            rect_t sbox = { right_edge - search_w, c.y + 6, search_w, 24 };
            if (rect_contains_point(&sbox, mx, my)) {
                st->search_focused = true;
                wm_invalidate(w);
                return true;
            }
        }

        /* Click on breadcrumb segments */
        if (rect_contains_point(&pathbar, mx, my)) {
            int bx = pathbar.x + 8;
            int rw = text_width(font_bold(), "/");
            if (mx <= bx + rw + 3) {
                files_navigate(st, "/", true);
                wm_invalidate(w);
                return true;
            }
            bx += rw + 4;
            char accum[128] = "";
            const char *p = st->path;
            while (*p == '/') p++;
            while (*p) {
                char seg[40];
                int sn = 0;
                while (*p && *p != '/' && sn < (int)sizeof(seg) - 1)
                    seg[sn++] = *p++;
                seg[sn] = '\0';
                while (*p == '/') p++;
                bool is_last = (*p == '\0');
                int sw = text_width(is_last ? font_bold() : font_ui(), seg);
                ui_cat(accum, sizeof(accum), "/");
                ui_cat(accum, sizeof(accum), seg);
                if (mx >= bx - 3 && mx <= bx + sw + 3) {
                    files_navigate(st, accum, true);
                    wm_invalidate(w);
                    return true;
                }
                bx += sw + 13;
            }
            return true;
        }

        /* Click on "Install .deb" button */
        if (btn_inst.w > 0 && rect_contains_point(&btn_inst, mx, my) && st->selected_is_deb) {
            char deb_path[160];
            path_join(deb_path, sizeof(deb_path), st->path, st->selected_filename);
            int rc = pkg_install_deb_file(deb_path);
            if (rc == 0)
                snprintf(st->status_msg, sizeof(st->status_msg), "Installed: %s", st->selected_filename);
            else
                snprintf(st->status_msg, sizeof(st->status_msg), "Install failed (%d): %s", rc, st->selected_filename);
            wm_invalidate(w);
            return true;
        }

        /* CRUD toolbar buttons (strip below the header, y: 40 to 62) */
        int tmx = c.x + 148;
        if (my >= c.y + 40 && my <= c.y + 62) {
            if (mx >= tmx && mx <= tmx + FILES_BTN_W) {                 /* New File */
                files_begin_edit_mode(w, st, true, false);
                return true;
            }
            if (mx >= tmx + 74 && mx <= tmx + 74 + FILES_BTN_W) {       /* New Dir */
                files_begin_edit_mode(w, st, false, true);
                return true;
            }
            if (mx >= tmx + 148 && mx <= tmx + 148 + FILES_BTN_W) {     /* Rename */
                files_begin_edit(w, st, false);
                return true;
            }
            if (mx >= tmx + 222 && mx <= tmx + 222 + FILES_BTN_W) {     /* Delete */
                vfs_node_t *child = files_child_at(st, st->sel);
                if (child) {
                    st->confirm_delete = true;
                    snprintf(st->status_msg, sizeof(st->status_msg), "Press Enter to confirm delete");
                } else {
                    snprintf(st->status_msg, sizeof(st->status_msg), "Nothing to delete");
                }
                wm_invalidate(w);
                return true;
            }
        }

        /* Click on Left Places / Bookmarks Sidebar (x < c.x + 140) */
        if (mx >= c.x && mx < c.x + 140 && my >= c.y + 96 && my < c.y + 96 + FILE_PLACES_COUNT * 30) {
            int place_idx = (my - (c.y + 96)) / 30;
            if (place_idx >= 0 && place_idx < FILE_PLACES_COUNT) {
                files_navigate(st, file_places[place_idx].path, true);
                wm_invalidate(w);
                return true;
            }
        }

        /* Click on File Row / Grid Tile in Main View */
        int main_x = c.x + 140;
        int vis = -1;
        if (st->grid_mode) {
            int main_w = c.w - 140;
            int g_cols = files_grid_cols(main_w);
            int g_cell_w = (main_w - 16) / g_cols;
            int g_cell_h = 68;
            if (mx >= main_x + 8 && mx < c.x + c.w - 8 && my >= c.y + 75 && my < c.y + c.h - 24) {
                int gc = (mx - (main_x + 8)) / g_cell_w;
                int gr = (my - (c.y + 75)) / g_cell_h;
                if (gc >= 0 && gc < g_cols && gr >= 0) vis = st->scroll_off + gr * g_cols + gc;
            }
        } else {
            int list_y0 = c.y + 66 + 26;
            if (mx >= main_x && mx < c.x + c.w && my >= list_y0 && my < c.y + c.h - 24)
                vis = st->scroll_off + (my - list_y0) / 24;
        }
        int row = files_visible_index_to_raw(st, vis);
        if (row >= 0 && st->node && st->node->readdir) {
            vfs_node_t *child = st->node->readdir(st->node, (uint32_t)row);
            if (child) {
                uint32_t now = timer_get_ticks();
                bool is_double_click = (row == st->last_click_row && (now - st->last_click_time < 35));
                st->last_click_time = now;
                st->last_click_row = row;
                st->sel = row;

                if (is_double_click) {
                    files_open_entry(w, st, child);
                    return true;
                }
                wm_invalidate(w);
                return true;
            }
        }
    }

    if (e->type == EV_MOUSE_SCROLL && st->node && st->node->readdir) {
        int step = (e->scroll > 0) ? -2 : 2;
        if (st->grid_mode) step *= 2;
        st->scroll_off += step;
        if (st->scroll_off < 0) st->scroll_off = 0;
        while (st->scroll_off > 0 && files_visible_index_to_raw(st, st->scroll_off) < 0)
            st->scroll_off--;
        wm_invalidate(w);
        return true;
    }

    /* Search filter input owns keys while focused. */
    if (e->type == EV_KEY_DOWN && st->search_focused) {
        if (e->keycode == GUIKEY_ESCAPE) {
            st->search[0] = '\0';
            st->search_focused = false;
            st->scroll_off = 0;
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_ENTER || e->ascii == '\r') {
            st->search_focused = false;
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_BACKSPACE || e->ascii == '\b') {
            int n = (int)strlen(st->search);
            if (n > 0) st->search[n - 1] = '\0';
            st->scroll_off = 0;
            wm_invalidate(w);
            return true;
        }
        if (e->ascii >= 32 && e->ascii < 127) {
            int n = (int)strlen(st->search);
            if (n < (int)sizeof(st->search) - 1) {
                st->search[n] = (char)e->ascii;
                st->search[n + 1] = '\0';
                st->scroll_off = 0;
            }
            wm_invalidate(w);
            return true;
        }
        return true;
    }

    /* Inline name editing swallows every key until Enter or Esc. */
    if (e->type == EV_KEY_DOWN && st->editing) {
        if (e->keycode == GUIKEY_ESCAPE) {
            st->editing = false;
            snprintf(st->status_msg, sizeof(st->status_msg),
                     st->edit_mkdir ? "New folder cancelled"
                   : (st->edit_new ? "New file cancelled" : "Rename cancelled"));
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_ENTER || e->ascii == '\r') {
            bool done = st->edit_mkdir ? files_commit_mkdir(w, st, st->edit_buf)
                      : st->edit_new   ? files_commit_new(w, st, st->edit_buf)
                                       : files_commit_rename(w, st, st->edit_buf);
            st->editing = !done;    /* keep the field open on a retryable error */
            if (done) st->edit_mkdir = false;
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_BACKSPACE || e->ascii == '\b') {
            int n = (int)strlen(st->edit_buf);
            if (n > 0) st->edit_buf[n - 1] = '\0';
            wm_invalidate(w);
            return true;
        }
        if (e->ascii >= 32 && e->ascii < 127) {
            int n = (int)strlen(st->edit_buf);
            if (n < (int)sizeof(st->edit_buf) - 1) {
                st->edit_buf[n] = (char)e->ascii;
                st->edit_buf[n + 1] = '\0';
            }
            wm_invalidate(w);
            return true;
        }
        return true;    /* swallow the rest (arrows, tab, ...) */
    }

    /* Delete confirmation: Enter removes the selection, Esc cancels. */
    if (e->type == EV_KEY_DOWN && st->confirm_delete) {
        if (e->keycode == GUIKEY_ENTER || e->ascii == '\r') {
            st->confirm_delete = false;
            files_commit_delete(w, st);
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_ESCAPE) {
            st->confirm_delete = false;
            snprintf(st->status_msg, sizeof(st->status_msg), "Delete cancelled");
            wm_invalidate(w);
            return true;
        }
    }

    if (e->type == EV_KEY_DOWN && !(e->modifiers & KMOD_CTRL)) {
        if (e->keycode == GUIKEY_UP && st->sel > 0) {
            st->sel--;
            if (st->sel < st->scroll_off) st->scroll_off = st->sel;
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_DOWN && files_child_at(st, st->sel + 1)) {
            st->sel++;
            int max_rows = (c.h - 90 - 30) / 24;
            if (max_rows < 1) max_rows = 1;
            if (st->sel >= st->scroll_off + max_rows)
                st->scroll_off = st->sel - max_rows + 1;
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_ENTER || e->ascii == '\r') {
            vfs_node_t *child = files_child_at(st, st->sel);
            if (child) files_open_entry(w, st, child);
            return true;
        }
        if (e->keycode == GUIKEY_BACKSPACE) {
            char parent[128];
            files_parent_path(st->path, parent, sizeof(parent));
            files_navigate(st, parent, true);
            wm_invalidate(w);
            return true;
        }
    }

    /* Keyboard clipboard support: Ctrl+C copies the selected file's path and
     * Ctrl+V pastes it into the open directory (the keyboard fallback for a
     * drop, since a copy of a file needs no mouse). */
    if (e->type == EV_KEY_DOWN && (e->modifiers & KMOD_CTRL)) {
        if (e->keycode == KEY_C) {
            if (st->selected_filename[0] == '\0') {
                snprintf(st->status_msg, sizeof(st->status_msg), "Nothing selected");
                wm_invalidate(w);
                return true;
            }
            char full[160];
            path_join(full, sizeof(full), st->path, st->selected_filename);
            clipboard_set_text(full);
            snprintf(st->status_msg, sizeof(st->status_msg), "Copied path: %s", full);
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == KEY_V) {
            const char *clip = clipboard_get_text();
            if (clip && clip[0] && vfs_resolve_path(clip) &&
                !(vfs_resolve_path(clip)->flags & VFS_DIRECTORY)) {
                app_files_drop_path(clip);
                return true;
            }
            snprintf(st->status_msg, sizeof(st->status_msg), "No file in clipboard");
            wm_invalidate(w);
            return true;
        }
    }

    return false;
}

static void files_on_close(wm_window_t *w) {
    files_state_t *st = (files_state_t *)w->user;
    if (!st) return;
    kfree(st);
    w->user = NULL;
}

void app_open_files(void) {
    wm_window_t *w = wm_create("Files - Storage & Package Manager", 140, 100, 620, 420);
    if (!w) {
        kprintf("[FILES] Failed to create window\n");
        return;
    }
    files_state_t *st = kzalloc(sizeof(files_state_t));
    if (!st) {
        kprintf("[FILES] Failed to allocate state\n");
        wm_destroy(w);
        return;
    }
    st->sel = -1;
    st->hover_place = -1;
    st->hover_row = -1;
    strcpy(st->path, "/nova");
    st->node = vfs_resolve_path("/nova");
    if (!st->node) {
        kprintf("[FILES] Failed to resolve /nova, trying /\n");
        strcpy(st->path, "/");
        st->node = vfs_resolve_path("/");
    }
    if (!st->node) {
        kprintf("[FILES] Failed to resolve root directory\n");
        kfree(st);
        wm_destroy(w);
        return;
    }
    w->user = st;
    w->paint = files_paint;
    w->event = files_event;
    w->on_close = files_on_close;
    /* Host the right-click menu: the bar itself has no tabs and stays blank,
     * but the desktop paints and routes the open menu stack through it. */
    wg_menubar_init(&files_bar, rect_make(0, 0, 1, WM_MENUBAR_H));
    desktop_set_menu_bar(w, &files_bar);
    kprintf("[FILES] Window opened successfully\n");
}

/* ---- About --------------------------------------------------------------- */

/* ---- About: menu bar demo ---------------------------------------------- */

static wm_window_t    *about_win;
static wg_menubar_t    about_bar;
static wg_menu_t       about_file_menu;
static wg_menu_t       about_view_menu;
static wg_menu_t       about_help_menu;
static bool            about_grid_on;

static void about_close_action(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    if (about_win) wm_destroy(about_win);
    about_win = NULL;
    desktop_set_menu_bar(NULL, NULL);
}

static void about_grid_action(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    about_grid_on = !about_grid_on;
    for (int i = 0; i < about_view_menu.item_count; i++)
        if (strcmp(about_view_menu.items[i].label, "Show Grid") == 0)
            about_view_menu.items[i].checkmark = about_grid_on;
    if (about_win) wm_invalidate(about_win);
}

static void about_about_action(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    desktop_show_notification("MyOS", "MyOS Modern Edition - flat theme build", TH_ACCENT_PRIMARY);
}

static void about_build_menus(void) {
    wg_menubar_init(&about_bar, rect_make(0, 0, 1, WM_MENUBAR_H));

    wg_menu_t *m = &about_file_menu;
    m->title = "File"; m->item_count = 0;
    m->items[m->item_count++] = (wg_menu_item_t){ "Close", "Ctrl+W", false, false, true, NULL, about_close_action, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "", NULL, true, false, true, NULL, NULL, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "Exit Session", NULL, false, false, true, NULL, about_close_action, NULL };
    wg_menubar_add(&about_bar, "File", m);

    m = &about_view_menu;
    m->title = "View"; m->item_count = 0;
    m->items[m->item_count++] = (wg_menu_item_t){ "Show Grid", NULL, false, false, true, NULL, about_grid_action, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "", NULL, true, false, true, NULL, NULL, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "Zoom In", "Ctrl+=", false, false, true, NULL, NULL, NULL };
    wg_menubar_add(&about_bar, "View", m);

    m = &about_help_menu;
    m->title = "Help"; m->item_count = 0;
    m->items[m->item_count++] = (wg_menu_item_t){ "About MyOS", "F1", false, false, true, NULL, about_about_action, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "Shortcuts", NULL, false, false, true, &about_view_menu, NULL, NULL };
    wg_menubar_add(&about_bar, "Help", m);

    about_grid_on = false;
    about_view_menu.items[0].checkmark = false;
}

/* Live framebuffer description, e.g. "1280x720 32bpp (BGA, configurable)". */
static void fb_mode_string(char *out, int cap) {
    fb_info_t *fb = fb_get_info();
    if (!fb || !fb->width || !fb->height) {
        ui_strcpy(out, cap, "text console (no BGA)");
        return;
    }
    char w[16], h[16], b[16];
    ui_utoa(fb->width,  w, sizeof(w));
    ui_utoa(fb->height, h, sizeof(h));
    ui_utoa(fb->bpp ? fb->bpp : 32, b, sizeof(b));
    snprintf(out, cap, "%sx%s %sbpp (BGA, configurable)", w, h, b);
}

static void about_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    (void)w;
    surface_fill_rect(s, c, TH_SURFACE);

    /* client area content starts below the menu bar */
    rect_t cbar = { c->x, c->y, c->w, WM_MENUBAR_H };
    rect_t body = *c;
    body.y = c->y + WM_MENUBAR_H;
    body.h = c->h - WM_MENUBAR_H;
    rect_t cb = body;
    surface_fill_rect(s, &cbar, TH_SURFACE_ALT);
    surface_fill_rect(s, &(rect_t){ c->x, c->y + WM_MENUBAR_H - 1, c->w, 1 }, TH_BORDER);
    if (about_grid_on) {
        for (int gx = cb.x + 16; gx < cb.x + cb.w; gx += 16)
            surface_fill_rect(s, &(rect_t){ gx, cb.y, 1, cb.h }, TH_SURFACE_ALT);
        for (int gy = cb.y + 16; gy < cb.y + cb.h; gy += 16)
            surface_fill_rect(s, &(rect_t){ cb.x, gy, cb.w, 1 }, TH_SURFACE_ALT);
    }

    /* Calm flat header band matching theme tokens */
    rect_t band = { body.x, body.y, body.w, 88 };
    surface_fill_rect(s, &band, TH_SURFACE_ALT);
    rect_t band_line = { body.x, body.y + band.h - 1, body.w, 1 };
    surface_fill_rect(s, &band_line, TH_BORDER);

    /* Baked MyOS logo from logo.png */
    myos_logo_draw_scaled(s->pixels, s->pitch / 4, s->w, s->h,
                          body.x + 18, body.y + 18, 52);

    text_draw(s, font_bold(), body.x + 82, body.y + 20, "MyOS", TH_TEXT_PRIMARY);
    text_draw(s, font_ui(), body.x + 82, body.y + 40, "64-bit desktop operating system", TH_ACCENT_PRIMARY);
    text_draw(s, font_ui(), body.x + 82, body.y + 58, "Simple, fast, and self-contained", TH_TEXT_MUTED);

    int y = body.y + 104;
    rect_t p1 = { c->x + 16, y, c->w - 32, 168 };
    panel(s, &p1, "System Architecture (Live)");
    y = p1.y + 36;
    char fb_mode[48];
    fb_mode_string(fb_mode, sizeof(fb_mode));
    uint64_t tp = pmm_get_total_pages();
    uint64_t fp = pmm_get_free_pages();
    uint64_t ram_tot = tp * 4096ULL / (1024ULL * 1024ULL);
    uint64_t ram_used = ((tp > fp) ? (tp - fp) : 0) * 4096ULL / (1024ULL * 1024ULL);
    char ram_str[48], drv_str[48], nic_str[64];
    snprintf(ram_str, sizeof(ram_str), "%llu / %llu MiB (Higher-Half Paged)",
             (unsigned long long)ram_used, (unsigned long long)ram_tot);
    snprintf(drv_str, sizeof(drv_str), "%d registered drivers", driver_count());
    net_state_t ns;
    net_get_state(&ns);
    net_stats_t nst;
    const char *ndrv = "none";
    const uint8_t *nmac = NULL;
    gui_active_nic_info(&ndrv, &nmac, &nst);
    snprintf(nic_str, sizeof(nic_str), "%s  (%s)", ndrv, ns.eth_ip[0] ? ns.eth_ip : "no IP");

    y = kv_line(s, y, "Architecture", "x86-64 Long Mode", p1.x + 14, p1.w - 28);
    y = kv_line(s, y, "Memory", ram_str, p1.x + 14, p1.w - 28);
    y = kv_line(s, y, "Display Engine", fb_mode, p1.x + 14, p1.w - 28);
    y = kv_line(s, y, "Drivers", drv_str, p1.x + 14, p1.w - 28);
    y = kv_line(s, y, "Active NIC / IP", nic_str, p1.x + 14, p1.w - 28);
    y = kv_line(s, y, "Input Engine", "PS/2 + USB HID Mouse", p1.x + 14, p1.w - 28);

    y = p1.y + p1.h + 12;
    rect_t p2 = { c->x + 16, y, c->w - 32, 126 };
    panel(s, &p2, "Core Pillars");
    y = p2.y + 36;
    y = kv_line(s, y, "Privacy First", "NetSurf Browser (open web)", p2.x + 14, p2.w - 28);
    y = kv_line(s, y, "Secure By Design", "Multi-User & Screen Lock", p2.x + 14, p2.w - 28);
    y = kv_line(s, y, "Persistent Storage", "Auto-Sync & Portable Media", p2.x + 14, p2.w - 28);
    y = kv_line(s, y, "Lightweight & Fast", "MyOS Monolithic Kernel", p2.x + 14, p2.w - 28);
}

void app_open_about(void) {
    wm_window_t *w = wm_create("About MyOS", 560, 36, 440, 500);
    if (!w) return;
    w->paint = about_paint;
    about_win = w;
    about_build_menus();
    desktop_set_menu_bar(w, &about_bar);
}

/* ---- Help ---------------------------------------------------------------- */

static const char *help_rows[] = {
    "Moving and sizing",
    "    Drag a window by its title bar to move it.",
    "    Drag any edge or corner to resize it.",
    "    Double-click the title bar to maximize or restore.",
    "",
    "Window buttons",
    "    [x] close      [-] minimize      [box] maximize",
    "    Middle-click a title bar closes that window.",
    "",
    "Keyboard",
    "    Ctrl+C  interrupt      Ctrl+L  clear screen",
    "    Ctrl+U  clear line     Up/Down scroll history in the shell",
    "",
    "Window shortcuts",
    "    Ctrl+W  close          Ctrl+M  minimize/restore",
    "    Ctrl+Tab  next window  Alt+F4  close focused",
    "    Ctrl+Alt+T terminal    Ctrl+Alt+B browser",
    "    Ctrl+Alt+F files       Ctrl+Alt+E editor",
    "    PrintScreen  screenshot",
    "",
    "Mouse",
    "    Scroll wheel pages a terminal's output.",
};

static void help_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    (void)w;
    surface_fill_rect(s, c, TH_SURFACE_ALT);
    rect_t p = { c->x + 20, c->y + 16, c->w - 40, c->h - 32 };
    panel(s, &p, "Keyboard and mouse");
    int y = p.y + 38;
    for (int i = 0; i < (int)ARRAY_SIZE(help_rows); i++) {
        const char *row = help_rows[i];
        if (row[0] == '\0') { y += 8; continue; }
        bool is_heading = (row[0] != ' ');
        text_draw(s, is_heading ? font_bold() : font_ui(), p.x + 16, y, row,
                  is_heading ? TH_ACCENT_PRIMARY : TH_TEXT_PRIMARY);
        y += 20;
    }
}

void app_open_help(void) {
    wm_window_t *w = wm_create("Help", 340, 180, 500, 420);
    if (!w) return;
    w->paint = help_paint;
}

/* ---- System monitor ------------------------------------------------------ */

#define SYSINFO_ROWS 12
#define SYSINFO_SCAN 256   /* process_t slots scanned and sorted per paint */
#define SYSINFO_HIST 32    /* RAM/heap history samples in .bss */

static uint8_t  g_ram_hist[SYSINFO_HIST];
static int      g_ram_hist_pos = 0;
static int      g_ram_hist_cnt = 0;
static uint64_t g_ram_hist_last_ms = 0;

static void sysinfo_hist_push(uint8_t pct) {
    uint64_t now = timer_get_ms64();
    if (g_ram_hist_cnt > 0 && now - g_ram_hist_last_ms < 1000) return;
    g_ram_hist_last_ms = now;
    if (pct > 100) pct = 100;
    g_ram_hist[g_ram_hist_pos] = pct;
    g_ram_hist_pos = (g_ram_hist_pos + 1) % SYSINFO_HIST;
    if (g_ram_hist_cnt < SYSINFO_HIST) g_ram_hist_cnt++;
}

typedef struct {
    int      sel_pid;                /* 0 = nothing selected                */
    int      row_count;              /* live rows in rows[]/row_pids[]      */
    int      scroll_off;             /* scroll offset in sorted proc list   */
    int      sort_col;               /* 0=CPU, 1=PID, 2=STATE, 3=NAME       */
    bool     sort_asc;               /* ascending/descending toggle         */
    uint64_t last_ms;                /* timestamp of the last 1 Hz refresh  */
    rect_t   rows[SYSINFO_ROWS];     /* hit-test rects, surface-local       */
    rect_t   hdr_rect;               /* process header rect for sorting     */
    pid_t    row_pids[SYSINFO_ROWS]; /* pid behind each hit-test row        */
    rect_t   kill_btn;
} sysinfo_state_t;

static sysinfo_state_t *sysinfo_of(wm_window_t *w) {
    return (sysinfo_state_t *)w->user;
}

static const char *sysinfo_state_name(const process_t *p) {
    switch (p->state) {
    case PROC_RUNNING: return "running";
    case PROC_READY:   return "ready";
    case PROC_BLOCKED: return "blocked";
    case PROC_SLEEPING:return "sleeping";
    case PROC_ZOMBIE:  return "zombie";
    default:           return "other";
    }
}

/* Arrow-key bridge: the table is rebuilt and re-sorted on every paint, so back
 * the selection onto whatever now occupies that slot. */
static bool sysinfo_move(sysinfo_state_t *st, int delta);

/* Repaint at most once per second so the counters and the table live-update. */
static void sysinfo_autorefresh(wm_window_t *w, sysinfo_state_t *st) {
    uint64_t now = timer_get_ms64();
    if (now - st->last_ms >= 1000) {
        st->last_ms = now;
        wm_invalidate(w);
    }
}

/* Read a small /proc file into a NUL-terminated buffer. Returns bytes read. */
static int sysinfo_read_proc(const char *path, char *buf, size_t cap) {
    if (!buf || cap == 0) return -1;
    buf[0] = '\0';
    vfs_node_t *n = vfs_resolve_path(path);
    if (!n || !n->read) return -1;
    int got = vfs_read(n, 0, (uint32_t)(cap - 1), buf);
    if (got <= 0) return -1;
    buf[got] = '\0';
    return got;
}

/* Parse "Key: <uint64>" from /proc/meminfo text. */
static bool sysinfo_proc_kv(const char *text, const char *key, uint64_t *out) {
    const char *p = strstr(text, key);
    if (!p) return false;
    p += strlen(key);
    while (*p == ' ' || *p == '\t') p++;
    if (*p < '0' || *p > '9') return false;
    uint64_t v = 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10 + (uint64_t)(*p - '0');
        p++;
    }
    *out = v;
    return true;
}

/* Resolve the active NIC driver name and MAC address cleanly. */
static void gui_active_nic_info(const char **drv_out, const uint8_t **mac_out,
                                net_stats_t *stats_out) {
    net_stats_t ns;
    memset(&ns, 0, sizeof(ns));
    net_get_stats(&ns);
    if (stats_out) *stats_out = ns;

    const char *drv = ns.driver_name[0] ? ns.driver_name : "none";
    const uint8_t *mac = NULL;
    if (e1000_is_ready()) {
        mac = e1000_mac();
        if (!ns.driver_name[0]) drv = "e1000";
    } else {
        mac = virtio_net_mac();
        if (!ns.driver_name[0] && mac) {
            for (int i = 0; i < 6; i++) {
                if (mac[i]) { drv = "virtio-net"; break; }
            }
        }
    }
    if (drv_out) *drv_out = drv;
    if (mac_out) *mac_out = mac;
}

/* Draw a compact labeled usage bar with integer percentage and threshold color. */
static void gui_usage_bar(surface_t *s, int x, int y, int w, int h,
                          uint64_t used, uint64_t total, color_t accent) {
    (void)accent;
    int pct = 0;
    if (total > 0) {
        if (used >= total) pct = 100;
        else pct = (int)((used * 100ULL) / total);
    }
    color_t bar_col = ui_usage_color(pct);
    rect_t bar = { x, y, w - 40, h };
    if (bar.w < 16) bar.w = 16;
    surface_rounded_fill(s, &bar, h / 2, ui_mix(TH_BORDER, TH_SURFACE, 30));
    int fw = ((bar.w - 2) * pct) / 100;
    if (fw > 0) {
        if (fw < 4 && pct > 0) fw = 4;
        if (fw > bar.w - 2) fw = bar.w - 2;
        rect_t fill = { bar.x + 1, bar.y + 1, fw, bar.h - 2 };
        surface_rounded_fill(s, &fill, (bar.h - 2) / 2, bar_col);
    }
    char pcb[16];
    snprintf(pcb, sizeof(pcb), "%d%%", pct);
    text_draw(s, font_mono(), x + w - text_width(font_mono(), pcb), y - 2, pcb,
              pct >= 85 ? TH_TERM_ERR : (pct >= 60 ? RGB(0xF5, 0x9E, 0x0B) : TH_TEXT_SECONDARY));
}

static void sysinfo_kpi_card(surface_t *s, const rect_t *r, const char *label,
                             const char *value, const char *sub, color_t dot_col) {
    surface_rounded_fill(s, r, 7, TH_SURFACE);
    surface_rounded_outline(s, r, 7, TH_BORDER, 1);
    if (dot_col) ui_fill_dot(s, r->x + 13, r->y + 13, 3, dot_col);
    text_draw(s, font_ui(), r->x + (dot_col ? 22 : 12), r->y + 7, label, TH_TEXT_MUTED);
    text_draw_fit(s, font_bold(), r->x + 12, r->y + 23, value, r->w - 24, TH_TEXT_PRIMARY);
    if (sub && sub[0])
        text_draw_fit(s, font_mono(), r->x + 12, r->y + 40, sub, r->w - 24, TH_TEXT_SECONDARY);
}

static void sysinfo_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    sysinfo_state_t *st = sysinfo_of(w);
    if (!st) return;
    surface_fill_rect(s, c, TH_BG_DEEP);

    int pad = 12;
    int iw = c->w - pad * 2;
    int x = c->x + pad;
    int y = c->y + pad;
    char buf[96], sub[64];

    /* Read live /proc/meminfo and /proc/uptime (fallback to PMM/timer). */
    char proc_mem[256];
    uint64_t total = 0, used = 0, heap_used_kb = 0, heap_free_kb = 0, procs = process_count();
    if (sysinfo_read_proc("/proc/meminfo", proc_mem, sizeof(proc_mem)) > 0 &&
        sysinfo_proc_kv(proc_mem, "MemTotal:", &total) &&
        sysinfo_proc_kv(proc_mem, "MemUsed:", &used)) {
        sysinfo_proc_kv(proc_mem, "HeapUsed:", &heap_used_kb);
        sysinfo_proc_kv(proc_mem, "HeapFree:", &heap_free_kb);
        sysinfo_proc_kv(proc_mem, "Processes:", &procs);
    } else {
        uint64_t tp = pmm_get_total_pages();
        uint64_t fp = pmm_get_free_pages();
        total = tp * 4096ULL / (1024 * 1024);
        used  = ((tp > fp) ? (tp - fp) : 0) * 4096ULL / (1024 * 1024);
        size_t hu = 0, hf = 0;
        heap_stats(&hu, &hf);
        heap_used_kb = hu / 1024;
        heap_free_kb = hf / 1024;
    }

    char proc_up[32];
    uint32_t secs = timer_get_seconds();
    if (sysinfo_read_proc("/proc/uptime", proc_up, sizeof(proc_up)) > 0) {
        uint32_t parsed = 0;
        for (int i = 0; proc_up[i] >= '0' && proc_up[i] <= '9'; i++)
            parsed = parsed * 10 + (uint32_t)(proc_up[i] - '0');
        secs = parsed;
    }

    net_state_t net;
    net_get_state(&net);
    net_stats_t nstats;
    const char *drv = "none";
    const uint8_t *mac = NULL;
    gui_active_nic_info(&drv, &mac, &nstats);

    /* Count user vs kernel processes for KPI subtitle */
    int user_procs = 0, kern_procs = 0;
    for (int i = 0; i < process_table_capacity(); i++) {
        process_t *pr = process_table_get(i);
        if (!pr || pr->pid < 0) continue;
        if (pr->is_user) user_procs++;
        else kern_procs++;
    }

    /* 2-column KPI Card Grid (RAM, Uptime, Processes, Active NIC) */
    int gap = 8;
    int kw = (iw - gap) / 2;
    int kh = 58;
    int ram_pct = (total > 0) ? (int)((used * 100ULL) / total) : 0;
    if (ram_pct > 100) ram_pct = 100;

    rect_t k_ram = { x, y, kw, kh };
    snprintf(buf, sizeof(buf), "%llu / %llu MiB (%d%%)",
             (unsigned long long)used, (unsigned long long)total, ram_pct);
    sysinfo_kpi_card(s, &k_ram, "RAM Used / Total", buf, NULL, ui_usage_color(ram_pct));
    gui_usage_bar(s, k_ram.x + 12, k_ram.y + 42, k_ram.w - 24, 8, used, total, TH_ACCENT_PRIMARY);

    /* Push integer RAM usage sample and draw compact live sparkline in RAM card */
    sysinfo_hist_push((uint8_t)ram_pct);
    if (g_ram_hist_cnt > 1 && k_ram.w > 190) {
        int gx = k_ram.x + k_ram.w - 12 - SYSINFO_HIST * 2;
        int gy = k_ram.y + 7;
        int gh = 16;
        surface_rounded_fill(s, &(rect_t){ gx - 2, gy - 1, SYSINFO_HIST * 2 + 4, gh + 2 }, 3, TH_SURFACE_ALT);
        for (int hi = 0; hi < g_ram_hist_cnt; hi++) {
            int idx = (g_ram_hist_pos - g_ram_hist_cnt + hi + SYSINFO_HIST) % SYSINFO_HIST;
            int val = (int)g_ram_hist[idx];
            int bh = (val * gh) / 100;
            if (bh < 2) bh = 2;
            surface_fill_rect(s, &(rect_t){ gx + hi * 2, gy + gh - bh, 1, bh },
                              ui_usage_color(val));
        }
    }

    rect_t k_up = { x + kw + gap, y, iw - kw - gap, kh };
    snprintf(buf, sizeof(buf), "%uh %02um %02us", secs / 3600, (secs / 60) % 60, secs % 60);
    snprintf(sub, sizeof(sub), "Heap %llu / %llu KiB",
             (unsigned long long)heap_used_kb,
             (unsigned long long)(heap_used_kb + heap_free_kb));
    sysinfo_kpi_card(s, &k_up, "System Uptime", buf, sub, TH_ACCENT_PRIMARY);
    y += kh + gap;

    rect_t k_pr = { x, y, kw, 52 };
    snprintf(buf, sizeof(buf), "%llu active", (unsigned long long)procs);
    snprintf(sub, sizeof(sub), "%d user | %d kernel", user_procs, kern_procs);
    sysinfo_kpi_card(s, &k_pr, "Processes", buf, sub, RGB(0xA8, 0x55, 0xF7));

    rect_t k_nic = { x + kw + gap, y, iw - kw - gap, 52 };
    snprintf(sub, sizeof(sub), "%s | %s",
             net.eth_ip[0] ? net.eth_ip : "no IP",
             net.eth_connected ? "link up" : "link down");
    sysinfo_kpi_card(s, &k_nic, "Active NIC", drv, sub,
                     net.eth_connected ? ui_theme.success : TH_TERM_ERR);
    y += 52 + gap;

    /* Storage card */
    storage_device_info_t devs[6];
    int ndevs = storage_get_devices(devs, 6);
    int s_rows = (ndevs > 0) ? (ndevs < 4 ? ndevs : 4) : 1;
    rect_t s_card = { x, y, iw, 26 + s_rows * 20 + 6 };
    surface_rounded_fill(s, &s_card, 7, TH_SURFACE);
    surface_rounded_outline(s, &s_card, 7, TH_BORDER, 1);
    text_draw(s, font_bold(), s_card.x + 12, s_card.y + 7, "Storage Devices", TH_ACCENT_PRIMARY);
    char s_cnt[24];
    snprintf(s_cnt, sizeof(s_cnt), "%d detected", ndevs > 0 ? ndevs : 0);
    text_draw(s, font_ui(), s_card.x + s_card.w - 12 - text_width(font_ui(), s_cnt),
              s_card.y + 7, s_cnt, TH_TEXT_MUTED);

    int sy = s_card.y + 26;
    if (ndevs <= 0) {
        text_draw(s, font_mono(), s_card.x + 12, sy, "No block devices reported", TH_TEXT_SECONDARY);
    } else {
        for (int i = 0; i < s_rows; i++) {
            uint64_t tmb = devs[i].total_bytes / (1024ULL * 1024ULL);
            uint64_t fmb = devs[i].free_bytes / (1024ULL * 1024ULL);
            uint64_t umb = (tmb > fmb) ? (tmb - fmb) : 0;
            const char *mp = devs[i].mount_point[0] ? devs[i].mount_point : "-";
            const char *fs = devs[i].fs_type[0] ? devs[i].fs_type : "raw";

            text_draw(s, font_mono(), s_card.x + 12, sy + 1, devs[i].device_name, TH_TEXT_PRIMARY);
            int px = s_card.x + 76;
            px += ui_draw_pill(s, px, sy, 16, mp, ui_mix(TH_SURFACE_ALT, TH_ACCENT_PRIMARY, 22), TH_ACCENT_PRIMARY) + 6;
            ui_draw_pill(s, px, sy, 16, fs, TH_SURFACE_ALT, TH_TEXT_SECONDARY);

            snprintf(buf, sizeof(buf), "%llu/%llu MiB",
                     (unsigned long long)umb, (unsigned long long)tmb);
            int bw = 150;
            if (s_card.w > 460) {
                int rx = s_card.x + s_card.w - 12 - bw;
                int tx = rx - 10 - text_width(font_mono(), buf);
                text_draw(s, font_mono(), tx, sy + 1, buf, TH_TEXT_SECONDARY);
                gui_usage_bar(s, rx, sy + 3, bw, 8, umb, tmb, TH_TERM_OK);
            } else {
                text_draw(s, font_mono(), s_card.x + s_card.w - 12 - text_width(font_mono(), buf),
                          sy + 1, buf, TH_TEXT_SECONDARY);
            }
            sy += 20;
        }
    }
    y += s_card.h + gap;

    /* Network detail strip */
    rect_t n_card = { x, y, iw, 44 };
    surface_rounded_fill(s, &n_card, 7, TH_SURFACE);
    surface_rounded_outline(s, &n_card, 7, TH_BORDER, 1);
    ui_fill_dot(s, n_card.x + 13, n_card.y + 13, 3,
                net.eth_connected ? ui_theme.success : TH_TERM_ERR);
    text_draw(s, font_bold(), n_card.x + 22, n_card.y + 6, "Network", TH_ACCENT_PRIMARY);
    char mac_str[24] = "00:00:00:00:00:00";
    if (mac) {
        snprintf(mac_str, sizeof(mac_str), "%02x:%02x:%02x:%02x:%02x:%02x",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }
    snprintf(buf, sizeof(buf), "Driver: %s  |  IP: %s  |  MAC: %s",
             drv, net.eth_ip[0] ? net.eth_ip : "none", mac_str);
    text_draw_fit(s, font_mono(), n_card.x + 12, n_card.y + 24, buf, n_card.w - 160, TH_TEXT_PRIMARY);
    char txrx[48];
    snprintf(txrx, sizeof(txrx), "TX %llu / RX %llu",
             (unsigned long long)nstats.tx_packets,
             (unsigned long long)nstats.rx_packets);
    text_draw(s, font_mono(), n_card.x + n_card.w - 12 - text_width(font_mono(), txrx),
              n_card.y + 24, txrx, TH_TEXT_SECONDARY);
    y += n_card.h + gap;

    /* Process table card */
    int pt_h = (c->y + c->h - pad) - y;
    if (pt_h < 90) pt_h = 90;
    rect_t p_card = { x, y, iw, pt_h };
    surface_rounded_fill(s, &p_card, 7, TH_SURFACE);
    surface_rounded_outline(s, &p_card, 7, TH_BORDER, 1);

    text_draw(s, font_bold(), p_card.x + 12, p_card.y + 7, "Process Table", TH_ACCENT_PRIMARY);
    {
        const char *scols[4] = { "CPU", "PID", "STATE", "NAME" };
        char slbl[40];
        snprintf(slbl, sizeof(slbl), "Sort: %s %s (click header)",
                 scols[st->sort_col & 3], st->sort_asc ? "asc" : "desc");
        text_draw(s, font_ui(), p_card.x + p_card.w - 12 - text_width(font_ui(), slbl),
                  p_card.y + 7, slbl, TH_TEXT_MUTED);
    }
    rect_t hdr = { p_card.x + 1, p_card.y + 24, p_card.w - 2, 18 };
    st->hdr_rect = (rect_t){ hdr.x - c->x, hdr.y - c->y, hdr.w, hdr.h };
    surface_fill_rect(s, &hdr, TH_SURFACE_ALT);
    surface_fill_rect(s, &(rect_t){ p_card.x + 1, p_card.y + 42, p_card.w - 2, 1 }, TH_BORDER);
    text_draw(s, font_mono(), p_card.x + 16, p_card.y + 27,
              "PID    STATE      CPU     NICE/PRIO   NAME", TH_TEXT_MUTED);
    int py = p_card.y + 46;

    /* Snapshot & sort by selected column */
    process_t *sorted[SYSINFO_SCAN];
    int nprocs = 0;
    for (int i = 0; i < process_table_capacity() && nprocs < SYSINFO_SCAN; i++) {
        process_t *pr = process_table_get(i);
        if (!pr || pr->pid < 0) continue;
        sorted[nprocs++] = pr;
    }
    for (int i = 1; i < nprocs; i++) {
        process_t *key = sorted[i];
        int j = i - 1;
        while (j >= 0) {
            int cmp = 0;
            if (st->sort_col == 1)      cmp = (sorted[j]->pid - key->pid);
            else if (st->sort_col == 2) cmp = strcmp(sysinfo_state_name(sorted[j]), sysinfo_state_name(key));
            else if (st->sort_col == 3) cmp = strcmp(sorted[j]->name, key->name);
            else                        cmp = (sorted[j]->cpu_time_ms < key->cpu_time_ms) ? -1
                                            : (sorted[j]->cpu_time_ms > key->cpu_time_ms ? 1 : 0);
            bool swap = st->sort_asc ? (cmp > 0) : (cmp < 0);
            if (!swap) break;
            sorted[j + 1] = sorted[j];
            j--;
        }
        sorted[j + 1] = key;
    }

    if (st->scroll_off < 0) st->scroll_off = 0;
    if (st->scroll_off >= nprocs && nprocs > 0) st->scroll_off = nprocs - 1;

    st->row_count = 0;
    for (int i = st->scroll_off; i < nprocs && st->row_count < SYSINFO_ROWS && py < p_card.y + p_card.h - 42; i++) {
        process_t *p2 = sorted[i];
        rect_t row = { p_card.x + 8, py - 1, p_card.w - 16, 18 };
        bool sel = (st->sel_pid == p2->pid);
        if (sel) {
            surface_rounded_fill(s, &row, 4, ui_mix(TH_SURFACE_ALT, TH_ACCENT_PRIMARY, 28));
            surface_rounded_outline(s, &row, 4, TH_ACCENT_PRIMARY, 1);
        } else if ((st->row_count & 1) == 1) {
            surface_fill_rect(s, &row, ui_mix(TH_SURFACE, TH_SURFACE_ALT, 40));
        }

        const char *st_name = sysinfo_state_name(p2);
        char pid[8];
        ui_utoa((uint64_t)p2->pid, pid, sizeof(pid));
        char line[96];
        int n = 0;
        for (int i2 = 0; pid[i2] && n < 6; i2++) line[n++] = pid[i2];
        while (n < 7) line[n++] = ' ';
        for (int i2 = 0; st_name[i2] && n < 17; i2++) line[n++] = st_name[i2];
        while (n < 18) line[n++] = ' ';

        char cput[12] = "";
        if (p2->cpu_time_ms >= 1000)
            ui_cat_num(cput, sizeof(cput), p2->cpu_time_ms / 1000, "s");
        else
            ui_cat_num(cput, sizeof(cput), p2->cpu_time_ms, "ms");
        for (int i2 = 0; cput[i2] && n < 25; i2++) line[n++] = cput[i2];
        while (n < 26) line[n++] = ' ';

        int nice = (int)p2->nice;
        char np[16] = "";
        if (nice < 0) {
            np[0] = '-';
            ui_utoa((uint64_t)(-nice), np + 1, 4);
        } else {
            ui_utoa((uint64_t)nice, np, 16);
        }
        int plen = 0;
        while (np[plen]) plen++;
        np[plen++] = '/';
        char pv[8];
        ui_utoa(p2->priority, pv, sizeof(pv));
        for (int i2 = 0; pv[i2] && plen < 15; i2++) np[plen++] = pv[i2];
        np[plen] = 0;
        for (int i2 = 0; np[i2] && n < 37; i2++) line[n++] = np[i2];
        while (n < 38) line[n++] = ' ';

        for (int i2 = 0; p2->name[i2] && n < 90; i2++) line[n++] = p2->name[i2];
        line[n] = 0;
        color_t col = p2->is_user ? TH_TEXT_PRIMARY : TH_TERM_WARN;
        text_draw_fit(s, font_mono(), p_card.x + 16, py + 1, line, p_card.w - 32, col);
        st->rows[st->row_count] = row;
        st->row_pids[st->row_count] = p2->pid;
        st->row_count++;
        py += 19;
    }

    /* Footer inside process card: selection + Kill button */
    surface_fill_rect(s, &(rect_t){ p_card.x + 1, p_card.y + p_card.h - 36, p_card.w - 2, 1 }, TH_BORDER);
    rect_t btn = { p_card.x + p_card.w - 10 - 92, p_card.y + p_card.h - 30, 92, 24 };
    st->kill_btn = btn;
    process_t *victim = (st->sel_pid > 0) ? process_get_by_pid((pid_t)st->sel_pid) : NULL;
    bool killable = (victim && victim->is_user);
    surface_rounded_fill(s, &btn, 5, killable ? TH_BTN_CLOSE : TH_SURFACE_ALT);
    surface_rounded_outline(s, &btn, 5, killable ? TH_BTN_CLOSE : TH_BORDER, 1);
    const char *kl = "Kill Process";
    int klw = text_width(font_bold(), kl);
    text_draw(s, font_bold(), btn.x + (btn.w - klw) / 2, btn.y + 5, kl,
              killable ? RGB(0xFF, 0xFF, 0xFF) : TH_TEXT_MUTED);

    ui_strcpy(buf, sizeof(buf), "Sel: ");
    if (victim) {
        ui_cat_num(buf, sizeof(buf), (uint64_t)victim->pid, " ");
        ui_cat(buf, sizeof(buf), victim->name);
    } else {
        ui_cat(buf, sizeof(buf), "none");
    }
    ui_cat(buf, sizeof(buf), "  |  +/- prio  n/N nice  0-7 CPU");
    text_draw_fit(s, font_ui(), p_card.x + 12, p_card.y + p_card.h - 24, buf,
                  btn.x - p_card.x - 20, TH_TEXT_SECONDARY);
}

static bool sysinfo_event(wm_window_t *w, const gui_event_t *e) {
    sysinfo_state_t *st = sysinfo_of(w);
    if (!st) return false;

    if (e->type == EV_MOUSE_DOWN || e->type == EV_MOUSE_MOVE)
        wm_invalidate(w);

    sysinfo_autorefresh(w, st);

    if (e->type == EV_MOUSE_SCROLL) {
        int step = (e->scroll > 0) ? -2 : 2;
        st->scroll_off += step;
        if (st->scroll_off < 0) st->scroll_off = 0;
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        rect_t sc;
        wm_client_screen_rect(w, &sc);
        int lx = e->x - sc.x, ly = e->y - sc.y;

        if (rect_contains_point(&st->hdr_rect, lx, ly)) {
            int relx = lx - (st->hdr_rect.x + 16);
            int col = (relx < 56) ? 1 : (relx < 144) ? 2 : (relx < 280) ? 0 : 3;
            if (st->sort_col == col) st->sort_asc = !st->sort_asc;
            else { st->sort_col = col; st->sort_asc = (col == 1 || col == 3); }
            st->scroll_off = 0;
            sound_play_click();
            wm_invalidate(w);
            return true;
        }

        for (int i = 0; i < st->row_count; i++) {
            if (rect_contains_point(&st->rows[i], lx, ly)) {
                st->sel_pid = st->row_pids[i];
                wm_invalidate(w);
                return true;
            }
        }
        if (rect_contains_point(&st->kill_btn, lx, ly)) {
            process_t *victim = (st->sel_pid > 0)
                              ? process_get_by_pid((pid_t)st->sel_pid) : NULL;
            if (victim && victim->is_user)
                process_kill(victim->pid, 9);   /* SIGKILL, as user/kill.c sends */
            st->sel_pid = 0;
            wm_invalidate(w);
            return true;
        }
    }

    if (e->type == EV_KEY_DOWN) {
        switch (e->keycode) {
        case GUIKEY_UP:
        case GUIKEY_DOWN: {
            if (sysinfo_move(st, e->keycode == GUIKEY_UP ? -1 : 1)) return true;
            break;
        }
        default:
            break;
        }
        if (!e->ascii) return false;
        process_t *victim = (st->sel_pid > 0)
                          ? process_get_by_pid((pid_t)st->sel_pid) : NULL;
        /* Idle (pid 0) and kernel threads are not ours to retune. */
        if (!victim || !victim->is_user) return false;
        if (e->ascii == '+' || e->ascii == '-') {
            int prio = (int)victim->priority;
            prio += (e->ascii == '+') ? -1 : 1;      /* lower number = higher */
            if (prio < 0) prio = 0;
            if (prio > 255) prio = 255;
            victim->priority = (uint32_t)prio;
            wm_invalidate(w);
            return true;
        }
        if (e->ascii == 'n' || e->ascii == 'N') {
            int nice = (int)victim->nice;
            nice += (e->ascii == 'n') ? 1 : -1;
            if (nice < -20) nice = -20;
            if (nice > 19) nice = 19;
            victim->nice = nice;
            wm_invalidate(w);
            return true;
        }
        if (e->ascii >= '0' && e->ascii <= '7') {
            int cpu = e->ascii - '0';
            uint64_t bit = 1ULL << cpu;
            victim->cpu_affinity &= ~bit;
            if (victim->cpu_affinity == 0) victim->cpu_affinity = 0xFF;
            else if (victim->cpu_affinity == 0xFF) victim->cpu_affinity = bit;
            else victim->cpu_affinity |= bit;
            wm_invalidate(w);
            return true;
        }
    }

    return false;
}

/* Arrow-key bridge: the table is rebuilt and re-sorted on every paint, so back
 * the selection onto whatever now occupies that slot. Up to
 * SYSINFO_ROWS tries keeps every row that disappears from under the cursor
 * landing somewhere sensible instead of clearing the pick. */
static bool sysinfo_move(sysinfo_state_t *st, int delta) {
    int tries = st->row_count;
    while (tries-- > 0) {
        int idx = -1;
        for (int i = 0; i < st->row_count; i++) {
            if (st->row_pids[i] == st->sel_pid) {
                idx = i;
                break;
            }
        }
        int next;
        if (idx < 0)
            next = (delta > 0) ? 0 : st->row_count - 1;   /* nothing/local */
        else
            next = idx + delta;
        if (next < 0) { st->sel_pid = 0; return true; }
        if (next >= st->row_count) { st->sel_pid = 0; return true; }
        st->sel_pid = st->row_pids[next];
        process_t *p = process_get_by_pid((pid_t)st->sel_pid);
        if (p && p->pid != 0 && p->is_user) return true;
    }
    return false;
}

static void sysinfo_on_close(wm_window_t *w) {
    sysinfo_state_t *st = (sysinfo_state_t *)w->user;
    if (!st) return;
    kfree(st);
    w->user = NULL;
}

void app_open_sysinfo(void) {
    wm_window_t *w = wm_create("System Monitor", 170, 72, 660, 560);
    if (!w) return;
    sysinfo_state_t *st = kmalloc_tagged(sizeof(sysinfo_state_t), HEAP_TAG_GUI);
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->last_ms = timer_get_ms64();
    w->user = st;
    w->paint = sysinfo_paint;
    w->event = sysinfo_event;
    w->on_close = sysinfo_on_close;
}

/* ---- Calculator ---------------------------------------------------------- */

typedef struct {
    char    display[32];
    char    expr[48];           /* previous expression line above display */
    int64_t acc;
    char    pending_op;
    bool    clear_on_next;      /* next digit starts a fresh operand */
    bool    error;              /* divide-by-zero or overflow error */
    int     hover_idx;
    int     press_idx;
} calc_state_t;

#define CALC_COLS 4
#define CALC_ROWS 6
#define CALC_KEYS (CALC_COLS * CALC_ROWS)
#define CALC_HIST_MAX 4

static char g_calc_hist[CALC_HIST_MAX][48];
static int  g_calc_hist_cnt = 0;

static void calc_hist_push(const char *entry) {
    if (!entry || !entry[0]) return;
    if (g_calc_hist_cnt < CALC_HIST_MAX) {
        ui_strcpy(g_calc_hist[g_calc_hist_cnt++], sizeof(g_calc_hist[0]), entry);
    } else {
        for (int i = 1; i < CALC_HIST_MAX; i++)
            ui_strcpy(g_calc_hist[i - 1], sizeof(g_calc_hist[0]), g_calc_hist[i]);
        ui_strcpy(g_calc_hist[CALC_HIST_MAX - 1], sizeof(g_calc_hist[0]), entry);
    }
}

static const char *calc_btn_labels[CALC_KEYS] = {
    "C",    "<-",   "^2",   "/",
    "7",    "8",    "9",    "*",
    "4",    "5",    "6",    "-",
    "1",    "2",    "3",    "+",
    "0",    "00",   ".",    "=",
    "sqrt", "%",    "+/-",  "abs"
};

static int64_t calc_parse(const char *display) {
    int64_t v = 0;
    int sign = 1, i = 0;
    if (display[0] == '-') { sign = -1; i = 1; }
    for (; display[i]; i++) {
        if (display[i] >= '0' && display[i] <= '9')
            v = v * 10 + (display[i] - '0');
    }
    return v * sign;
}

static void calc_format(calc_state_t *st, int64_t v) {
    char buf[32];
    uint64_t mag = (v < 0) ? (uint64_t)(-(v + 1)) + 1ULL : (uint64_t)v;
    ui_utoa(mag, buf, sizeof(buf));
    if (v < 0) {
        st->display[0] = '-';
        ui_strcpy(st->display + 1, (int)sizeof(st->display) - 1, buf);
    } else {
        ui_strcpy(st->display, sizeof(st->display), buf);
    }
}

/* Integer square root (bitwise descent) — no libm in the kernel. */
static int64_t calc_isqrt(int64_t v) {
    if (v <= 0) return 0;
    int64_t root = 0;
    int64_t bit = 1LL << 62;
    while (bit > v) bit >>= 2;
    while (bit != 0) {
        if (v >= root + bit) {
            v -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
        bit >>= 2;
    }
    return root;
}

static void calc_eval(calc_state_t *st) {
    if (st->error) return;
    int64_t rhs = calc_parse(st->display);
    int64_t lhs = st->acc;
    char op = st->pending_op;

    if (op) {
        char lhs_s[24];
        ui_strcpy(lhs_s, sizeof(lhs_s), "");
        if (lhs < 0) {
            lhs_s[0] = '-';
            ui_utoa((uint64_t)(-(lhs + 1)) + 1ULL, lhs_s + 1, sizeof(lhs_s) - 1);
        } else {
            ui_utoa((uint64_t)lhs, lhs_s, sizeof(lhs_s));
        }
        snprintf(st->expr, sizeof(st->expr), "%s %c %s =", lhs_s, op, st->display);
    }

    switch (st->pending_op) {
        case '+': st->acc += rhs; break;
        case '-': st->acc -= rhs; break;
        case '*': st->acc *= rhs; break;
        case '/':
            if (rhs == 0) {
                ui_strcpy(st->display, sizeof(st->display), "Err: Div 0");
                st->acc = 0;
                st->pending_op = 0;
                st->clear_on_next = true;
                st->error = true;
                return;
            }
            if (st->acc == (-9223372036854775807LL - 1LL) && rhs == -1) {
                ui_strcpy(st->display, sizeof(st->display), "Err: Ovfl");
                st->acc = 0;
                st->pending_op = 0;
                st->clear_on_next = true;
                st->error = true;
                return;
            }
            st->acc = st->acc / rhs;
            break;
        default:  st->acc = rhs; break;
    }

    calc_format(st, st->acc);
    if (op) {
        char hbuf[48];
        snprintf(hbuf, sizeof(hbuf), "%s %s", st->expr, st->display);
        calc_hist_push(hbuf);
    }
    st->pending_op = 0;
    st->clear_on_next = true;
}

static void calc_press(calc_state_t *st, const char *label) {
    sound_play_click();

    if (strcmp(label, "C") == 0) {
        ui_strcpy(st->display, sizeof(st->display), "0");
        st->expr[0] = '\0';
        st->acc = 0;
        st->pending_op = 0;
        st->clear_on_next = true;
        st->error = false;
        return;
    }
    if (st->error) {
        /* Any digit starts fresh; ignore unary/eval ops until cleared. */
        if (!(label[0] >= '0' && label[0] <= '9')) return;
        st->error = false;
        st->display[0] = 0;
        st->clear_on_next = false;
    }
    if (strcmp(label, "<-") == 0) {
        int len = (int)strlen(st->display);
        if (len > 1) {
            st->display[len - 1] = 0;
        } else if (st->display[0] != '0') {
            ui_strcpy(st->display, sizeof(st->display), "0");
        }
        return;
    }
    if (strcmp(label, "^2") == 0) {
        int64_t v = calc_parse(st->display);
        if (v > -3037000500LL && v < 3037000500LL)   /* sqrt(INT64_MAX) bound */
            calc_format(st, v * v);
        else {
            ui_strcpy(st->display, sizeof(st->display), "Err: Ovfl");
            st->error = true;
            st->clear_on_next = true;
        }
        return;
    }
    if (strcmp(label, "sqrt") == 0) {
        int64_t v = calc_parse(st->display);
        if (v < 0) {
            ui_strcpy(st->display, sizeof(st->display), "Err: Neg");
            st->error = true;
            st->clear_on_next = true;
            return;
        }
        calc_format(st, calc_isqrt(v));
        return;
    }
    if (strcmp(label, "abs") == 0) {
        int64_t v = calc_parse(st->display);
        if (v == (-9223372036854775807LL - 1LL)) return;
        calc_format(st, v < 0 ? -v : v);
        return;
    }
    if (strcmp(label, "+/-") == 0) {
        if (st->display[0] == '-') {
            char tmp[32];
            ui_strcpy(tmp, sizeof(tmp), st->display + 1);
            ui_strcpy(st->display, sizeof(st->display), tmp);
        } else if (strcmp(st->display, "0") != 0) {
            char tmp[32];
            tmp[0] = '-';
            ui_strcpy(tmp + 1, (int)sizeof(tmp) - 1, st->display);
            ui_strcpy(st->display, sizeof(st->display), tmp);
        }
        return;
    }
    if (strcmp(label, "%") == 0) {
        calc_format(st, calc_parse(st->display) / 100);
        return;
    }
    if (strcmp(label, "=") == 0) {
        calc_eval(st);
        return;
    }
    if (label[1] == 0 && (label[0] == '+' || label[0] == '-' ||
                          label[0] == '*' || label[0] == '/')) {
        /* Classic pending-op machine: a second operator in a row just swaps
         * the pending op; otherwise the accumulated value folds into acc. */
        if (st->pending_op && !st->clear_on_next) calc_eval(st);
        else st->acc = calc_parse(st->display);
        st->pending_op = label[0];
        st->clear_on_next = true;
        {
            char acc_s[24];
            if (st->acc < 0) {
                acc_s[0] = '-';
                ui_utoa((uint64_t)(-(st->acc + 1)) + 1ULL, acc_s + 1, sizeof(acc_s) - 1);
            } else {
                ui_utoa((uint64_t)st->acc, acc_s, sizeof(acc_s));
            }
            snprintf(st->expr, sizeof(st->expr), "%s %c", acc_s, label[0]);
        }
        return;
    }

    /* Digit or number string */
    if (st->clear_on_next || strcmp(st->display, "0") == 0) {
        st->display[0] = 0;
        st->clear_on_next = false;
    }
    int len = strlen(st->display);
    if (len < 16 && !(label[0] == '.' && strchr(st->display, '.'))) {
        strcat(st->display, label);
    }
}

static void calc_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    calc_state_t *st = (calc_state_t *)w->user;
    surface_fill_rect(s, c, TH_BG_DEEP);

    /* Readout card with previous-expression line and crisp larger display */
    rect_t disp_box = { c->x + 12, c->y + 12, c->w - 24, 62 };
    surface_rounded_fill(s, &disp_box, 8, TH_SURFACE);
    surface_rounded_outline(s, &disp_box, 8, st->error ? TH_TERM_ERR : TH_BORDER, 1);

    /* Previous expression line above main readout */
    if (st->expr[0]) {
        int ew = text_width(font_mono(), st->expr);
        int ex = disp_box.x + disp_box.w - 12 - ew;
        if (ex < disp_box.x + 10) ex = disp_box.x + 10;
        text_draw_fit(s, font_mono(), ex, disp_box.y + 8, st->expr,
                      disp_box.w - 20, TH_TEXT_MUTED);
    } else if (st->pending_op) {
        char op_str[4] = { st->pending_op, 0 };
        text_draw(s, font_bold(), disp_box.x + 10, disp_box.y + 8, op_str, TH_ACCENT_PRIMARY);
    }

    if (st->error) {
        int pw = text_width(font_bold(), st->display) + 18;
        int px = disp_box.x + disp_box.w - 12 - pw;
        if (px < disp_box.x + 10) px = disp_box.x + 10;
        rect_t badge = { px, disp_box.y + 28, pw, 24 };
        surface_rounded_fill(s, &badge, 12, ui_mix(TH_SURFACE, TH_TERM_ERR, 28));
        surface_rounded_outline(s, &badge, 12, TH_TERM_ERR, 1);
        text_draw(s, font_bold(), badge.x + 9, badge.y + 5, st->display, TH_TERM_ERR);
    } else {
        const baked_font_t *df = font_bold_sized(18);
        int tw = text_width(df, st->display);
        if (tw > disp_box.w - 24) {
            df = font_bold();
            tw = text_width(df, st->display);
        }
        int tx = disp_box.x + disp_box.w - 12 - tw;
        if (tx < disp_box.x + 10) tx = disp_box.x + 10;
        int dy = (df == font_bold()) ? (disp_box.y + 33) : (disp_box.y + 29);
        text_draw(s, df, tx, dy, st->display, TH_TEXT_PRIMARY);
    }

    /* History strip (last 3-4 calculations in .bss) */
    int hist_h = (g_calc_hist_cnt > 0) ? (g_calc_hist_cnt * 13 + 8) : 0;
    if (hist_h > 0 && c->h > 300) {
        rect_t hbox = { c->x + 12, c->y + 78, c->w - 24, hist_h };
        surface_rounded_fill(s, &hbox, 6, TH_SURFACE_ALT);
        surface_rounded_outline(s, &hbox, 6, TH_BORDER, 1);
        for (int hi = 0; hi < g_calc_hist_cnt; hi++) {
            const char *hs = g_calc_hist[hi];
            int hw = text_width(font_mono(), hs);
            int hx = hbox.x + hbox.w - 8 - hw;
            if (hx < hbox.x + 6) hx = hbox.x + 6;
            text_draw_fit(s, font_mono(), hx, hbox.y + 4 + hi * 13, hs,
                          hbox.w - 12, TH_TEXT_MUTED);
        }
    }

    /* 4x6 Button Grid (bottom row is the scientific strip) */
    int start_y = c->y + 84 + ((hist_h > 0 && c->h > 300) ? hist_h + 6 : 0);
    int gap = 6;
    int bw = (c->w - 24 - (CALC_COLS - 1) * gap) / CALC_COLS;
    int bh = (c->h - (start_y - c->y) - 12 - (CALC_ROWS - 1) * gap) / CALC_ROWS;

    color_t op_base = TH_ACCENT_PRIMARY;
    color_t op_hov  = ui_mix(op_base, RGB(0xFF, 0xFF, 0xFF), 18);
    color_t op_prs  = ui_mix(op_base, RGB(0x00, 0x00, 0x00), 22);

    for (int idx = 0; idx < CALC_KEYS; idx++) {
        int row = idx / CALC_COLS;
        int col = idx % CALC_COLS;
        rect_t br = {
            c->x + 12 + col * (bw + gap),
            start_y + row * (bh + gap),
            bw, bh
        };

        bool is_op  = (col == CALC_COLS - 1);
        bool is_eq  = (idx == 19);
        bool is_clr = (idx == 0);
        bool is_top = (row == 0);
        bool is_sci = (row == CALC_ROWS - 1);
        bool hover  = (st->hover_idx == idx);
        bool press  = (st->press_idx == idx);

        color_t bg;
        color_t bd = TH_BORDER;
        color_t fg = TH_TEXT_PRIMARY;
        if (is_eq) {
            bg = press ? op_prs : (hover ? op_hov : op_base);
            bd = bg;
            fg = ui_on_color(bg);
        } else if (is_op) {
            color_t base = ui_mix(TH_SURFACE_ALT, op_base, 36);
            bg = press ? ui_mix(op_base, RGB(0x00, 0x00, 0x00), 18)
               : (hover ? ui_mix(TH_SURFACE_ALT, op_base, 54) : base);
            bd = ui_mix(TH_BORDER, op_base, 65);
            fg = hover || press ? ui_on_color(bg) : op_base;
        } else if (is_clr) {
            color_t base = ui_mix(TH_SURFACE_ALT, TH_TERM_ERR, 22);
            bg = press ? ui_mix(TH_TERM_ERR, RGB(0x00, 0x00, 0x00), 10)
               : (hover ? ui_mix(TH_SURFACE_ALT, TH_TERM_ERR, 36) : base);
            bd = ui_mix(TH_BORDER, TH_TERM_ERR, 55);
            fg = press ? RGB(0xFF, 0xFF, 0xFF) : TH_TERM_ERR;
        } else if (is_sci) {
            bg = press ? ui_mix(TH_SURFACE, TH_ACCENT_PRIMARY, 28)
               : (hover ? ui_mix(TH_SURFACE_ALT, TH_TEXT_PRIMARY, 10) : ui_mix(TH_BG_DEEP, TH_SURFACE, 65));
            fg = TH_TEXT_SECONDARY;
        } else if (is_top) {
            bg = press ? ui_mix(TH_SURFACE_ALT, TH_ACCENT_PRIMARY, 25)
               : (hover ? ui_mix(TH_SURFACE_ALT, TH_TEXT_PRIMARY, 12) : TH_SURFACE_ALT);
        } else {
            bg = press ? ui_mix(TH_SURFACE, TH_ACCENT_PRIMARY, 25)
               : (hover ? ui_mix(TH_SURFACE, TH_TEXT_PRIMARY, 10) : TH_SURFACE);
        }

        surface_rounded_fill(s, &br, 7, bg);
        surface_rounded_outline(s, &br, 7, hover ? ui_mix(bd, TH_ACCENT_PRIMARY, 55) : bd, 1);

        const char *lbl = calc_btn_labels[idx];
        int lw = text_width(font_bold(), lbl);
        text_draw(s, font_bold(), br.x + (br.w - lw) / 2, br.y + (br.h - 14) / 2, lbl, fg);
    }
}

static bool calc_event(wm_window_t *w, const gui_event_t *e) {
    calc_state_t *st = (calc_state_t *)w->user;
    rect_t c;
    wm_client_screen_rect(w, &c);

    int hist_h = (g_calc_hist_cnt > 0) ? (g_calc_hist_cnt * 13 + 8) : 0;
    int start_y = c.y + 84 + ((hist_h > 0 && c.h > 300) ? hist_h + 6 : 0);
    int gap = 6;
    int bw = (c.w - 24 - (CALC_COLS - 1) * gap) / CALC_COLS;
    int bh = (c.h - (start_y - c.y) - 12 - (CALC_ROWS - 1) * gap) / CALC_ROWS;

    if (e->type == EV_MOUSE_MOVE) {
        int old_hover = st->hover_idx;
        st->hover_idx = -1;
        for (int idx = 0; idx < CALC_KEYS; idx++) {
            int row = idx / CALC_COLS;
            int col = idx % CALC_COLS;
            rect_t br = { c.x + 12 + col * (bw + gap), start_y + row * (bh + gap), bw, bh };
            if (rect_contains_point(&br, e->x, e->y)) {
                st->hover_idx = idx;
                break;
            }
        }
        if (old_hover != st->hover_idx) wm_invalidate(w);
        return false;
    }

    if (e->type == EV_MOUSE_UP && e->button == 0) {
        if (st->press_idx != -1) {
            st->press_idx = -1;
            wm_invalidate(w);
        }
        return false;
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        for (int idx = 0; idx < CALC_KEYS; idx++) {
            int row = idx / CALC_COLS;
            int col = idx % CALC_COLS;
            rect_t br = { c.x + 12 + col * (bw + gap), start_y + row * (bh + gap), bw, bh };
            if (rect_contains_point(&br, e->x, e->y)) {
                st->press_idx = idx;
                calc_press(st, calc_btn_labels[idx]);
                wm_invalidate(w);
                return true;
            }
        }
    }

    if (e->type == EV_KEY_DOWN) {
        if (e->ascii >= '0' && e->ascii <= '9') {
            char d[2] = { (char)e->ascii, 0 };
            calc_press(st, d);
            wm_invalidate(w);
            return true;
        }
        if (e->ascii == '+' || e->ascii == '-' || e->ascii == '*' || e->ascii == '/') {
            char op[2] = { (char)e->ascii, 0 };
            calc_press(st, op);
            wm_invalidate(w);
            return true;
        }
        if (e->ascii == '.') {
            calc_press(st, ".");
            wm_invalidate(w);
            return true;
        }
        if (e->ascii == '=' || e->keycode == GUIKEY_ENTER) {
            calc_press(st, "=");
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_BACKSPACE) {
            calc_press(st, "<-");
            wm_invalidate(w);
            return true;
        }
        if (e->ascii == 'c' || e->ascii == 'C' || e->keycode == GUIKEY_DELETE) {
            calc_press(st, "C");
            wm_invalidate(w);
            return true;
        }
        if (e->ascii == '%') {
            calc_press(st, "%");
            wm_invalidate(w);
            return true;
        }
        if (e->ascii == '^') {
            calc_press(st, "^2");
            wm_invalidate(w);
            return true;
        }
        if (e->ascii == 's' || e->ascii == 'S') {
            calc_press(st, "sqrt");
            wm_invalidate(w);
            return true;
        }
        if (e->ascii == 'a' || e->ascii == 'A') {
            calc_press(st, "abs");
            wm_invalidate(w);
            return true;
        }
        if (e->ascii == 'n' || e->ascii == 'N') {
            calc_press(st, "+/-");
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_ESCAPE) {
            wm_close(w);
            return true;
        }
    }

    return false;
}

static void calc_on_close(wm_window_t *w) {
    calc_state_t *st = (calc_state_t *)w->user;
    if (!st) return;
    kfree(st);
    w->user = NULL;
}

void app_open_calculator(void) {
    wm_window_t *w = wm_create("Calculator", 240, 100, 270, 410);
    if (!w) return;
    calc_state_t *st = (calc_state_t *)kmalloc(sizeof(calc_state_t));
    if (!st) return;
    memset(st, 0, sizeof(calc_state_t));
    ui_strcpy(st->display, sizeof(st->display), "0");
    st->clear_on_next = true;
    st->hover_idx = -1;
    st->press_idx = -1;
    w->user = st;
    w->paint = calc_paint;
    w->event = calc_event;
    w->on_close = calc_on_close;
}

/* ---- Text Editor / Notepad ----------------------------------------------- */

#define ED_UNDO_MAX  64
#define ED_TEXT_MAX  4096
#define ED_LINE_H    18
#define ED_GUTTER_W  36

typedef struct {
    char   text[ED_TEXT_MAX];
    int    len;
    int    cursor;
    int    scroll_line;    /* top visible line index (0-based)                   */
    char   path[128];
    bool   dirty;
    bool   path_for_open;  /* true: Enter in path field opens; false: saves      */
    char   status[96];
    int    hover_action;   /* 0 none, 1 new, 2 open, 3 save, 4 save as, 5 clear, 6 undo, 7 redo */
    bool   sel_active;     /* shift+arrows selection is live                     */
    int    sel_anchor;     /* selection start (caret may be either end)          */
    bool   find_open;      /* Ctrl+F find bar visible                            */
    char   find_query[48]; /* active substring query                             */
    int    find_match_pos; /* -1 none, else index in text                        */
    int    find_match_cnt; /* total matches in buffer                            */
    int    find_match_idx; /* 1-based current match index                        */
    wg_textfield_t path_field;
    wm_window_t   *win;
    /* Syntax highlighting (View > Syntax Highlighting). The per-character
     * classes are re-scanned only when the text (or the mode) changes. */
    bool     syntax_on;
    bool     hl_valid;
    bool     hl_on;        /* highlighting was applied for the last scan     */
    uint32_t hl_hash;      /* FNV-1a of the buffer that produced hl_kind[]   */
    int      hl_len;
    uint8_t  hl_kind[ED_TEXT_MAX];
    /* Undo / redo rings: lazily allocated text snapshots. */
    char  *undo_text[ED_UNDO_MAX];
    int    undo_len[ED_UNDO_MAX];
    int    undo_cursor[ED_UNDO_MAX];
    int    undo_head, undo_count;
    char  *redo_text[ED_UNDO_MAX];
    int    redo_len[ED_UNDO_MAX];
    int    redo_cursor[ED_UNDO_MAX];
    int    redo_head, redo_count;
} editor_state_t;

/* Menu bar owned by the desktop (same static pattern as About). */
static wm_window_t *editor_win;
static wg_menubar_t editor_bar;
static wg_menu_t    editor_file_menu;
static wg_menu_t    editor_edit_menu;
static wg_menu_t    editor_view_menu;
static char         editor_view_lang[24];

/* Window chrome layout, client-relative (origin 0,0 = client top-left). */
typedef struct {
    rect_t r_new, r_open, r_save, r_saveas, r_clear, r_undo, r_redo;
    rect_t r_path, r_gutter, r_body, r_status;
} editor_layout_t;

static void editor_find_update(editor_state_t *st, bool jump_next) {
    int qlen = (int)strlen(st->find_query);
    if (qlen <= 0) {
        st->find_match_pos = -1;
        st->find_match_cnt = 0;
        st->find_match_idx = 0;
        return;
    }
    int cnt = 0, first = -1, next = -1, idx_of_cur = 0;
    int start_search = jump_next ? (st->cursor + 1) : st->cursor;
    for (int i = 0; i + qlen <= st->len; i++) {
        bool ok = true;
        for (int j = 0; j < qlen; j++) {
            char a = st->text[i + j], b = st->find_query[j];
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
            if (a != b) { ok = false; break; }
        }
        if (ok) {
            cnt++;
            if (first < 0) first = i;
            if (next < 0 && i >= start_search) {
                next = i;
                idx_of_cur = cnt;
            }
        }
    }
    st->find_match_cnt = cnt;
    if (cnt == 0) {
        st->find_match_pos = -1;
        st->find_match_idx = 0;
        return;
    }
    if (next < 0) { next = first; idx_of_cur = 1; }
    st->find_match_pos = next;
    st->find_match_idx = idx_of_cur;
    st->cursor = next;
    st->sel_anchor = next;
    st->sel_active = true;
    /* Keep selection highlighted cleanly */
    st->cursor = next + qlen;
}

static void editor_layout_ex(editor_layout_t *L, int w, int h, bool find_open) {
    int y0 = WM_MENUBAR_H;
    int by = y0 + 6;
    int extra = find_open ? 30 : 0;
    int bh = h - y0 - 100 - extra;
    if (bh < 16) bh = 16;

    L->r_new    = rect_make(12, by, 52, 28);
    L->r_open   = rect_make(72, by, 52, 28);
    L->r_save   = rect_make(132, by, 52, 28);
    L->r_saveas = rect_make(192, by, 68, 28);
    L->r_clear  = rect_make(268, by, 52, 28);
    L->r_undo   = rect_make(w - 124, by, 52, 28);
    L->r_redo   = rect_make(w - 64, by, 52, 28);
    if (L->r_undo.x < L->r_clear.x + L->r_clear.w + 8)
        L->r_undo.x = L->r_clear.x + L->r_clear.w + 8;
    L->r_redo.x = L->r_undo.x + 60;
    L->r_path   = rect_make(56, y0 + 42, w - 68, 26);
    L->r_gutter = rect_make(0, y0 + 76 + extra, ED_GUTTER_W, bh);
    L->r_body   = rect_make(ED_GUTTER_W, y0 + 76 + extra, w - ED_GUTTER_W, bh);
    L->r_status = rect_make(0, h - 24, w, 24);
}

static rect_t editor_at(rect_t r, int dx, int dy) {
    r.x += dx;
    r.y += dy;
    return r;
}

static int editor_button_at(const editor_layout_t *L, int x, int y) {
    if (rect_contains_point(&L->r_new, x, y)) return 1;
    if (rect_contains_point(&L->r_open, x, y)) return 2;
    if (rect_contains_point(&L->r_save, x, y)) return 3;
    if (rect_contains_point(&L->r_saveas, x, y)) return 4;
    if (rect_contains_point(&L->r_clear, x, y)) return 5;
    if (rect_contains_point(&L->r_undo, x, y)) return 6;
    if (rect_contains_point(&L->r_redo, x, y)) return 7;
    return 0;
}

/* ---- syntax highlighting -------------------------------------------------- */

/* Per-character class, painted with a theme token. Plain keeps TH_TEXT_PRIMARY. */
#define ED_HL_PLAIN    0
#define ED_HL_KEYWORD  1
#define ED_HL_TYPE     2
#define ED_HL_STRING   3
#define ED_HL_COMMENT  4
#define ED_HL_NUMBER   5
#define ED_HL_PREPROC  6

static const char *const ed_keywords[] = {
    "int", "char", "void", "if", "else", "for", "while", "return", "struct",
    "typedef", "static", "const", "unsigned", "sizeof", "break", "continue",
    "switch", "case", "default", "do", "enum", "union", "goto",
};

static const char *const ed_types[] = {
    "uint8_t", "uint16_t", "uint32_t", "uint64_t", "size_t", "bool",
    "true", "false", "NULL",
};

static bool ed_ident_start(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_';
}

static bool ed_ident_char(char ch) {
    return ed_ident_start(ch) || (ch >= '0' && ch <= '9');
}

static bool ed_hex_digit(char ch) {
    return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') ||
           (ch >= 'A' && ch <= 'F') || ch == 'x' || ch == 'X';
}

static bool ed_word_in(const char *const *list, int n, const char *w, int len) {
    for (int i = 0; i < n; i++) {
        if ((int)strlen(list[i]) == len && strncmp(list[i], w, (size_t)len) == 0)
            return true;
    }
    return false;
}

static void ed_mark(uint8_t *hl, int from, int to, uint8_t kind) {
    for (int k = from; k < to; k++) hl[k] = kind;
}

/* Cheap content fingerprint so an unchanged buffer is not re-scanned. */
static uint32_t ed_hash(const char *t, int n) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) {
        h ^= (uint8_t)t[i];
        h *= 16777619u;
    }
    return h;
}

/* Highlighting applies to C sources only: .c / .h, with the toggle on. */
static bool editor_source_is_c(const editor_state_t *st) {
    const char *dot = strrchr(st->path, '.');
    if (!dot) return false;
    return strcmp(dot, ".c") == 0 || strcmp(dot, ".h") == 0 ||
           strcmp(dot, ".C") == 0 || strcmp(dot, ".H") == 0;
}

static bool editor_highlight_on(const editor_state_t *st) {
    return st->syntax_on && editor_source_is_c(st);
}

/* One pass over the buffer: comments, strings, numbers, preprocessor lines,
 * and word classification. Everything else stays ED_HL_PLAIN. */
static void editor_hl_scan(editor_state_t *st) {
    const char *t = st->text;
    int n = st->len;
    uint8_t *hl = st->hl_kind;
    if (n > (int)sizeof(st->hl_kind)) n = (int)sizeof(st->hl_kind);
    for (int i = 0; i < n; i++) hl[i] = ED_HL_PLAIN;

    int i = 0;
    while (i < n) {
        if (t[i] == ' ' || t[i] == '\t' || t[i] == '\r' || t[i] == '\n') {
            i++;
            continue;
        }

        /* Preprocessor directive: '#' preceded only by whitespace on its line,
         * joined across backslash-continued physical lines. */
        if (t[i] == '#') {
            int ls = i;
            while (ls > 0 && t[ls - 1] != '\n') ls--;
            bool lead_only = true;
            for (int k = ls; k < i; k++) {
                if (t[k] != ' ' && t[k] != '\t') { lead_only = false; break; }
            }
            if (lead_only) {
                int j = i, e = i;
                for (;;) {
                    while (e < n && t[e] != '\n') e++;
                    ed_mark(hl, j, e, ED_HL_PREPROC);
                    if (e < n && e > j && t[e - 1] == '\\') {
                        hl[e] = ED_HL_PREPROC;
                        e = j = e + 1;
                        continue;
                    }
                    break;
                }
                i = e;
                continue;
            }
        }

        if (t[i] == '/' && i + 1 < n && t[i + 1] == '/') {
            int e = i;
            while (e < n && t[e] != '\n') e++;
            ed_mark(hl, i, e, ED_HL_COMMENT);
            i = e;
            continue;
        }
        if (t[i] == '/' && i + 1 < n && t[i + 1] == '*') {
            int e = i + 2;
            while (e + 1 < n && !(t[e] == '*' && t[e + 1] == '/')) e++;
            e = (e + 1 < n) ? e + 2 : n;
            ed_mark(hl, i, e, ED_HL_COMMENT);
            i = e;
            continue;
        }

        if (t[i] == '"' || t[i] == '\'') {
            char q = t[i];
            int e = i + 1;
            while (e < n && t[e] != q && t[e] != '\n') {
                if (t[e] == '\\' && e + 1 < n && t[e + 1] != '\n') e++;
                e++;
            }
            if (e < n && t[e] == q) e++;
            ed_mark(hl, i, e, ED_HL_STRING);
            i = e;
            continue;
        }

        if (t[i] >= '0' && t[i] <= '9') {
            int e = i;
            while (e < n && t[e] >= '0' && t[e] <= '9') e++;
            if (e < n && (t[e] == 'x' || t[e] == 'X')) {
                e++;
                while (e < n && ed_hex_digit(t[e])) e++;
            } else {
                if (e < n && t[e] == '.') {
                    e++;
                    while (e < n && t[e] >= '0' && t[e] <= '9') e++;
                }
                if (e < n && (t[e] == 'e' || t[e] == 'E')) {
                    e++;
                    if (e < n && (t[e] == '+' || t[e] == '-')) e++;
                    while (e < n && t[e] >= '0' && t[e] <= '9') e++;
                }
            }
            while (e < n && (t[e] == 'u' || t[e] == 'U' || t[e] == 'l' ||
                             t[e] == 'L' || t[e] == 'f' || t[e] == 'F')) e++;
            ed_mark(hl, i, e, ED_HL_NUMBER);
            i = e;
            continue;
        }

        if (ed_ident_start(t[i])) {
            int e = i;
            while (e < n && ed_ident_char(t[e])) e++;
            int wlen = e - i;
            if (ed_word_in(ed_keywords, (int)(sizeof(ed_keywords) / sizeof(ed_keywords[0])),
                           t + i, wlen))
                ed_mark(hl, i, e, ED_HL_KEYWORD);
            else if (ed_word_in(ed_types, (int)(sizeof(ed_types) / sizeof(ed_types[0])),
                                t + i, wlen))
                ed_mark(hl, i, e, ED_HL_TYPE);
            i = e;
            continue;
        }

        i++;
    }
}

/* Re-scan on edit only: the fingerprint plus the mode decide staleness. */
static void editor_hl_refresh(editor_state_t *st) {
    int n = st->len;
    if (n > (int)sizeof(st->hl_kind)) n = (int)sizeof(st->hl_kind);
    bool want = editor_highlight_on(st);
    if (st->hl_valid && st->hl_on == want) {
        uint32_t h = ed_hash(st->text, n);
        if (h == st->hl_hash) return;
        st->hl_hash = h;
    }
    if (want) {
        editor_hl_scan(st);
        int cap = (int)sizeof(st->hl_kind);
        st->hl_len = st->len;
        if (st->hl_len > cap) st->hl_len = cap;
        st->hl_hash = ed_hash(st->text, n);
    } else {
        st->hl_len = 0;
        st->hl_hash = 0;
    }
    st->hl_on = want;
    st->hl_valid = true;
}

static color_t editor_char_color(const editor_state_t *st, int i) {
    if (!st->hl_on || i < 0 || i >= st->hl_len) return TH_TEXT_PRIMARY;
    switch (st->hl_kind[i]) {
        case ED_HL_KEYWORD: return TH_ACCENT_PRIMARY;
        case ED_HL_TYPE:    return TH_TERM_WARN;
        case ED_HL_STRING:  return TH_TERM_OK;
        case ED_HL_COMMENT: return TH_TEXT_MUTED;
        case ED_HL_NUMBER:  return TH_TERM_ERR;
        case ED_HL_PREPROC: return TH_TEXT_DIM;
        default:            return TH_TEXT_PRIMARY;
    }
}

/* ---- undo / redo ring buffers -------------------------------------------- */

static void editor_snap_push(char *texts[ED_UNDO_MAX], int *lens, int *cursors,
                             int *head, int *count,
                             const char *buf, int len, int cursor) {
    char *copy = (char *)kmalloc((size_t)len + 1);
    if (!copy) return;
    int idx = *head;
    if (*count == ED_UNDO_MAX) {
        if (texts[idx]) kfree(texts[idx]);
    } else {
        (*count)++;
    }
    memcpy(copy, buf, (size_t)len);
    copy[len] = '\0';
    texts[idx] = copy;
    lens[idx] = len;
    cursors[idx] = cursor;
    *head = (idx + 1) % ED_UNDO_MAX;
}

static bool editor_snap_pop(char *texts[ED_UNDO_MAX], int *lens, int *cursors,
                            int *head, int *count, editor_state_t *st) {
    if (*count <= 0) return false;
    int idx = (*head - 1 + ED_UNDO_MAX) % ED_UNDO_MAX;
    char *buf = texts[idx];
    if (!buf) {
        *head = idx;
        (*count)--;
        return false;
    }
    int len = lens[idx];
    if (len > (int)sizeof(st->text) - 1) len = (int)sizeof(st->text) - 1;
    memcpy(st->text, buf, (size_t)len);
    st->text[len] = '\0';
    st->len = len;
    st->cursor = cursors[idx];
    if (st->cursor > st->len) st->cursor = st->len;
    if (st->cursor < 0) st->cursor = 0;
    kfree(buf);
    texts[idx] = NULL;
    *head = idx;
    (*count)--;
    return true;
}

static void editor_snap_discard_all(char *texts[ED_UNDO_MAX], int *count, int *head) {
    for (int i = 0; i < ED_UNDO_MAX; i++)
        if (texts[i]) { kfree(texts[i]); texts[i] = NULL; }
    *count = 0;
    *head = 0;
}

/* Snapshot before an edit boundary and drop the redo future. */
static void editor_snapshot(editor_state_t *st) {
    editor_snap_push(st->undo_text, st->undo_len, st->undo_cursor,
                     &st->undo_head, &st->undo_count, st->text, st->len, st->cursor);
    editor_snap_discard_all(st->redo_text, &st->redo_count, &st->redo_head);
}

static void editor_undo(editor_state_t *st) {
    if (st->undo_count <= 0) {
        ui_strcpy(st->status, sizeof(st->status), "Nothing to undo");
        sound_play_click();
        return;
    }
    editor_snap_push(st->redo_text, st->redo_len, st->redo_cursor,
                     &st->redo_head, &st->redo_count, st->text, st->len, st->cursor);
    if (!editor_snap_pop(st->undo_text, st->undo_len, st->undo_cursor,
                         &st->undo_head, &st->undo_count, st))
        return;
    st->sel_active = false;
    ui_strcpy(st->status, sizeof(st->status), "Undo");
    sound_play_click();
}

static void editor_redo(editor_state_t *st) {
    if (st->redo_count <= 0) {
        ui_strcpy(st->status, sizeof(st->status), "Nothing to redo");
        sound_play_click();
        return;
    }
    editor_snap_push(st->undo_text, st->undo_len, st->undo_cursor,
                     &st->undo_head, &st->undo_count, st->text, st->len, st->cursor);
    if (!editor_snap_pop(st->redo_text, st->redo_len, st->redo_cursor,
                         &st->redo_head, &st->redo_count, st))
        return;
    st->sel_active = false;
    ui_strcpy(st->status, sizeof(st->status), "Redo");
    sound_play_click();
}

/* ---- selection / clipboard ------------------------------------------------ */

static void editor_sel_range(const editor_state_t *st, int *lo, int *hi) {
    if (!st->sel_active || st->sel_anchor == st->cursor) {
        *lo = *hi = st->cursor;
        return;
    }
    if (st->sel_anchor < st->cursor) {
        *lo = st->sel_anchor;
        *hi = st->cursor;
    } else {
        *lo = st->cursor;
        *hi = st->sel_anchor;
    }
}

/* Remove the selected span; call editor_snapshot() first. */
static void editor_sel_delete(editor_state_t *st) {
    int lo, hi;
    editor_sel_range(st, &lo, &hi);
    st->sel_active = false;
    if (lo >= hi) return;
    int span = hi - lo;
    for (int i = lo; i + span <= st->len; i++) st->text[i] = st->text[i + span];
    st->len -= span;
    st->text[st->len] = '\0';
    st->cursor = lo;
    st->dirty = true;
}

static bool editor_word_char(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
           (ch >= '0' && ch <= '9') || ch == '_';
}

/* Word under the caret (used when there is no active selection). */
static void editor_word_at(editor_state_t *st, int *lo, int *hi) {
    int i = st->cursor;
    if (i > st->len) i = st->len;
    int s = i, e = i;
    while (s > 0 && editor_word_char(st->text[s - 1])) s--;
    while (e < st->len && editor_word_char(st->text[e])) e++;
    if (s == e) s = e = i;
    *lo = s;
    *hi = e;
}

static void editor_insert(editor_state_t *st, char ch) {
    if (st->len >= (int)sizeof(st->text) - 2) return;
    for (int i = st->len; i >= st->cursor; i--) st->text[i + 1] = st->text[i];
    st->text[st->cursor++] = ch;
    st->len++;
    st->dirty = true;
}

static void editor_copy(editor_state_t *st) {
    int lo, hi;
    if (st->sel_active) editor_sel_range(st, &lo, &hi);
    else editor_word_at(st, &lo, &hi);
    if (hi <= lo) {
        ui_strcpy(st->status, sizeof(st->status), "Nothing to copy");
        sound_play_click();
        return;
    }
    int n = hi - lo;
    char *buf = (char *)kmalloc((size_t)n + 1);
    if (!buf) {
        ui_strcpy(st->status, sizeof(st->status), "Out of memory");
        return;
    }
    memcpy(buf, st->text + lo, (size_t)n);
    buf[n] = '\0';
    clipboard_set(buf, (size_t)n);
    kfree(buf);
    snprintf(st->status, sizeof(st->status), "Copied %d chars", n);
    sound_play_click();
}

static void editor_cut(editor_state_t *st) {
    int lo, hi;
    if (st->sel_active) editor_sel_range(st, &lo, &hi);
    else editor_word_at(st, &lo, &hi);
    if (hi <= lo) {
        ui_strcpy(st->status, sizeof(st->status), "Nothing to cut");
        sound_play_click();
        return;
    }
    int n = hi - lo;
    char *buf = (char *)kmalloc((size_t)n + 1);
    if (!buf) {
        ui_strcpy(st->status, sizeof(st->status), "Out of memory");
        return;
    }
    memcpy(buf, st->text + lo, (size_t)n);
    buf[n] = '\0';
    clipboard_set(buf, (size_t)n);
    kfree(buf);
    editor_snapshot(st);
    st->sel_active = true;
    st->sel_anchor = lo;
    st->cursor = hi;
    editor_sel_delete(st);
    snprintf(st->status, sizeof(st->status), "Cut %d chars", n);
    sound_play_click();
}

static void editor_paste(editor_state_t *st) {
    const char *clip = clipboard_get_text();
    if (!clip || !*clip) {
        ui_strcpy(st->status, sizeof(st->status), "Clipboard is empty");
        sound_play_click();
        return;
    }
    editor_snapshot(st);
    if (st->sel_active) editor_sel_delete(st);
    int pasted = 0;
    for (const char *p = clip; *p; p++) {
        char ch = *p;
        if (ch == '\r') {
            if (p[1] == '\n') continue;
            ch = '\n';
        }
        if (st->len < (int)sizeof(st->text) - 2) {
            editor_insert(st, ch);
            pasted++;
        }
    }
    snprintf(st->status, sizeof(st->status), "Pasted %d chars", pasted);
    sound_play_click();
}

static void editor_select_all(editor_state_t *st) {
    st->sel_active = true;
    st->sel_anchor = 0;
    st->cursor = st->len;
    ui_strcpy(st->status, sizeof(st->status), "Selected all");
    sound_play_click();
}

/* ---- caret movement ------------------------------------------------------ */

static int editor_line_start(const editor_state_t *st, int pos) {
    while (pos > 0 && st->text[pos - 1] != '\n') pos--;
    return pos;
}

static int editor_line_end(const editor_state_t *st, int pos) {
    while (pos < st->len && st->text[pos] != '\n') pos++;
    return pos;
}

static int editor_col(const editor_state_t *st, int pos) {
    return pos - editor_line_start(st, pos);
}

static int editor_caret_up(editor_state_t *st) {
    int col = editor_col(st, st->cursor);
    int ls = editor_line_start(st, st->cursor);
    if (ls == 0) return st->cursor;
    int prev_end = ls - 1;
    int prev_start = editor_line_start(st, prev_end);
    int plen = prev_end - prev_start;
    return prev_start + (col < plen ? col : plen);
}

static int editor_caret_down(editor_state_t *st) {
    int col = editor_col(st, st->cursor);
    int le = editor_line_end(st, st->cursor);
    if (le >= st->len) return st->cursor;
    int next_start = le + 1;
    int next_end = editor_line_end(st, next_start);
    int nlen = next_end - next_start;
    return next_start + (col < nlen ? col : nlen);
}

static int editor_total_lines(const editor_state_t *st) {
    int lines = 1;
    for (int i = 0; i < st->len; i++)
        if (st->text[i] == '\n') lines++;
    return lines;
}

static int editor_caret_line_idx(const editor_state_t *st) {
    int line = 0;
    for (int i = 0; i < st->cursor && i < st->len; i++)
        if (st->text[i] == '\n') line++;
    return line;
}

static void editor_ensure_visible(editor_state_t *st, int body_h) {
    int vis = (body_h - 12) / ED_LINE_H;
    if (vis < 1) vis = 1;
    int cl = editor_caret_line_idx(st);
    if (cl < st->scroll_line) st->scroll_line = cl;
    if (cl >= st->scroll_line + vis) st->scroll_line = cl - vis + 1;
    int max_sc = editor_total_lines(st) - vis;
    if (max_sc < 0) max_sc = 0;
    if (st->scroll_line > max_sc) st->scroll_line = max_sc;
    if (st->scroll_line < 0) st->scroll_line = 0;
}

static void editor_update_title(editor_state_t *st) {
    if (!st || !st->win) return;
    const char *base = strrchr(st->path, '/');
    base = (base && base[1]) ? (base + 1) : (st->path[0] ? st->path : "untitled");
    snprintf(st->win->title, WM_TITLE_MAX, "Text Editor - %s%s",
             base, st->dirty ? " *" : "");
}

/* Map a click inside the body rect to a character index. */
static int editor_index_at(editor_state_t *st, int x, int y, const rect_t *body) {
    int row = st->scroll_line + (y - (body->y + 8)) / ED_LINE_H;
    int col = (x - (body->x + 10)) / 8;
    if (row < 0) row = 0;
    if (col < 0) col = 0;
    int r = 0, c = 0;
    for (int i = 0; i < st->len; i++) {
        if (r == row && c >= col) return i;
        if (st->text[i] == '\n') {
            if (r == row) return i;
            r++;
            c = 0;
            continue;
        }
        c++;
    }
    return st->len;
}

/* ---- document operations ------------------------------------------------- */

static void editor_new_doc(editor_state_t *st) {
    editor_snapshot(st);
    memset(st->text, 0, sizeof(st->text));
    st->len = 0;
    st->cursor = 0;
    st->scroll_line = 0;
    st->sel_active = false;
    st->dirty = false;
    editor_update_title(st);
    ui_strcpy(st->status, sizeof(st->status), "New document created");
    sound_play_click();
}

static void editor_clear_doc(editor_state_t *st) {
    editor_snapshot(st);
    memset(st->text, 0, sizeof(st->text));
    st->len = 0;
    st->cursor = 0;
    st->scroll_line = 0;
    st->sel_active = false;
    st->dirty = true;
    editor_update_title(st);
    ui_strcpy(st->status, sizeof(st->status), "Buffer cleared");
    sound_play_click();
}

static void editor_open(editor_state_t *st) {
    vfs_node_t *n = vfs_resolve_path(st->path);
    if (!n || !(n->flags & VFS_FILE)) {
        snprintf(st->status, sizeof(st->status), "Cannot open %s", st->path);
        sound_play_click();
        return;
    }
    editor_snapshot(st);
    st->len = 0;
    st->text[0] = '\0';
    uint8_t buf[512];
    uint32_t off = 0;
    while (off < n->length && st->len < (int)sizeof(st->text) - 1) {
        uint32_t chunk = n->length - off;
        if (chunk > sizeof(buf)) chunk = sizeof(buf);
        int got = vfs_read(n, off, chunk, buf);
        if (got <= 0) break;
        if (st->len + got >= (int)sizeof(st->text))
            got = (int)sizeof(st->text) - 1 - st->len;
        memcpy(st->text + st->len, buf, (size_t)got);
        st->len += got;
        off += (uint32_t)got;
    }
    st->text[st->len] = '\0';
    st->cursor = 0;
    st->scroll_line = 0;
    st->sel_active = false;
    st->dirty = false;
    st->hl_valid = false;
    wg_textfield_set(&st->path_field, st->path);
    editor_update_title(st);
    snprintf(st->status, sizeof(st->status), "Opened %s", st->path);
    sound_play_chime();
}

/* Write the buffer to st->path: overwrite an existing file, otherwise create
 * it in the parent directory. */
static void editor_save(editor_state_t *st) {
    vfs_node_t *f = vfs_resolve_path(st->path);
    if (!f || !(f->flags & VFS_FILE)) {
        char dirpath[128];
        const char *name;
        const char *slash = strrchr(st->path, '/');
        if (!slash) {
            ui_strcpy(dirpath, sizeof(dirpath), "/");
            name = st->path;
        } else if (slash == st->path) {
            dirpath[0] = '/';
            dirpath[1] = '\0';
            name = slash + 1;
        } else {
            size_t dlen = (size_t)(slash - st->path);
            if (dlen > sizeof(dirpath) - 1) dlen = sizeof(dirpath) - 1;
            memcpy(dirpath, st->path, dlen);
            dirpath[dlen] = '\0';
            name = slash + 1;
        }
        if (!*name) {
            ui_strcpy(st->status, sizeof(st->status), "Path names a directory");
            sound_play_click();
            return;
        }
        vfs_node_t *dir = vfs_resolve_path(dirpath);
        if (!dir || !(dir->flags & VFS_DIRECTORY)) {
            snprintf(st->status, sizeof(st->status), "Save error: dir not found %s", st->path);
            sound_play_click();
            return;
        }
        if (dir->create) {
            if (dir->create(dir, name, 0644) == 0 && dir->finddir) {
                f = dir->finddir(dir, name);
            }
        }
        if (!f) {
            snprintf(st->status, sizeof(st->status), "Save error: cannot create %s", st->path);
            sound_play_click();
            return;
        }
    }
    int bytes_written = vfs_write(f, 0, (uint32_t)st->len, (const uint8_t *)st->text);
    if (bytes_written != st->len) {
        snprintf(st->status, sizeof(st->status), "Save error: wrote %d of %d bytes", bytes_written, st->len);
        sound_play_click();
        return;
    }
    {
        extern int bcache_sync(void *dev);
        bcache_sync(NULL);
    }
    st->dirty = false;
    editor_update_title(st);
    snprintf(st->status, sizeof(st->status), "Saved to %s", st->path);
    kprintf("[EDITOR] save: path=%s bytes=%d result=success\n", st->path, st->len);
    sound_play_chime();
}

/* Save As: hand the caret to the path field; Enter saves to the new path. */
static void editor_save_as(editor_state_t *st) {
    st->path_for_open = false;
    st->path_field.w.focused = true;
    ui_strcpy(st->status, sizeof(st->status), "Save As: edit path, press Enter");
    sound_play_click();
}

static void editor_prompt_open(editor_state_t *st) {
    st->path_for_open = true;
    st->path_field.w.focused = true;
    ui_strcpy(st->status, sizeof(st->status), "Open: enter path, press Enter");
    sound_play_click();
}

static void editor_path_changed(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    ui_strcpy(st->path, sizeof(st->path), wg_textfield_text(&st->path_field));
    ui_strcpy(editor_view_lang, sizeof(editor_view_lang),
              editor_source_is_c(st) ? "Language: C source" : "Language: Plain text");
}

/* ---- lifecycle ----------------------------------------------------------- */

static void editor_release_state(editor_state_t *st) {
    if (!st) return;
    for (int i = 0; i < ED_UNDO_MAX; i++) {
        if (st->undo_text[i]) { kfree(st->undo_text[i]); st->undo_text[i] = NULL; }
        if (st->redo_text[i]) { kfree(st->redo_text[i]); st->redo_text[i] = NULL; }
    }
    kfree(st);
}

static void editor_detach_menu_bar(wm_window_t *w) {
    if (editor_win == w) {
        editor_win = NULL;
        desktop_set_menu_bar(NULL, NULL);
    }
}

static void editor_close(wm_window_t *w) {
    editor_state_t *st = (editor_state_t *)w->user;
    editor_detach_menu_bar(w);
    w->user = NULL;
    editor_release_state(st);
    wm_destroy(w);
}

static void editor_on_close(wm_window_t *w) {
    editor_state_t *st = (editor_state_t *)w->user;
    editor_detach_menu_bar(w);
    w->user = NULL;
    editor_release_state(st);
}

/* ---- menu bar (About pattern) -------------------------------------------- */

static void editor_after_action(editor_state_t *st) {
    if (st->win) wm_invalidate(st->win);
}

static void editor_menu_new(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    editor_new_doc(st);
    editor_after_action(st);
}

static void editor_menu_open(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    editor_open(st);
    editor_after_action(st);
}

static void editor_menu_save(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    editor_save(st);
    editor_after_action(st);
}

static void editor_menu_save_as(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    editor_save_as(st);
    editor_after_action(st);
}

static void editor_menu_close_win(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    if (st->win) editor_close(st->win);
}

static void editor_menu_undo(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    editor_undo(st);
    editor_after_action(st);
}

static void editor_menu_redo(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    editor_redo(st);
    editor_after_action(st);
}

static void editor_menu_cut(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    editor_cut(st);
    editor_after_action(st);
}

static void editor_menu_copy(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    editor_copy(st);
    editor_after_action(st);
}

static void editor_menu_paste(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    editor_paste(st);
    editor_after_action(st);
}

static void editor_menu_select_all(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    editor_select_all(st);
    editor_after_action(st);
}

static void editor_menu_syntax_toggle(wg_widget_t *w, void *user) {
    (void)w;
    editor_state_t *st = (editor_state_t *)user;
    st->syntax_on = !st->syntax_on;
    st->hl_valid = false;
    for (int i = 0; i < editor_view_menu.item_count; i++)
        if (strcmp(editor_view_menu.items[i].label, "Syntax Highlighting") == 0)
            editor_view_menu.items[i].checkmark = st->syntax_on;
    if (editor_highlight_on(st))
        ui_strcpy(st->status, sizeof(st->status), "Syntax highlighting on");
    else if (st->syntax_on)
        ui_strcpy(st->status, sizeof(st->status), "Syntax highlighting on (C sources only)");
    else
        ui_strcpy(st->status, sizeof(st->status), "Syntax highlighting off");
    sound_play_click();
    editor_after_action(st);
}

static void editor_build_menus(editor_state_t *st) {
    wg_menubar_init(&editor_bar, rect_make(0, 0, 1, WM_MENUBAR_H));

    wg_menu_t *m = &editor_file_menu;
    m->title = "File";
    m->item_count = 0;
    m->items[m->item_count++] = (wg_menu_item_t){ "New", NULL, false, false, true, NULL, editor_menu_new, st };
    m->items[m->item_count++] = (wg_menu_item_t){ "Open", NULL, false, false, true, NULL, editor_menu_open, st };
    m->items[m->item_count++] = (wg_menu_item_t){ "Save", NULL, false, false, true, NULL, editor_menu_save, st };
    m->items[m->item_count++] = (wg_menu_item_t){ "Save As", NULL, false, false, true, NULL, editor_menu_save_as, st };
    m->items[m->item_count++] = (wg_menu_item_t){ "", NULL, true, false, true, NULL, NULL, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "Close", NULL, false, false, true, NULL, editor_menu_close_win, st };
    wg_menubar_add(&editor_bar, "File", m);

    m = &editor_edit_menu;
    m->title = "Edit";
    m->item_count = 0;
    m->items[m->item_count++] = (wg_menu_item_t){ "Undo", "Ctrl+Z", false, false, true, NULL, editor_menu_undo, st };
    m->items[m->item_count++] = (wg_menu_item_t){ "Redo", "Ctrl+Y", false, false, true, NULL, editor_menu_redo, st };
    m->items[m->item_count++] = (wg_menu_item_t){ "", NULL, true, false, true, NULL, NULL, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "Cut", "Ctrl+X", false, false, true, NULL, editor_menu_cut, st };
    m->items[m->item_count++] = (wg_menu_item_t){ "Copy", "Ctrl+C", false, false, true, NULL, editor_menu_copy, st };
    m->items[m->item_count++] = (wg_menu_item_t){ "Paste", "Ctrl+V", false, false, true, NULL, editor_menu_paste, st };
    m->items[m->item_count++] = (wg_menu_item_t){ "", NULL, true, false, true, NULL, NULL, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "Select All", "Ctrl+A", false, false, true, NULL, editor_menu_select_all, st };
    wg_menubar_add(&editor_bar, "Edit", m);

    m = &editor_view_menu;
    m->title = "View";
    m->item_count = 0;
    m->items[m->item_count++] = (wg_menu_item_t){ "Syntax Highlighting", NULL, false, st->syntax_on, true, NULL, editor_menu_syntax_toggle, st };
    m->items[m->item_count++] = (wg_menu_item_t){ "", NULL, true, false, true, NULL, NULL, NULL };
    ui_strcpy(editor_view_lang, sizeof(editor_view_lang),
              editor_source_is_c(st) ? "Language: C source" : "Language: Plain text");
    m->items[m->item_count++] = (wg_menu_item_t){ editor_view_lang, NULL, false, false, false, NULL, NULL, NULL };
    wg_menubar_add(&editor_bar, "View", m);
}

/* ---- painting ------------------------------------------------------------ */

static void editor_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    editor_state_t *st = (editor_state_t *)w->user;
    if (!st) return;
    color_t bg_deep = TH_BG_DEEP;
    color_t surf    = TH_SURFACE;
    color_t surf_al = TH_SURFACE_ALT;
    color_t border  = TH_BORDER;
    color_t accent  = TH_ACCENT_PRIMARY;
    color_t txt     = TH_TEXT_PRIMARY;
    color_t muted   = TH_TEXT_SECONDARY;

    surface_fill_rect(s, c, surf);

    editor_layout_t L;
    editor_layout_ex(&L, c->w, c->h, st->find_open);

    /* Menu bar strip (the desktop paints the bar itself on top of it). */
    rect_t band = { c->x, c->y, c->w, WM_MENUBAR_H };
    surface_fill_rect(s, &band, surf_al);
    surface_fill_rect(s, &(rect_t){ c->x, c->y + WM_MENUBAR_H - 1, c->w, 1 }, border);

    /* Slim toolbar row */
    rect_t bar = { c->x, c->y + WM_MENUBAR_H, c->w, 38 };
    surface_fill_rect(s, &bar, surf_al);
    surface_fill_rect(s, &(rect_t){ c->x, bar.y + bar.h - 1, c->w, 1 }, border);

    struct { rect_t r; int id; const char *lbl; bool primary; } btns[7] = {
        { editor_at(L.r_new, c->x, c->y),    1, "New",     false },
        { editor_at(L.r_open, c->x, c->y),   2, "Open",    false },
        { editor_at(L.r_save, c->x, c->y),   3, "Save",    true  },
        { editor_at(L.r_saveas, c->x, c->y), 4, "Save As", false },
        { editor_at(L.r_clear, c->x, c->y),  5, "Clear",   false },
        { editor_at(L.r_undo, c->x, c->y),   6, "Undo",    false },
        { editor_at(L.r_redo, c->x, c->y),   7, "Redo",    false },
    };
    for (int i = 0; i < 7; i++) {
        bool hov = (st->hover_action == btns[i].id);
        color_t bg, bd, fg;
        if (btns[i].primary) {
            bg = hov ? ui_mix(accent, RGB(0xFF, 0xFF, 0xFF), 15) : accent;
            bd = bg;
            fg = ui_on_color(bg);
        } else {
            bg = hov ? ui_mix(surf_al, accent, 24) : surf;
            bd = hov ? accent : border;
            fg = txt;
        }
        surface_rounded_fill(s, &btns[i].r, 5, bg);
        surface_rounded_outline(s, &btns[i].r, 5, bd, 1);
        int lw = text_width(btns[i].primary ? font_bold() : font_ui(), btns[i].lbl);
        text_draw(s, btns[i].primary ? font_bold() : font_ui(),
                  btns[i].r.x + (btns[i].r.w - lw) / 2, btns[i].r.y + 7, btns[i].lbl, fg);
    }

    /* Path bar row + dirty indicator dot */
    rect_t prow = { c->x, c->y + WM_MENUBAR_H + 38, c->w, 38 };
    surface_fill_rect(s, &prow, ui_mix(surf, surf_al, 40));
    surface_fill_rect(s, &(rect_t){ c->x, prow.y + prow.h - 1, c->w, 1 }, border);
    if (st->dirty) {
        ui_fill_dot(s, c->x + 12, c->y + L.r_path.y + 13, 3, RGB(0xF5, 0x9E, 0x0B));
        text_draw(s, font_bold(), c->x + 20, c->y + L.r_path.y + 6, "Path", muted);
    } else {
        text_draw(s, font_ui(), c->x + 12, c->y + L.r_path.y + 6, "Path", muted);
    }
    st->path_field.w.r = editor_at(L.r_path, c->x, c->y);
    wg_paint(&st->path_field.w, s);

    /* Optional Ctrl+F Find bar */
    if (st->find_open) {
        rect_t fbar = { c->x, c->y + WM_MENUBAR_H + 76, c->w, 30 };
        surface_fill_rect(s, &fbar, surf_al);
        surface_fill_rect(s, &(rect_t){ fbar.x, fbar.y + fbar.h - 1, fbar.w, 1 }, border);
        text_draw(s, font_bold(), fbar.x + 12, fbar.y + 8, "Find", accent);
        rect_t fbox = { fbar.x + 56, fbar.y + 4, fbar.w - 190, 22 };
        if (fbox.w < 80) fbox.w = 80;
        surface_rounded_fill(s, &fbox, 4, bg_deep);
        surface_rounded_outline(s, &fbox, 4, accent, 1);
        text_draw_fit(s, font_mono(), fbox.x + 6, fbox.y + 4,
                      st->find_query[0] ? st->find_query : "type to search...",
                      fbox.w - 12, st->find_query[0] ? txt : TH_TEXT_MUTED);
        if ((timer_get_ms() / 500) % 2 == 0) {
            int cx = fbox.x + 6 + text_width(font_mono(), st->find_query);
            if (cx < fbox.x + fbox.w - 4)
                surface_fill_rect(s, &(rect_t){ cx, fbox.y + 4, 2, 14 }, accent);
        }
        char fcnt[32];
        if (!st->find_query[0]) ui_strcpy(fcnt, sizeof(fcnt), "Enter: next");
        else if (st->find_match_cnt == 0) ui_strcpy(fcnt, sizeof(fcnt), "No match");
        else snprintf(fcnt, sizeof(fcnt), "%d / %d", st->find_match_idx, st->find_match_cnt);
        text_draw(s, font_mono(), fbox.x + fbox.w + 10, fbar.y + 8, fcnt,
                  (st->find_query[0] && st->find_match_cnt == 0) ? TH_TERM_ERR : muted);
    }

    /* Line-number gutter & editor body */
    rect_t gutter = editor_at(L.r_gutter, c->x, c->y);
    rect_t body = editor_at(L.r_body, c->x, c->y);
    surface_fill_rect(s, &body, bg_deep);
    if (L.r_gutter.h > 0) {
        surface_fill_rect(s, &gutter, ui_mix(bg_deep, surf, 55));
        surface_fill_rect(s, &(rect_t){ c->x + ED_GUTTER_W, body.y, 1, L.r_body.h }, border);
    }

    /* Compute caret line index up front for active-line highlight */
    int caret_line = 1, caret_col = 0, caret_line_idx = 0;
    for (int i = 0; i < st->cursor && i < st->len; i++) {
        if (st->text[i] == '\n') { caret_line++; caret_line_idx++; caret_col = 0; }
        else caret_col++;
    }

    /* Keep scroll_line within bounds. */
    int vis_lines = (body.h - 12) / ED_LINE_H;
    if (vis_lines < 1) vis_lines = 1;
    int max_sc = editor_total_lines(st) - vis_lines;
    if (max_sc < 0) max_sc = 0;
    if (st->scroll_line > max_sc) st->scroll_line = max_sc;
    if (st->scroll_line < 0) st->scroll_line = 0;

    /* Active-line highlight */
    if (caret_line_idx >= st->scroll_line &&
        caret_line_idx < st->scroll_line + vis_lines + 1) {
        int hy = body.y + 8 + (caret_line_idx - st->scroll_line) * ED_LINE_H - 1;
        if (hy >= body.y && hy + ED_LINE_H <= body.y + body.h) {
            surface_fill_rect(s, &(rect_t){ body.x + 1, hy, body.w - 1, ED_LINE_H },
                              ui_mix(bg_deep, accent, 12));
            if (L.r_gutter.h > 0) {
                surface_fill_rect(s, &(rect_t){ gutter.x, hy, gutter.w, ED_LINE_H },
                                  ui_mix(bg_deep, accent, 16));
                surface_fill_rect(s, &(rect_t){ gutter.x, hy + 2, 2, ED_LINE_H - 4 }, accent);
            }
        }
    }

    /* Multi-line text with line numbers, selection, scrolling and caret */
    int text_x = body.x + 10;
    int cur_x = text_x;
    int cur_y = body.y + 8;
    int line_no = 1;
    int line_idx = 0;

    int sel_lo = 0, sel_hi = 0;
    editor_sel_range(st, &sel_lo, &sel_hi);
    bool sel_on = st->sel_active && sel_hi > sel_lo;

    /* Syntax highlighting: rescanned only when the buffer changed. */
    editor_hl_refresh(st);

    char lno_buf[8];
    if (line_idx >= st->scroll_line && cur_y < body.y + body.h - 4) {
        ui_utoa((uint64_t)line_no, lno_buf, sizeof(lno_buf));
        int lw = text_width(font_mono(), lno_buf);
        text_draw(s, font_mono(), c->x + ED_GUTTER_W - 6 - lw, cur_y, lno_buf,
                  (line_idx == caret_line_idx) ? accent : TH_TEXT_MUTED);
    }

    int caret_px = cur_x, caret_py = cur_y;
    bool caret_visible = false;

    for (int i = 0; i <= st->len; i++) {
        if (i == st->cursor && line_idx >= st->scroll_line && cur_y < body.y + body.h - 4) {
            caret_px = cur_x;
            caret_py = cur_y;
            caret_visible = true;
        }
        if (i == st->len) break;

        char ch = st->text[i];
        if (ch == '\n') {
            line_no++;
            line_idx++;
            cur_x = text_x;
            if (line_idx > st->scroll_line) cur_y += ED_LINE_H;
            if (line_idx >= st->scroll_line && cur_y < body.y + body.h - 4) {
                ui_utoa((uint64_t)line_no, lno_buf, sizeof(lno_buf));
                int lw = text_width(font_mono(), lno_buf);
                text_draw(s, font_mono(), c->x + ED_GUTTER_W - 6 - lw, cur_y, lno_buf,
                          (line_idx == caret_line_idx) ? accent : TH_TEXT_MUTED);
            }
        } else {
            if (line_idx >= st->scroll_line && cur_y < body.y + body.h - 4) {
                if (sel_on && i >= sel_lo && i < sel_hi)
                    surface_fill_rect(s, &(rect_t){ cur_x, cur_y, 8, ED_LINE_H }, TH_SELECTION);
                if (cur_x + 8 <= body.x + body.w - 4) {
                    char s_one[2] = { ch, 0 };
                    text_draw(s, font_mono(), cur_x, cur_y, s_one, editor_char_color(st, i));
                }
            }
            cur_x += 8; /* monospace character width */
        }
    }

    /* Blinking caret cursor */
    if (caret_visible && (timer_get_ms() / 500) % 2 == 0) {
        rect_t caret_r = { caret_px, caret_py + 1, 2, 15 };
        surface_fill_rect(s, &caret_r, accent);
    }

    /* Bottom status bar */
    rect_t status_bar = editor_at(L.r_status, c->x, c->y);
    surface_fill_rect(s, &status_bar, surf_al);
    surface_fill_rect(s, &(rect_t){ status_bar.x, status_bar.y, status_bar.w, 1 }, border);

    int mx = c->x + 12;
    if (st->dirty) {
        ui_fill_dot(s, mx + 3, status_bar.y + 12, 3, RGB(0xF5, 0x9E, 0x0B));
        mx += 12;
    }
    char meta_buf[112];
    snprintf(meta_buf, sizeof(meta_buf), "Ln %d, Col %d  |  %d bytes  |  ASCII",
             caret_line, caret_col + 1, st->len);
    if (sel_on) {
        char sel_buf[24];
        snprintf(sel_buf, sizeof(sel_buf), "  |  Sel %d", sel_hi - sel_lo);
        ui_cat(meta_buf, sizeof(meta_buf), sel_buf);
    }
    text_draw(s, font_mono(), mx, status_bar.y + 6, meta_buf, muted);

    int sx = c->x + c->w - 12 - text_width(font_ui(), st->status);
    int min_sx = mx + 16 + text_width(font_mono(), meta_buf);
    if (sx >= min_sx)
        text_draw(s, font_ui(), sx, status_bar.y + 6, st->status,
                  st->dirty ? RGB(0xF5, 0x9E, 0x0B) : accent);
}

/* ---- events -------------------------------------------------------------- */

static bool editor_event(wm_window_t *w, const gui_event_t *e) {
    editor_state_t *st = (editor_state_t *)w->user;
    if (!st) return false;
    rect_t sc;
    wm_client_screen_rect(w, &sc);
    editor_layout_t L;
    editor_layout_ex(&L, sc.w, sc.h, st->find_open);

    rect_t r_new = editor_at(L.r_new, sc.x, sc.y);
    rect_t r_open = editor_at(L.r_open, sc.x, sc.y);
    rect_t r_save = editor_at(L.r_save, sc.x, sc.y);
    rect_t r_saveas = editor_at(L.r_saveas, sc.x, sc.y);
    rect_t r_clear = editor_at(L.r_clear, sc.x, sc.y);
    rect_t r_undo = editor_at(L.r_undo, sc.x, sc.y);
    rect_t r_redo = editor_at(L.r_redo, sc.x, sc.y);
    rect_t r_path = editor_at(L.r_path, sc.x, sc.y);
    rect_t r_body = editor_at(L.r_body, sc.x, sc.y);

    if (e->type == EV_MOUSE_MOVE) {
        int old_act = st->hover_action;
        st->hover_action = editor_button_at(&L, e->x - sc.x, e->y - sc.y);
        if (old_act != st->hover_action) wm_invalidate(w);
        return false;
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        if (rect_contains_point(&r_new, e->x, e->y)) {
            editor_new_doc(st);
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&r_open, e->x, e->y)) {
            editor_open(st);
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&r_save, e->x, e->y)) {
            editor_save(st);
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&r_saveas, e->x, e->y)) {
            editor_save_as(st);
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&r_clear, e->x, e->y)) {
            editor_clear_doc(st);
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&r_undo, e->x, e->y)) {
            editor_undo(st);
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&r_redo, e->x, e->y)) {
            editor_redo(st);
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&r_path, e->x, e->y)) {
            st->path_field.w.focused = true;
            wm_invalidate(w);
            return true;
        }
        if (e->y >= r_body.y) {
            /* Click places the caret; the path field loses focus. */
            st->path_field.w.focused = false;
            st->sel_active = false;
            st->cursor = editor_index_at(st, e->x, e->y, &r_body);
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
        st->path_field.w.focused = false;
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_MOUSE_SCROLL) {
        int step = (e->scroll > 0) ? -3 : 3;
        int vis = (r_body.h - 12) / ED_LINE_H;
        if (vis < 1) vis = 1;
        int max_sc = editor_total_lines(st) - vis;
        if (max_sc < 0) max_sc = 0;
        st->scroll_line += step;
        if (st->scroll_line < 0) st->scroll_line = 0;
        if (st->scroll_line > max_sc) st->scroll_line = max_sc;
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_KEY_DOWN) {
        bool ctrl = (e->modifiers & KMOD_CTRL) != 0;
        bool shift = (e->modifiers & KMOD_SHIFT) != 0;

        if (ctrl) {
            switch (e->keycode) {
                case KEY_S:
                    if (shift) editor_save_as(st);
                    else editor_save(st);
                    wm_invalidate(w);
                    return true;
                case KEY_O: editor_prompt_open(st); wm_invalidate(w); return true;
                case KEY_N: editor_new_doc(st); wm_invalidate(w); return true;
                case KEY_F:
                    st->find_open = !st->find_open;
                    st->path_field.w.focused = false;
                    if (st->find_open) {
                        editor_find_update(st, false);
                        editor_ensure_visible(st, r_body.h);
                    }
                    wm_invalidate(w);
                    return true;
                case KEY_C: editor_copy(st); wm_invalidate(w); return true;
                case KEY_X: editor_cut(st); editor_update_title(st); wm_invalidate(w); return true;
                case KEY_V: editor_paste(st); editor_ensure_visible(st, r_body.h); editor_update_title(st); wm_invalidate(w); return true;
                case KEY_Z: editor_undo(st); editor_ensure_visible(st, r_body.h); editor_update_title(st); wm_invalidate(w); return true;
                case KEY_Y: editor_redo(st); editor_ensure_visible(st, r_body.h); editor_update_title(st); wm_invalidate(w); return true;
                case KEY_A: editor_select_all(st); wm_invalidate(w); return true;
                default: return false;
            }
        }

        /* While the Find bar is open and path field isn't focused, handle find keys. */
        if (st->find_open && !st->path_field.w.focused) {
            if (e->keycode == GUIKEY_ESCAPE) {
                st->find_open = false;
                wm_invalidate(w);
                return true;
            }
            if (e->keycode == GUIKEY_ENTER || e->ascii == '\r') {
                editor_find_update(st, true);
                editor_ensure_visible(st, r_body.h);
                wm_invalidate(w);
                return true;
            }
            if (e->keycode == GUIKEY_BACKSPACE || e->ascii == '\b') {
                int qlen = (int)strlen(st->find_query);
                if (qlen > 0) st->find_query[qlen - 1] = '\0';
                editor_find_update(st, false);
                editor_ensure_visible(st, r_body.h);
                wm_invalidate(w);
                return true;
            }
            if (e->ascii >= 32 && e->ascii < 127) {
                int qlen = (int)strlen(st->find_query);
                if (qlen < (int)sizeof(st->find_query) - 1) {
                    st->find_query[qlen] = (char)e->ascii;
                    st->find_query[qlen + 1] = '\0';
                    editor_find_update(st, false);
                    editor_ensure_visible(st, r_body.h);
                }
                wm_invalidate(w);
                return true;
            }
        }

        /* While the path field has focus it takes the editing keys. */
        if (st->path_field.w.focused) {
            if (e->keycode == GUIKEY_TAB || e->keycode == GUIKEY_ESCAPE) {
                st->path_field.w.focused = false;
                wm_invalidate(w);
                return true;
            }
            if (e->keycode == GUIKEY_ENTER || e->ascii == '\r') {
                ui_strcpy(st->path, sizeof(st->path), wg_textfield_text(&st->path_field));
                st->path_field.w.focused = false;
                if (st->path_for_open) editor_open(st);
                else editor_save(st);
                wm_invalidate(w);
                return true;
            }
            if (wg_event(&st->path_field.w, e)) {
                ui_strcpy(st->path, sizeof(st->path), wg_textfield_text(&st->path_field));
                wm_invalidate(w);
                return true;
            }
        }

        if (e->keycode == GUIKEY_ESCAPE) {
            editor_close(w);
            return true;
        }

        if (e->keycode == GUIKEY_LEFT) {
            if (shift && !st->sel_active) {
                st->sel_anchor = st->cursor;
                st->sel_active = true;
            }
            if (st->cursor > 0) st->cursor--;
            if (!shift) st->sel_active = false;
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_RIGHT) {
            if (shift && !st->sel_active) {
                st->sel_anchor = st->cursor;
                st->sel_active = true;
            }
            if (st->cursor < st->len) st->cursor++;
            if (!shift) st->sel_active = false;
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_UP) {
            if (shift && !st->sel_active) {
                st->sel_anchor = st->cursor;
                st->sel_active = true;
            }
            st->cursor = editor_caret_up(st);
            if (!shift) st->sel_active = false;
            editor_ensure_visible(st, r_body.h);
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_DOWN) {
            if (shift && !st->sel_active) {
                st->sel_anchor = st->cursor;
                st->sel_active = true;
            }
            st->cursor = editor_caret_down(st);
            if (!shift) st->sel_active = false;
            editor_ensure_visible(st, r_body.h);
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_HOME) {
            if (shift && !st->sel_active) {
                st->sel_anchor = st->cursor;
                st->sel_active = true;
            }
            st->cursor = editor_line_start(st, st->cursor);
            if (!shift) st->sel_active = false;
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_END) {
            if (shift && !st->sel_active) {
                st->sel_anchor = st->cursor;
                st->sel_active = true;
            }
            st->cursor = editor_line_end(st, st->cursor);
            if (!shift) st->sel_active = false;
            wm_invalidate(w);
            return true;
        }

        if (e->keycode == GUIKEY_BACKSPACE) {
            if (st->sel_active) {
                editor_snapshot(st);
                editor_sel_delete(st);
            } else if (st->cursor > 0) {
                editor_snapshot(st);
                for (int i = st->cursor - 1; i < st->len; i++)
                    st->text[i] = st->text[i + 1];
                st->cursor--;
                st->len--;
                st->text[st->len] = '\0';
                st->dirty = true;
            }
            editor_ensure_visible(st, r_body.h);
            editor_update_title(st);
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_DELETE) {
            if (st->sel_active) {
                editor_snapshot(st);
                editor_sel_delete(st);
            } else if (st->cursor < st->len) {
                editor_snapshot(st);
                for (int i = st->cursor; i < st->len; i++)
                    st->text[i] = st->text[i + 1];
                st->len--;
                st->text[st->len] = '\0';
                st->dirty = true;
            }
            editor_ensure_visible(st, r_body.h);
            editor_update_title(st);
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_ENTER) {
            if (st->sel_active) {
                editor_snapshot(st);
                editor_sel_delete(st);
            } else {
                editor_snapshot(st);
            }
            editor_insert(st, '\n');
            editor_ensure_visible(st, r_body.h);
            editor_update_title(st);
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_TAB) {
            if (st->sel_active) {
                editor_snapshot(st);
                editor_sel_delete(st);
            } else {
                editor_snapshot(st);
            }
            for (int i = 0; i < 4; i++) editor_insert(st, ' ');
            editor_update_title(st);
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
        if (e->ascii >= 32 && e->ascii <= 126) {
            if (st->sel_active) {
                editor_snapshot(st);
                editor_sel_delete(st);
            } else {
                editor_snapshot(st);
            }
            editor_insert(st, (char)e->ascii);
            editor_ensure_visible(st, r_body.h);
            editor_update_title(st);
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
    }

    return false;
}

void app_open_editor(void) {
    wm_window_t *w = wm_create("Text Editor", 180, 100, 640, 460);
    if (!w) return;
    editor_state_t *st = (editor_state_t *)kmalloc(sizeof(editor_state_t));
    if (!st) return;
    memset(st, 0, sizeof(editor_state_t));
    if (vfs_resolve_path("/home"))
        ui_strcpy(st->path, sizeof(st->path), "/home/notes.txt");
    else if (vfs_resolve_path("/nova"))
        ui_strcpy(st->path, sizeof(st->path), "/nova/notes.txt");
    else
        ui_strcpy(st->path, sizeof(st->path), "/notes.txt");
    ui_strcpy(st->status, sizeof(st->status), "Ready");
    st->syntax_on = true;

    wg_textfield_init(&st->path_field, rect_make(0, 0, 1, 1),
                      "/path/to/file.txt", editor_path_changed, st);
    wg_textfield_set(&st->path_field, st->path);

    /* Default welcome text */
    const char *welcome = "Welcome to MyOS Text Editor!\n"
                          "Type a path above, press Open to load a file,\n"
                          "and Save to write it back to the filesystem.\n"
                          "Ctrl+Z undo, Ctrl+Y redo, Ctrl+C/X/V clipboard.\n";
    ui_strcpy(st->text, sizeof(st->text), welcome);
    st->len = strlen(st->text);
    st->cursor = st->len;
    st->win = w;

    w->user = st;
    w->paint = editor_paint;
    w->event = editor_event;
    w->on_close = editor_on_close;

    editor_win = w;
    editor_build_menus(st);
    desktop_set_menu_bar(w, &editor_bar);
    editor_update_title(st);
}

static void app_open_editor_path(const char *path) {
    app_open_editor();
    if (!editor_win || !editor_win->user || !path || !path[0]) return;
    editor_state_t *st = (editor_state_t *)editor_win->user;
    ui_strcpy(st->path, sizeof(st->path), path);
    wg_textfield_set(&st->path_field, st->path);
    editor_open(st);
    wm_focus(editor_win);
    wm_invalidate(editor_win);
}

/* ---- Settings / Control Center ------------------------------------------- */

#define SETTINGS_TABS      8
#define SETTINGS_SIDEBAR_W 156
#define SETTINGS_USER_ROWS 5   /* account rows visible on the Users page */
#define SETTINGS_ACCENTS   6
#define SETTINGS_WALLS     5

static const struct {
    const char *name;
    color_t     col;
    color_t     hov;
} g_settings_accents[SETTINGS_ACCENTS] = {
    { "Blue",   RGB(0x4C, 0x82, 0xD6), RGB(0x3E, 0x6F, 0xBE) },
    { "Cyan",   RGB(0x2F, 0x9C, 0xB2), RGB(0x24, 0x80, 0x94) },
    { "Green",  RGB(0x3A, 0xA6, 0x7A), RGB(0x2D, 0x8A, 0x63) },
    { "Purple", RGB(0x88, 0x6A, 0xC4), RGB(0x6F, 0x54, 0xA8) },
    { "Amber",  RGB(0xD6, 0x9A, 0x47), RGB(0xB8, 0x7F, 0x32) },
    { "Rose",   RGB(0xCC, 0x5A, 0x6E), RGB(0xAE, 0x45, 0x58) },
};

static const struct {
    const char *name;
    color_t     top;
    color_t     bot;
} g_settings_walls[SETTINGS_WALLS] = {
    { "Wallpaper",      RGB(0x16, 0x1A, 0x22), RGB(0x28, 0x30, 0x42) },
    { "Black + Logo",   RGB(0x05, 0x05, 0x07), RGB(0x10, 0x10, 0x14) },
    { "Midnight Blue",  RGB(0x0D, 0x11, 0x1A), RGB(0x19, 0x24, 0x3A) },
    { "Slate Graphite", RGB(0x0F, 0x11, 0x15), RGB(0x20, 0x26, 0x31) },
    { "Aurora Teal",    RGB(0x0A, 0x13, 0x16), RGB(0x16, 0x33, 0x3A) },
};

static const char *g_settings_tab_names[SETTINGS_TABS] = {
    "Appearance",
    "Display",
    "Audio",
    "Mouse & Keys",
    "Network",
    "Storage & Sys",
    "Users & Sec",
    "Taskbar & Dock",
};

/* Global lightweight UI preferences applied on top of ui_theme */
static bool    g_ui_night_light = false;
static bool    g_ui_rounded     = true;
static uint8_t g_ui_brightness  = 100;
static bool    g_settings_loaded_once = false;
static color_t g_ui_cur_accent_hover = RGB(0x3E, 0x6F, 0xBE);

static void settings_apply_visual_mods(void) {
    /* Rounded vs Sharp corner radii */
    if (g_ui_rounded) {
        ui_theme.radius_window  = 8;
        ui_theme.radius_control = 4;
        ui_theme.radius_pill    = 6;
    } else {
        ui_theme.radius_window  = 2;
        ui_theme.radius_control = 2;
        ui_theme.radius_pill    = 4;
    }
    /* Subtle integer warm tint when Night Light is enabled */
    if (g_ui_night_light) {
        color_t warm = RGB(0xFF, 0xC8, 0x80);
        ui_theme.surface     = ui_mix(ui_theme.surface, warm, 8);
        ui_theme.surface_alt = ui_mix(ui_theme.surface_alt, warm, 8);
        ui_theme.bg          = ui_mix(ui_theme.bg, warm, 6);
    }
    /* Software brightness dimming via subtle theme luma scale (honestly labeled) */
    if (g_ui_brightness < 100) {
        int dim_pct = (100 - (int)g_ui_brightness) / 2;
        if (dim_pct > 35) dim_pct = 35;
        ui_theme.surface     = ui_mix(ui_theme.surface, RGB(0, 0, 0), dim_pct);
        ui_theme.surface_alt = ui_mix(ui_theme.surface_alt, RGB(0, 0, 0), dim_pct);
        ui_theme.bg          = ui_mix(ui_theme.bg, RGB(0, 0, 0), dim_pct);
    }
}

static void settings_refresh_theme(bool dark, color_t accent, color_t hover) {
    g_ui_cur_accent_hover = hover;
    ui_theme_set_dark(dark);
    ui_theme_set_accent(accent, hover);
    settings_apply_visual_mods();
}

static void settings_persist_all(void) {
    int dark = ui_theme_is_dark() ? 1 : 0;
    uint32_t acc = (uint32_t)ui_theme_get_accent();
    uint32_t hov = (uint32_t)g_ui_cur_accent_hover;
    int wall = desktop_get_wallpaper_style();
    int dpi = theme_get_dpi();
    uint8_t msens = mouse_get_sensitivity();
    uint8_t maccel = mouse_get_acceleration() ? 1 : 0;
    uint8_t vol = (uint8_t)sound_get_volume();
    storage_save_config(dark, msens);
    storage_save_ext_config(dark, acc, hov, wall, dpi, msens, maccel, vol,
                            g_ui_night_light ? 1 : 0, g_ui_brightness,
                            g_ui_rounded ? 1 : 0);
}

static void settings_load_saved_once(void) {
    if (g_settings_loaded_once) return;
    g_settings_loaded_once = true;
    int dark = 1, wall = 0, dpi = 96;
    uint32_t acc = 0, hov = 0;
    uint8_t msens = 5, maccel = 0, vol = 80, nl = 0, br = 100, rnd = 1;
    if (storage_load_ext_config(&dark, &acc, &hov, &wall, &dpi, &msens,
                                &maccel, &vol, &nl, &br, &rnd) == 0) {
        g_ui_night_light = (nl != 0);
        g_ui_brightness  = (br >= 30 && br <= 100) ? br : 100;
        g_ui_rounded     = (rnd != 0);
        if (acc == 0) {
            acc = g_settings_accents[0].col;
            hov = g_settings_accents[0].hov;
        }
        settings_refresh_theme(dark != 0, acc, hov ? hov : acc);
        desktop_set_wallpaper_style(wall);
        theme_set_dpi(dpi);
        mouse_set_sensitivity(msens);
        mouse_set_acceleration(maccel != 0);
        sound_set_volume((int)vol);
        backlight_set_percent(g_ui_brightness);
        desktop_invalidate();
        wm_invalidate_all();
    }
}

typedef struct {
    int  tab; /* 0:Appearance, 1:Display, 2:Audio, 3:Mouse&Keys, 4:Network, 5:Storage&Sys, 6:Users&Sec */
    int  hover_tab;
    int  scroll_y;
    char msg[80];
    bool msg_is_err;
    /* Volume drag (tab 2) */
    int  vol_drag;
    int  pre_mute_vol;
    /* Brightness drag (tab 1) */
    int  br_drag;
    /* Mouse sensitivity drag (tab 3) & test pad */
    int  ms_drag;
    int  pad_x;
    int  pad_y;
    int  pad_clicks;
    bool pad_active;
    /* Users page (tab 6) — toolkit widgets */
    wg_widget_t    users_root;
    wg_label_t     add_title;
    wg_label_t     pw_title;
    wg_row_t       users_rows[SETTINGS_USER_ROWS];
    wg_textfield_t add_user_field;
    wg_textfield_t add_pass_field;
    wg_button_t    add_user_btn;
    wg_textfield_t newpass_field;
    wg_button_t    change_pass_btn;
    char user_names[SETTINGS_USER_ROWS][AUTH_NAME_MAX];
    char user_desc[SETTINGS_USER_ROWS][24];
    char pw_title_text[64];
} settings_state_t;

static void settings_set_msg(settings_state_t *st, const char *txt, bool is_err) {
    if (!st || !txt) return;
    ui_strcpy(st->msg, sizeof(st->msg), txt);
    st->msg_is_err = is_err;
}

static void settings_ipv4(uint32_t ip, char *out, int cap) {
    snprintf(out, cap, "%u.%u.%u.%u",
             (unsigned)((ip >> 24) & 0xFF), (unsigned)((ip >> 16) & 0xFF),
             (unsigned)((ip >> 8) & 0xFF), (unsigned)(ip & 0xFF));
}

static rect_t settings_pane_rect(const rect_t *c) {
    rect_t p = { c->x + SETTINGS_SIDEBAR_W + 12, c->y + 12,
                 c->w - SETTINGS_SIDEBAR_W - 24, c->h - 52 };
    if (p.w < 120) p.w = 120;
    if (p.h < 80) p.h = 80;
    return p;
}

static int settings_slider_val(const rect_t *groove, int x, int lo, int hi) {
    int inset = 7, span = groove->w - inset * 2;
    int rel = x - (groove->x + inset);
    if (span <= 0) return lo;
    if (rel < 0) rel = 0;
    if (rel > span) rel = span;
    return lo + (rel * (hi - lo) + span / 2) / span;
}

static void settings_draw_slider(surface_t *s, const rect_t *groove,
                                 int val, int lo, int hi, color_t col) {
    int range = hi - lo;
    int pct = (range > 0) ? ((val - lo) * 100) / range : 0;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    surface_rounded_fill(s, groove, groove->h / 2, ui_mix(TH_BORDER, TH_SURFACE_ALT, 35));
    int fw = ((groove->w - 2) * pct) / 100;
    if (fw > 0)
        surface_rounded_fill(s, &(rect_t){ groove->x + 1, groove->y + 1, fw, groove->h - 2 },
                             groove->h / 2, col);
    surface_rounded_outline(s, groove, groove->h / 2, TH_BORDER, 1);
    int kx = groove->x + 7 + ((groove->w - 14) * pct) / 100;
    ui_fill_dot(s, kx, groove->y + groove->h / 2, 8, RGB(0xFF, 0xFF, 0xFF));
    ui_fill_dot(s, kx, groove->y + groove->h / 2, 4, col);
}

static void settings_add_user_click(wg_widget_t *w, void *user) {
    (void)w;
    settings_state_t *st = (settings_state_t *)user;
    if (!st) return;
    const char *name = wg_textfield_text(&st->add_user_field);
    const char *pass = wg_textfield_text(&st->add_pass_field);
    if (!name[0] || !pass[0]) {
        settings_set_msg(st, "Enter a username and password", true);
        return;
    }
    if (auth_add_user(name, pass)) {
        storage_save_users();
        wg_textfield_set(&st->add_user_field, "");
        wg_textfield_set(&st->add_pass_field, "");
        char buf[80];
        snprintf(buf, sizeof(buf), "User '%s' created and saved", name);
        settings_set_msg(st, buf, false);
    } else {
        settings_set_msg(st, "User table is full (16 max)", true);
    }
}

static void settings_change_pass_click(wg_widget_t *w, void *user) {
    (void)w;
    settings_state_t *st = (settings_state_t *)user;
    if (!st) return;
    const char *user_name = auth_get_current_user();
    const char *pass = wg_textfield_text(&st->newpass_field);
    if (!user_name || !user_name[0]) {
        settings_set_msg(st, "No user is signed in", true);
        return;
    }
    if (!pass[0]) {
        settings_set_msg(st, "Enter a new password", true);
        return;
    }
    if (auth_change_password(user_name, pass)) {
        storage_save_users();
        wg_textfield_set(&st->newpass_field, "");
        char buf[80];
        snprintf(buf, sizeof(buf), "Password updated for '%s'", user_name);
        settings_set_msg(st, buf, false);
    } else {
        settings_set_msg(st, "Password change failed", true);
    }
}

static int settings_layout_users(settings_state_t *st, const rect_t *card, int y) {
    const char *cur = auth_get_current_user();
    int count = auth_get_users(st->user_names, SETTINGS_USER_ROWS);

    for (int i = 0; i < SETTINGS_USER_ROWS; i++) {
        bool live = (i < count);
        st->users_rows[i].w.visible = live;
        st->users_rows[i].w.r = rect_make(card->x + 16, y, card->w - 32, 32);
        if (!live) st->users_rows[i].w.hovered = false;
        if (live) {
            st->users_rows[i].title = st->user_names[i];
            ui_strcpy(st->user_desc[i], sizeof(st->user_desc[i]),
                      (cur && strcmp(cur, st->user_names[i]) == 0)
                          ? "Active session" : "Local account");
            st->users_rows[i].desc = st->user_desc[i];
            y += 34;
        }
    }
    y += 10;

    st->add_title.text = "Add local user";
    st->add_title.w.r = rect_make(card->x + 16, y, card->w - 32, 16);
    st->add_title.w.visible = true;
    y += 18;

    int fw = (card->w - 32 - 16) / 3;
    st->add_user_field.w.visible = true;
    st->add_pass_field.w.visible = true;
    st->add_user_btn.w.visible   = true;
    st->add_user_field.w.r = rect_make(card->x + 16, y, fw, 28);
    st->add_pass_field.w.r = rect_make(card->x + 16 + fw + 8, y, fw, 28);
    st->add_user_btn.w.r   = rect_make(card->x + 16 + (fw + 8) * 2, y,
                                       card->w - 32 - (fw + 8) * 2, 28);
    y += 38;

    ui_strcpy(st->pw_title_text, sizeof(st->pw_title_text), "Change password for '");
    if (cur && cur[0]) ui_cat(st->pw_title_text, sizeof(st->pw_title_text), cur);
    else               ui_cat(st->pw_title_text, sizeof(st->pw_title_text), "nobody");
    ui_cat(st->pw_title_text, sizeof(st->pw_title_text), "'");
    st->pw_title.text = st->pw_title_text;
    st->pw_title.w.r = rect_make(card->x + 16, y, card->w - 32, 16);
    st->pw_title.w.visible = true;
    y += 18;

    st->newpass_field.w.visible   = true;
    st->change_pass_btn.w.visible = true;
    st->newpass_field.w.r   = rect_make(card->x + 16, y, fw * 2 + 8, 28);
    st->change_pass_btn.w.r = rect_make(card->x + 16 + (fw + 8) * 2, y,
                                        card->w - 32 - (fw + 8) * 2, 28);
    y += 34;

    st->users_root.r = *card;
    return y;
}

static void settings_reset_defaults(settings_state_t *st) {
    g_ui_night_light = false;
    g_ui_rounded     = true;
    g_ui_brightness  = 100;
    backlight_set_percent(100);
    theme_set_dpi(96);
    desktop_set_wallpaper_style(0);
    mouse_set_sensitivity(5);
    mouse_set_acceleration(false);
    sound_set_volume(80);
    settings_refresh_theme(true, g_settings_accents[0].col, g_settings_accents[0].hov);
    settings_persist_all();
    settings_set_msg(st, "Restored default settings", false);
    desktop_invalidate();
    wm_invalidate_all();
}

static void settings_paint_card_hdr(surface_t *s, const rect_t *r, const char *title) {
    surface_rounded_fill(s, r, RADIUS_CARD, TH_SURFACE);
    surface_rounded_outline(s, r, RADIUS_CARD, TH_BORDER, 1);
    text_draw(s, font_bold(), r->x + 16, r->y + 10, title, TH_TEXT_PRIMARY);
}

static void settings_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    settings_state_t *st = (settings_state_t *)w->user;
    if (!st) return;

    color_t surf    = TH_SURFACE;
    color_t surf_al = TH_SURFACE_ALT;
    color_t border  = TH_BORDER;
    color_t accent  = TH_ACCENT_PRIMARY;
    color_t txt     = TH_TEXT_PRIMARY;
    color_t muted   = TH_TEXT_SECONDARY;
    color_t ok_col  = ui_theme.success;
    color_t warn_c  = ui_theme.warning;

    bool on_users = (st->tab == 6);
    st->add_title.w.visible       = on_users;
    st->pw_title.w.visible        = on_users;
    st->add_user_field.w.visible  = on_users;
    st->add_pass_field.w.visible  = on_users;
    st->add_user_btn.w.visible    = on_users;
    st->newpass_field.w.visible   = on_users;
    st->change_pass_btn.w.visible = on_users;
    if (!on_users) {
        for (int i = 0; i < SETTINGS_USER_ROWS; i++)
            st->users_rows[i].w.hovered = false;
    }

    surface_fill_rect(s, c, TH_BG_DEEP);

    /* Left Sidebar with icons */
    rect_t sidebar = { c->x, c->y, SETTINGS_SIDEBAR_W, c->h - 32 };
    surface_fill_rect(s, &sidebar, ui_mix(TH_BG_DEEP, surf, 45));
    surface_fill_rect(s, &(rect_t){ c->x + SETTINGS_SIDEBAR_W - 1, c->y, 1, c->h - 32 }, border);

    text_draw(s, font_bold(), c->x + 14, c->y + 12, "SETTINGS", TH_TEXT_MUTED);
    for (int t = 0; t < SETTINGS_TABS; t++) {
        rect_t tr = { c->x + 8, c->y + 34 + t * 36, SETTINGS_SIDEBAR_W - 17, 30 };
        bool active = (st->tab == t);
        bool hov    = (st->hover_tab == t);
        if (active) {
            surface_rounded_fill(s, &tr, 6, surf_al);
            surface_rounded_fill(s, &(rect_t){ tr.x, tr.y + 7, 3, tr.h - 14 }, 1, accent);
        } else if (hov) {
            surface_rounded_fill(s, &tr, 6, ui_mix(surf, surf_al, 65));
        }
        ui_draw_settings_tab_icon(s, tr.x + 10, tr.y + 9, t, active ? accent : (hov ? txt : muted));
        text_draw_fit(s, active ? font_bold() : font_ui(), tr.x + 28, tr.y + 8,
                      g_settings_tab_names[t], tr.w - 34, active ? txt : muted);
    }

    /* Right Scrollable Content Pane */
    rect_t pane = settings_pane_rect(c);
    int y = pane.y - st->scroll_y;
    int px = pane.x;
    int pw = pane.w;

    if (st->tab == 0) {
        /* 0: Appearance */
        rect_t c_mode = { px, y, pw, 92 };
        settings_paint_card_hdr(s, &c_mode, "Theme & Interface");

        text_draw(s, font_ui(), c_mode.x + 14, c_mode.y + 36, "Color Mode", txt);
        const char *mlbl = ui_theme_is_dark() ? "Dark" : "Light";
        text_draw(s, font_bold(), c_mode.x + c_mode.w - 72 - text_width(font_bold(), mlbl),
                  c_mode.y + 36, mlbl, muted);
        rect_t sw_dark = { c_mode.x + c_mode.w - 58, c_mode.y + 33, 44, 22 };
        ui_draw_toggle(s, &sw_dark, ui_theme_is_dark());

        text_draw(s, font_ui(), c_mode.x + 14, c_mode.y + 64, "Rounded Corners", txt);
        const char *rlbl = g_ui_rounded ? "Rounded" : "Sharp";
        text_draw(s, font_bold(), c_mode.x + c_mode.w - 72 - text_width(font_bold(), rlbl),
                  c_mode.y + 64, rlbl, muted);
        rect_t sw_rnd = { c_mode.x + c_mode.w - 58, c_mode.y + 61, 44, 22 };
        ui_draw_toggle(s, &sw_rnd, g_ui_rounded);
        y += c_mode.h + 10;

        /* 6 Accent Color Swatches */
        rect_t c_acc = { px, y, pw, 78 };
        settings_paint_card_hdr(s, &c_acc, "Accent Color");
        color_t cur_acc = ui_theme_get_accent();
        int sw_gap = 6;
        int sw_w = (c_acc.w - 28 - (SETTINGS_ACCENTS - 1) * sw_gap) / SETTINGS_ACCENTS;
        for (int i = 0; i < SETTINGS_ACCENTS; i++) {
            rect_t sw = { c_acc.x + 14 + i * (sw_w + sw_gap), c_acc.y + 34, sw_w, 30 };
            bool sel = (cur_acc == g_settings_accents[i].col);
            if (sel) {
                surface_rounded_outline(s, &(rect_t){ sw.x - 2, sw.y - 2, sw.w + 4, sw.h + 4 },
                                        7, txt, 2);
            }
            surface_rounded_fill(s, &sw, 6, g_settings_accents[i].col);
            color_t ink = ui_on_color(g_settings_accents[i].col);
            int lw = text_width(font_bold(), g_settings_accents[i].name);
            text_draw_fit(s, font_bold(),
                          sw.x + (sw.w > lw + 6 ? (sw.w - lw) / 2 : 4),
                          sw.y + 8, g_settings_accents[i].name, sw.w - 8, ink);
        }
        y += c_acc.h + 10;

        /* 4 Wallpaper Style Previews */
        rect_t c_wall = { px, y, pw, 128 };
        settings_paint_card_hdr(s, &c_wall, "Wallpaper Style");
        int cur_w = desktop_get_wallpaper_style();
        int wgap = 8;
        int ww = (c_wall.w - 28 - (SETTINGS_WALLS - 1) * wgap) / SETTINGS_WALLS;
        for (int i = 0; i < SETTINGS_WALLS; i++) {
            rect_t wr = { c_wall.x + 14 + i * (ww + wgap), c_wall.y + 34, ww, 58 };
            surface_gradient_v(s, &wr, g_settings_walls[i].top, g_settings_walls[i].bot);
            bool sel = (cur_w == i);
            surface_rounded_outline(s, &wr, 6, sel ? accent : border, sel ? 2 : 1);
            if (sel)
                ui_draw_check(s, wr.x + wr.w - 12, wr.y + 12, RGB(0xFF, 0xFF, 0xFF));
            int nlw = text_width(sel ? font_bold() : font_ui(), g_settings_walls[i].name);
            int nx = wr.x + (wr.w > nlw ? (wr.w - nlw) / 2 : 0);
            text_draw_fit(s, sel ? font_bold() : font_ui(), nx, wr.y + 66,
                          g_settings_walls[i].name, wr.w, sel ? accent : muted);
        }
        y += c_wall.h + 10;

    } else if (st->tab == 1) {
        /* 1: Display */
        fb_info_t *fb = fb_get_info();
        rect_t c_info = { px, y, pw, 98 };
        settings_paint_card_hdr(s, &c_info, "Framebuffer Information");
        char res_b[48], meta_b[64];
        if (fb && fb->width && fb->height) {
            snprintf(res_b, sizeof(res_b), "%u x %u px (%u bpp)",
                     fb->width, fb->height, fb->bpp ? fb->bpp : 32);
            snprintf(meta_b, sizeof(meta_b), "Pitch: %u bytes/row  |  Refresh: %u Hz",
                     fb->pitch, fb->refresh_rate ? fb->refresh_rate : 60);
        } else {
            ui_strcpy(res_b, sizeof(res_b), "Text console (no LFB)");
            ui_strcpy(meta_b, sizeof(meta_b), "Pitch: n/a");
        }
        text_draw(s, font_bold(), c_info.x + 14, c_info.y + 34, res_b, txt);
        text_draw(s, font_mono(), c_info.x + 14, c_info.y + 54, meta_b, muted);
        text_draw(s, font_ui(),   c_info.x + 14, c_info.y + 72,
                  "Double-buffered LFB compositor with dirty-rect blits", ok_col);
        y += c_info.h + 10;

        /* HiDPI Scale */
        rect_t c_dpi = { px, y, pw, 78 };
        settings_paint_card_hdr(s, &c_dpi, "HiDPI Scaling");
        int cur_dpi = theme_get_dpi();
        int dvals[3] = { 96, 120, 144 };
        const char *dlbls[3] = { "96 DPI (100%)", "120 DPI (125%)", "144 DPI (150%)" };
        int dw = (c_dpi.w - 28 - 16) / 3;
        for (int i = 0; i < 3; i++) {
            rect_t dr = { c_dpi.x + 14 + i * (dw + 8), c_dpi.y + 34, dw, 30 };
            bool on = (cur_dpi == dvals[i]);
            surface_rounded_fill(s, &dr, 6, on ? accent : surf_al);
            surface_rounded_outline(s, &dr, 6, on ? accent : border, 1);
            int lw = text_width(font_bold(), dlbls[i]);
            text_draw_fit(s, font_bold(), dr.x + (dr.w > lw ? (dr.w - lw) / 2 : 4),
                          dr.y + 8, dlbls[i], dr.w - 8, on ? ui_on_color(accent) : txt);
        }
        y += c_dpi.h + 10;

        /* Night Light & Software Brightness */
        rect_t c_adj = { px, y, pw, 122 };
        settings_paint_card_hdr(s, &c_adj, "Color Warmth & Brightness");
        text_draw(s, font_ui(), c_adj.x + 14, c_adj.y + 35,
                  "Night Light (warm theme tint filter)", txt);
        rect_t sw_nl = { c_adj.x + c_adj.w - 58, c_adj.y + 32, 44, 22 };
        ui_draw_toggle(s, &sw_nl, g_ui_night_light);

        char br_b[24];
        snprintf(br_b, sizeof(br_b), "%u%%", (unsigned)g_ui_brightness);
        text_draw(s, font_ui(), c_adj.x + 14, c_adj.y + 66,
                  "Brightness (software tint / no ACPI PWM)", txt);
        ui_draw_pill(s, c_adj.x + c_adj.w - 14 - text_width(font_bold(), br_b) - 14,
                     c_adj.y + 63, 18, br_b, ui_mix(surf_al, accent, 22), accent);
        rect_t br_groove = { c_adj.x + 14, c_adj.y + 92, c_adj.w - 28, 14 };
        settings_draw_slider(s, &br_groove, (int)g_ui_brightness, 30, 100, accent);
        y += c_adj.h + 10;

        /* GPU & 3D Acceleration status + 3D Demo launcher */
        gpu_info_t gi;
        gpu_get_info(&gi);
        rect_t c_gpu = { px, y, pw, 78 };
        settings_paint_card_hdr(s, &c_gpu, "GPU & 3D Acceleration");
        char gline[96];
        snprintf(gline, sizeof(gline), "%s (%04x:%04x)  |  virgl=%d  ctx=%d  capsets=%u",
                 gi.backend, gi.pci_vendor, gi.pci_device,
                 gi.virgl_enabled ? 1 : 0, gi.ctx_active ? 1 : 0,
                 (unsigned)gi.num_capsets);
        text_draw(s, font_ui(), c_gpu.x + 14, c_gpu.y + 34, gline, txt);
        rect_t b_3d = { c_gpu.x + c_gpu.w - 142, c_gpu.y + 42, 128, 26 };
        ui_surface_button(s, &b_3d, "Launch 3D Demo", font_bold(), false, false, txt);
        y += c_gpu.h + 10;

    } else if (st->tab == 2) {
        /* 2: Audio */
        bool has_ac97 = ac97_is_available();
        rect_t c_dev = { px, y, pw, 108 };
        settings_paint_card_hdr(s, &c_dev, "Audio Backend & Test");
        const char *ctag = has_ac97 ? "AC97 Active" : "PC Speaker";
        ui_draw_pill(s, c_dev.x + c_dev.w - 14 - text_width(font_bold(), ctag) - 14,
                     c_dev.y + 8, 18, ctag,
                     ui_mix(surf_al, has_ac97 ? ok_col : warn_c, 22),
                     has_ac97 ? ok_col : warn_c);
        text_draw(s, font_ui(), c_dev.x + 14, c_dev.y + 34,
                  has_ac97 ? "Intel 82801 AC'97 PCM Audio Controller"
                           : "PIT Timer 2 / 8254 PC Speaker fallback", txt);
        text_draw(s, font_mono(), c_dev.x + 14, c_dev.y + 52,
                  "Output: 48,000 Hz  |  16-bit PCM", muted);

        int vol = sound_get_volume();
        bool is_muted = (vol == 0);
        rect_t b_beep  = { c_dev.x + 14, c_dev.y + 72, 112, 26 };
        rect_t b_chime = { c_dev.x + 134, c_dev.y + 72, 112, 26 };
        rect_t b_mute  = { c_dev.x + 254, c_dev.y + 72, 104, 26 };

        surface_rounded_fill(s, &b_beep, 6, accent);
        text_draw(s, font_bold(), b_beep.x + (b_beep.w - text_width(font_bold(), "Test Beep")) / 2,
                  b_beep.y + 6, "Test Beep", ui_on_color(accent));
        surface_rounded_fill(s, &b_chime, 6, surf_al);
        surface_rounded_outline(s, &b_chime, 6, border, 1);
        text_draw(s, font_bold(), b_chime.x + (b_chime.w - text_width(font_bold(), "Play Chime")) / 2,
                  b_chime.y + 6, "Play Chime", txt);
        surface_rounded_fill(s, &b_mute, 6, is_muted ? TH_BTN_CLOSE : surf_al);
        surface_rounded_outline(s, &b_mute, 6, is_muted ? TH_BTN_CLOSE : border, 1);
        const char *ml = is_muted ? "Unmute" : "Mute";
        text_draw(s, font_bold(), b_mute.x + (b_mute.w - text_width(font_bold(), ml)) / 2,
                  b_mute.y + 6, ml, is_muted ? RGB(0xFF, 0xFF, 0xFF) : txt);
        y += c_dev.h + 10;

        rect_t c_vol = { px, y, pw, 92 };
        settings_paint_card_hdr(s, &c_vol, "Master Volume");
        char v_b[16];
        snprintf(v_b, sizeof(v_b), "%d%%", vol);
        ui_draw_pill(s, c_vol.x + c_vol.w - 14 - text_width(font_bold(), v_b) - 14,
                     c_vol.y + 8, 18, v_b,
                     ui_mix(surf_al, is_muted ? TH_TERM_ERR : accent, 22),
                     is_muted ? TH_TERM_ERR : accent);
        rect_t vg = { c_vol.x + 14, c_vol.y + 40, c_vol.w - 28, 14 };
        settings_draw_slider(s, &vg, vol, 0, 100, is_muted ? TH_TERM_ERR : accent);
        text_draw(s, font_ui(), c_vol.x + 14, c_vol.y + 64,
                  "Click, drag, or scroll wheel over track (0% mutes).", muted);
        y += c_vol.h + 10;

    } else if (st->tab == 3) {
        /* 3: Mouse & Keyboard */
        uint8_t msens = mouse_get_sensitivity();
        bool maccel = mouse_get_acceleration();

        rect_t c_ms = { px, y, pw, 148 };
        settings_paint_card_hdr(s, &c_ms, "Pointer & Mouse");
        char sb[20];
        snprintf(sb, sizeof(sb), "%u / 10", (unsigned)msens);
        ui_draw_pill(s, c_ms.x + c_ms.w - 14 - text_width(font_bold(), sb) - 14,
                     c_ms.y + 8, 18, sb, ui_mix(surf_al, accent, 22), accent);

        text_draw(s, font_ui(), c_ms.x + 14, c_ms.y + 34, "Sensitivity", txt);
        rect_t mg = { c_ms.x + 14, c_ms.y + 56, c_ms.w - 28, 14 };
        settings_draw_slider(s, &mg, (int)msens, 1, 10, accent);

        rect_t b_sl = { c_ms.x + 14, c_ms.y + 80, 96, 26 };
        rect_t b_fa = { c_ms.x + 118, c_ms.y + 80, 96, 26 };
        surface_rounded_fill(s, &b_sl, 5, surf_al);
        surface_rounded_outline(s, &b_sl, 5, border, 1);
        text_draw(s, font_bold(), b_sl.x + (b_sl.w - text_width(font_bold(), "- Slower")) / 2,
                  b_sl.y + 6, "- Slower", txt);
        surface_rounded_fill(s, &b_fa, 5, accent);
        text_draw(s, font_bold(), b_fa.x + (b_fa.w - text_width(font_bold(), "+ Faster")) / 2,
                  b_fa.y + 6, "+ Faster", ui_on_color(accent));

        text_draw(s, font_ui(), c_ms.x + 14, c_ms.y + 118, "Pointer Acceleration", txt);
        rect_t sw_ac = { c_ms.x + c_ms.w - 58, c_ms.y + 115, 44, 22 };
        ui_draw_toggle(s, &sw_ac, maccel);
        y += c_ms.h + 10;

        /* Keyboard & Cursor Test Pad */
        rect_t c_kb = { px, y, pw, 168 };
        settings_paint_card_hdr(s, &c_kb, "Keyboard & Cursor Test Pad");
        char kb_b[80];
        snprintf(kb_b, sizeof(kb_b), "Repeat: %d ms delay / %d ms interval (driver default)",
                 KEY_REPEAT_DELAY_MS, KEY_REPEAT_RATE_MS);
        text_draw_fit(s, font_mono(), c_kb.x + 14, c_kb.y + 34, kb_b, c_kb.w - 28, muted);
        text_draw(s, font_ui(), c_kb.x + 14, c_kb.y + 52,
                  "Natural scroll: not exposed by PS/2/HID driver", muted);

        rect_t pad = { c_kb.x + 14, c_kb.y + 74, c_kb.w - 28, 80 };
        surface_rounded_fill(s, &pad, 6, TH_BG_DEEP);
        surface_rounded_outline(s, &pad, 6, st->pad_active ? accent : border, 1);
        if (st->pad_active) {
            int dx = pad.x + st->pad_x;
            int dy = pad.y + st->pad_y;
            if (dx > pad.x + 4 && dx < pad.x + pad.w - 4 &&
                dy > pad.y + 4 && dy < pad.y + pad.h - 4) {
                ui_fill_dot(s, dx, dy, 5, accent);
                ui_fill_dot(s, dx, dy, 2, RGB(0xFF, 0xFF, 0xFF));
            }
            char pt[48];
            snprintf(pt, sizeof(pt), "Cursor (%d, %d)  |  Clicks: %d",
                     st->pad_x, st->pad_y, st->pad_clicks);
            text_draw(s, font_mono(), pad.x + 10, pad.y + 8, pt, ok_col);
        } else {
            const char *ph = "Move or click inside this pad to test pointer response";
            text_draw_fit(s, font_ui(), pad.x + 14, pad.y + 32, ph, pad.w - 28, muted);
        }
        y += c_kb.h + 10;

    } else if (st->tab == 4) {
        /* 4: Network */
        net_state_t net;
        net_get_state(&net);
        net_stats_t nstats;
        const char *drv = "none";
        const uint8_t *mac = NULL;
        gui_active_nic_info(&drv, &mac, &nstats);

        rect_t c_net = { px, y, pw, 224 };
        settings_paint_card_hdr(s, &c_net, "Active Network Interface");
        const char *lk = net.eth_connected ? "Link Up" : "Link Down";
        color_t lkc = net.eth_connected ? ok_col : TH_TERM_ERR;
        int lp_x = c_net.x + c_net.w - 14 - text_width(font_bold(), lk) - 24;
        ui_fill_dot(s, lp_x, c_net.y + 17, 4, lkc);
        text_draw(s, font_bold(), lp_x + 10, c_net.y + 10, lk, lkc);

        int ry = c_net.y + 34;
        char nv[80];
        snprintf(nv, sizeof(nv), "%s (%s)", drv, net.eth_connected ? net.eth_speed : "disconnected");
        ry = kv_line(s, ry, "Interface", nv, c_net.x + 14, c_net.w - 28);
        ry = kv_line(s, ry, "IPv4 Address", net.eth_ip[0] ? net.eth_ip : "unassigned",
                     c_net.x + 14, c_net.w - 28);
        uint32_t lease = dhcp_get_ip();
        if (lease) settings_ipv4(lease, nv, sizeof(nv));
        else       ui_strcpy(nv, sizeof(nv), "no lease");
        ry = kv_line(s, ry, "DHCP Lease", nv, c_net.x + 14, c_net.w - 28);
        if (mac) {
            snprintf(nv, sizeof(nv), "%02x:%02x:%02x:%02x:%02x:%02x",
                     mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        } else {
            ui_strcpy(nv, sizeof(nv), "n/a");
        }
        ry = kv_line(s, ry, "MAC Address", nv, c_net.x + 14, c_net.w - 28);
        ry = kv_line(s, ry, "Gateway", "n/a (not exposed)", c_net.x + 14, c_net.w - 28);
        {
            uint32_t dns_ip = dns_get_server();
            if (dns_ip) settings_ipv4(dns_ip, nv, sizeof(nv));
            else        ui_strcpy(nv, sizeof(nv), "n/a");
        }
        ry = kv_line(s, ry, "DNS Server", nv, c_net.x + 14, c_net.w - 28);
        snprintf(nv, sizeof(nv), "TX %llu pkts (%llu B)  |  RX %llu pkts (%llu B)",
                 (unsigned long long)nstats.tx_packets,
                 (unsigned long long)nstats.tx_bytes,
                 (unsigned long long)nstats.rx_packets,
                 (unsigned long long)nstats.rx_bytes);
        ry = kv_line(s, ry, "Traffic", nv, c_net.x + 14, c_net.w - 28);

        rect_t b_dhcp = { c_net.x + 14, c_net.y + 184, 152, 28 };
        rect_t b_ref  = { c_net.x + 176, c_net.y + 184, 100, 28 };
        surface_rounded_fill(s, &b_dhcp, 6, accent);
        text_draw(s, font_bold(), b_dhcp.x + (b_dhcp.w - text_width(font_bold(), "Renew DHCP")) / 2,
                  b_dhcp.y + 7, "Renew DHCP", ui_on_color(accent));
        surface_rounded_fill(s, &b_ref, 6, surf_al);
        surface_rounded_outline(s, &b_ref, 6, border, 1);
        text_draw(s, font_bold(), b_ref.x + (b_ref.w - text_width(font_bold(), "Refresh")) / 2,
                  b_ref.y + 7, "Refresh", txt);
        y += c_net.h + 10;

    } else if (st->tab == 5) {
        /* 5: Storage & System */
        uint64_t tp = pmm_get_total_pages();
        uint64_t fp = pmm_get_free_pages();
        uint64_t total = tp * 4096ULL / (1024ULL * 1024ULL);
        uint64_t used  = ((tp > fp) ? (tp - fp) : 0) * 4096ULL / (1024ULL * 1024ULL);
        uint32_t secs  = timer_get_seconds();

        rect_t c_sys = { px, y, pw, 114 };
        settings_paint_card_hdr(s, &c_sys, "System Summary");
        char line1[64], line2[64];
        snprintf(line1, sizeof(line1), "MyOS x86-64  |  host: myos  |  %d drivers", driver_count());
        snprintf(line2, sizeof(line2), "Uptime: %uh %02um %02us  |  RAM: %llu / %llu MiB",
                 secs / 3600, (secs / 60) % 60, secs % 60,
                 (unsigned long long)used, (unsigned long long)total);
        text_draw_fit(s, font_bold(), c_sys.x + 14, c_sys.y + 34, line1, c_sys.w - 28, txt);
        text_draw_fit(s, font_mono(), c_sys.x + 14, c_sys.y + 54, line2, c_sys.w - 28, muted);
        gui_usage_bar(s, c_sys.x + 14, c_sys.y + 78, c_sys.w - 28, 10, used, total, accent);
        y += c_sys.h + 10;

        storage_device_info_t devs[8];
        int ndevs = storage_get_devices(devs, 8);
        int show = (ndevs > 0) ? (ndevs < 6 ? ndevs : 6) : 0;
        int sh = 38 + (show > 0 ? show * 36 : 24);
        rect_t c_st = { px, y, pw, sh };
        settings_paint_card_hdr(s, &c_st, "Mounted Storage & Block Devices");
        int sy = c_st.y + 32;
        if (show == 0) {
            text_draw(s, font_ui(), c_st.x + 14, sy, "No block devices detected", muted);
        } else {
            for (int i = 0; i < show; i++) {
                uint64_t tmb = devs[i].total_bytes / (1024ULL * 1024ULL);
                uint64_t fmb = devs[i].free_bytes / (1024ULL * 1024ULL);
                uint64_t umb = (tmb > fmb) ? (tmb - fmb) : 0;
                text_draw(s, font_mono(), c_st.x + 14, sy + 1, devs[i].device_name, txt);
                int bx = c_st.x + 80;
                bx += ui_draw_pill(s, bx, sy, 16,
                                   devs[i].mount_point[0] ? devs[i].mount_point : "-",
                                   ui_mix(surf_al, accent, 22), accent) + 6;
                ui_draw_pill(s, bx, sy, 16,
                             devs[i].fs_type[0] ? devs[i].fs_type : "raw", surf_al, muted);
                char mb[32];
                snprintf(mb, sizeof(mb), "%llu / %llu MiB",
                         (unsigned long long)umb, (unsigned long long)tmb);
                text_draw(s, font_mono(), c_st.x + c_st.w - 14 - text_width(font_mono(), mb),
                          sy + 1, mb, muted);
                gui_usage_bar(s, c_st.x + 14, sy + 20, c_st.w - 28, 7, umb, tmb, ok_col);
                sy += 36;
            }
        }
        y += c_st.h + 10;

        /* Save / Reset action bar */
        rect_t c_act = { px, y, pw, 54 };
        surface_rounded_fill(s, &c_act, RADIUS_CARD, surf);
        surface_rounded_outline(s, &c_act, RADIUS_CARD, border, 1);
        rect_t b_save = { c_act.x + 14, c_act.y + 13, 132, 28 };
        rect_t b_rst  = { c_act.x + 156, c_act.y + 13, 132, 28 };
        surface_rounded_fill(s, &b_save, 6, ok_col);
        text_draw(s, font_bold(), b_save.x + (b_save.w - text_width(font_bold(), "Save Settings")) / 2,
                  b_save.y + 7, "Save Settings", ui_on_color(ok_col));
        surface_rounded_fill(s, &b_rst, 6, surf_al);
        surface_rounded_outline(s, &b_rst, 6, TH_TERM_ERR, 1);
        text_draw(s, font_bold(), b_rst.x + (b_rst.w - text_width(font_bold(), "Reset Defaults")) / 2,
                  b_rst.y + 7, "Reset Defaults", TH_TERM_ERR);
        y += c_act.h + 10;

    } else if (st->tab == 7) {
        /* 7: Taskbar & Dock */
        desktop_shell_cfg_t sc;
        desktop_get_shell_cfg(&sc);

        rect_t c_bar = { px, y, pw, 128 };
        settings_paint_card_hdr(s, &c_bar, "Top Bar");
        const char *hlabels[3] = { "Compact (36)", "Normal (46)", "Tall (54)" };
        uint8_t hvals[3] = { 36, 46, 54 };
        int bw = (pw - 28 - 16) / 3;
        for (int i = 0; i < 3; i++) {
            rect_t br = { px + 14 + i * (bw + 8), c_bar.y + 34, bw, 28 };
            ui_surface_button(s, &br, hlabels[i], font_ui(), false,
                              sc.topbar_h == hvals[i], txt);
        }
        rect_t b_flt = { px + 14, c_bar.y + 74, (pw - 36) / 2, 28 };
        rect_t b_clk = { b_flt.x + b_flt.w + 8, c_bar.y + 74, (pw - 36) / 2, 28 };
        ui_surface_button(s, &b_flt, sc.topbar_floating ? "Style: Floating" : "Style: Full-Width",
                          font_ui(), false, sc.topbar_floating != 0, txt);
        ui_surface_button(s, &b_clk, sc.clock_24h ? "Clock: 24-hour" : "Clock: 12-hour",
                          font_ui(), false, sc.clock_24h != 0, txt);
        y += c_bar.h + 10;

        rect_t c_dock = { px, y, pw, 128 };
        settings_paint_card_hdr(s, &c_dock, "Dock & Desktop");
        const char *dlabels[3] = { "Small (32)", "Medium (40)", "Large (48)" };
        uint8_t dvals[3] = { 32, 40, 48 };
        for (int i = 0; i < 3; i++) {
            rect_t dr = { px + 14 + i * (bw + 8), c_dock.y + 34, bw, 28 };
            ui_surface_button(s, &dr, dlabels[i], font_ui(), false,
                              sc.dock_size == dvals[i], txt);
        }
        int tw3 = (pw - 28 - 16) / 3;
        rect_t b_ah   = { px + 14, c_dock.y + 74, tw3, 28 };
        rect_t b_dots = { b_ah.x + tw3 + 8, c_dock.y + 74, tw3, 28 };
        rect_t b_ico  = { b_dots.x + tw3 + 8, c_dock.y + 74, tw3, 28 };
        ui_surface_button(s, &b_ah,   sc.dock_autohide ? "Auto-Hide: ON" : "Auto-Hide: OFF",
                          font_ui(), false, sc.dock_autohide != 0, txt);
        ui_surface_button(s, &b_dots, sc.dock_dots ? "Dots: ON" : "Dots: OFF",
                          font_ui(), false, sc.dock_dots != 0, txt);
        ui_surface_button(s, &b_ico,  sc.show_desktop_icons ? "Icons: ON" : "Icons: OFF",
                          font_ui(), false, sc.show_desktop_icons != 0, txt);
        y += c_dock.h + 10;

    } else if (st->tab == 6) {
        /* 6: Users & Security */
        const char *cur = auth_get_current_user();
        rect_t c_sec = { px, y, pw, 72 };
        settings_paint_card_hdr(s, &c_sec, "Session & Security");
        char uline[80];
        snprintf(uline, sizeof(uline), "@%s  |  Authenticated local session",
                 (cur && cur[0]) ? cur : "myos");
        text_draw_fit(s, font_bold(), c_sec.x + 14, c_sec.y + 36, uline, c_sec.w - 148, txt);
        rect_t b_lock = { c_sec.x + c_sec.w - 126, c_sec.y + 28, 112, 28 };
        surface_rounded_fill(s, &b_lock, 6, TH_BTN_CLOSE);
        text_draw(s, font_bold(), b_lock.x + (b_lock.w - text_width(font_bold(), "Lock Session")) / 2,
                  b_lock.y + 7, "Lock Session", RGB(0xFF, 0xFF, 0xFF));
        y += c_sec.h + 10;

        rect_t c_usr = { px, y, pw, c->h - (y - c->y) - 44 };
        if (c_usr.h < 220) c_usr.h = 220;
        settings_paint_card_hdr(s, &c_usr, "Local Accounts");
        rect_t scard = { c_usr.x - c->x + WM_BORDER_W,
                         c_usr.y - c->y + WM_BORDER_W + WM_TITLEBAR_H,
                         c_usr.w, c_usr.h };
        settings_layout_users(st, &scard, scard.y + 32);
        wg_paint(&st->users_root, s);
        y += c_usr.h + 10;
    }

    /* Bottom Persistent Save/Status Bar */
    rect_t foot = { c->x, c->y + c->h - 32, c->w, 32 };
    surface_fill_rect(s, &foot, surf_al);
    surface_fill_rect(s, &(rect_t){ foot.x, foot.y, foot.w, 1 }, border);
    if (st->msg[0]) {
        color_t mc = st->msg_is_err ? TH_TERM_ERR : ok_col;
        ui_fill_dot(s, foot.x + 14, foot.y + 16, 3, mc);
        text_draw_fit(s, font_bold(), foot.x + 24, foot.y + 9, st->msg, foot.w - 230, mc);
    } else {
        text_draw(s, font_ui(), foot.x + 14, foot.y + 9,
                  "Changes apply live and persist to disk.", muted);
    }
    rect_t f_save = { foot.x + foot.w - 92, foot.y + 5, 82, 22 };
    surface_rounded_fill(s, &f_save, 5, accent);
    text_draw(s, font_bold(), f_save.x + (f_save.w - text_width(font_bold(), "Save")) / 2,
              f_save.y + 4, "Save", ui_on_color(accent));
}

static bool settings_event(wm_window_t *w, const gui_event_t *e) {
    settings_state_t *st = (settings_state_t *)w->user;
    if (!st) return false;
    rect_t c;
    wm_client_screen_rect(w, &c);
    rect_t pane = settings_pane_rect(&c);
    int px = pane.x, pw = pane.w;

    if (e->type == EV_MOUSE_MOVE) {
        int ht = -1;
        if (e->x >= c.x + 8 && e->x < c.x + SETTINGS_SIDEBAR_W - 9) {
            for (int t = 0; t < SETTINGS_TABS; t++) {
                int ty = c.y + 34 + t * 36;
                if (e->y >= ty && e->y < ty + 30) { ht = t; break; }
            }
        }
        if (ht != st->hover_tab) {
            st->hover_tab = ht;
            wm_invalidate(w);
        }
        if (st->tab == 1 && st->br_drag) {
            rect_t g = { px + 14, pane.y - st->scroll_y + 196 + 92, pw - 28, 14 };
            if (input_button_down(0)) {
                g_ui_brightness = (uint8_t)settings_slider_val(&g, e->x, 30, 100);
                backlight_set_percent(g_ui_brightness);
                settings_refresh_theme(ui_theme_is_dark(), ui_theme_get_accent(), g_ui_cur_accent_hover);
                wm_invalidate_all();
                desktop_invalidate();
            } else {
                st->br_drag = 0;
                settings_persist_all();
            }
            return true;
        }
        if (st->tab == 2 && st->vol_drag) {
            rect_t g = { px + 14, pane.y - st->scroll_y + 118 + 40, pw - 28, 14 };
            if (input_button_down(0)) {
                int v = settings_slider_val(&g, e->x, 0, 100);
                sound_set_volume(v);
                char b[40];
                snprintf(b, sizeof(b), "Volume: %d%%", v);
                settings_set_msg(st, b, false);
            } else {
                st->vol_drag = 0;
                settings_persist_all();
            }
            wm_invalidate(w);
            return true;
        }
        if (st->tab == 3 && st->ms_drag) {
            rect_t g = { px + 14, pane.y - st->scroll_y + 56, pw - 28, 14 };
            if (input_button_down(0)) {
                int ns = settings_slider_val(&g, e->x, 1, 10);
                mouse_set_sensitivity((uint8_t)ns);
                char b[40];
                snprintf(b, sizeof(b), "Mouse sensitivity: %d / 10", ns);
                settings_set_msg(st, b, false);
            } else {
                st->ms_drag = 0;
                settings_persist_all();
            }
            wm_invalidate(w);
            return true;
        }
        if (st->tab == 3) {
            rect_t pad = { px + 14, pane.y - st->scroll_y + 158 + 74, pw - 28, 80 };
            if (rect_contains_point(&pad, e->x, e->y)) {
                st->pad_x = e->x - pad.x;
                st->pad_y = e->y - pad.y;
                st->pad_active = true;
                wm_invalidate(w);
            }
        }
    }

    if (e->type == EV_MOUSE_UP && e->button == 0) {
        if (st->vol_drag || st->br_drag || st->ms_drag) {
            st->vol_drag = 0;
            st->br_drag = 0;
            st->ms_drag = 0;
            settings_persist_all();
        }
    }

    if (e->type == EV_MOUSE_SCROLL) {
        if (st->tab == 2) {
            rect_t vg = { px + 14, pane.y - st->scroll_y + 118 + 40, pw - 28, 14 };
            if (rect_contains_point(&vg, e->x, e->y)) {
                int v = sound_get_volume() + ((e->scroll > 0) ? 5 : -5);
                if (v < 0) v = 0;
                if (v > 100) v = 100;
                sound_set_volume(v);
                settings_persist_all();
                wm_invalidate(w);
                return true;
            }
        }
        st->scroll_y += (e->scroll > 0) ? -24 : 24;
        if (st->scroll_y < 0) st->scroll_y = 0;
        if (st->scroll_y > 160) st->scroll_y = 160;
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        /* Bottom Save button */
        rect_t f_save = { c.x + c.w - 92, c.y + c.h - 27, 82, 22 };
        if (rect_contains_point(&f_save, e->x, e->y)) {
            settings_persist_all();
            settings_set_msg(st, "Settings saved to disk", false);
            sound_play_click();
            wm_invalidate(w);
            return true;
        }

        /* Sidebar tab switch */
        if (e->x >= c.x + 8 && e->x < c.x + SETTINGS_SIDEBAR_W - 9) {
            for (int t = 0; t < SETTINGS_TABS; t++) {
                int ty = c.y + 34 + t * 36;
                if (e->y >= ty && e->y < ty + 30) {
                    st->tab = t;
                    st->scroll_y = 0;
                    sound_play_click();
                    wm_invalidate(w);
                    return true;
                }
            }
        }

        int y0 = pane.y - st->scroll_y;
        if (st->tab == 0) {
            rect_t sw_dark = { px + pw - 58, y0 + 33, 44, 22 };
            rect_t sw_rnd  = { px + pw - 58, y0 + 61, 44, 22 };
            if (rect_contains_point(&sw_dark, e->x, e->y)) {
                settings_refresh_theme(!ui_theme_is_dark(), ui_theme_get_accent(), g_ui_cur_accent_hover);
                settings_persist_all();
                settings_set_msg(st, ui_theme_is_dark() ? "Dark mode enabled" : "Light mode enabled", false);
                sound_play_click();
                desktop_invalidate();
                wm_invalidate_all();
                return true;
            }
            if (rect_contains_point(&sw_rnd, e->x, e->y)) {
                g_ui_rounded = !g_ui_rounded;
                settings_refresh_theme(ui_theme_is_dark(), ui_theme_get_accent(), g_ui_cur_accent_hover);
                settings_persist_all();
                settings_set_msg(st, g_ui_rounded ? "Rounded corners enabled" : "Sharp corners enabled", false);
                sound_play_click();
                desktop_invalidate();
                wm_invalidate_all();
                return true;
            }
            /* 6 Accent Swatches */
            int sw_gap = 6;
            int sw_w = (pw - 28 - (SETTINGS_ACCENTS - 1) * sw_gap) / SETTINGS_ACCENTS;
            for (int i = 0; i < SETTINGS_ACCENTS; i++) {
                rect_t sw = { px + 14 + i * (sw_w + sw_gap), y0 + 102 + 34, sw_w, 30 };
                if (rect_contains_point(&sw, e->x, e->y)) {
                    settings_refresh_theme(ui_theme_is_dark(), g_settings_accents[i].col, g_settings_accents[i].hov);
                    settings_persist_all();
                    char b[48];
                    snprintf(b, sizeof(b), "Accent set to %s", g_settings_accents[i].name);
                    settings_set_msg(st, b, false);
                    sound_play_click();
                    desktop_invalidate();
                    wm_invalidate_all();
                    return true;
                }
            }
            /* 4 Wallpaper Style cards */
            int wgap = 8;
            int ww = (pw - 28 - (SETTINGS_WALLS - 1) * wgap) / SETTINGS_WALLS;
            for (int i = 0; i < SETTINGS_WALLS; i++) {
                rect_t wr = { px + 14 + i * (ww + wgap), y0 + 190 + 34, ww, 84 };
                if (rect_contains_point(&wr, e->x, e->y)) {
                    desktop_set_wallpaper_style(i);
                    settings_persist_all();
                    char b[64];
                    snprintf(b, sizeof(b), "Wallpaper: %s", g_settings_walls[i].name);
                    settings_set_msg(st, b, false);
                    sound_play_click();
                    desktop_invalidate();
                    wm_invalidate(w);
                    return true;
                }
            }
        } else if (st->tab == 1) {
            int dvals[3] = { 96, 120, 144 };
            int dw = (pw - 28 - 16) / 3;
            for (int i = 0; i < 3; i++) {
                rect_t dr = { px + 14 + i * (dw + 8), y0 + 108 + 34, dw, 30 };
                if (rect_contains_point(&dr, e->x, e->y)) {
                    theme_set_dpi(dvals[i]);
                    settings_persist_all();
                    char b[48];
                    snprintf(b, sizeof(b), "Scale set to %d DPI", dvals[i]);
                    settings_set_msg(st, b, false);
                    sound_play_click();
                    desktop_invalidate();
                    wm_invalidate_all();
                    return true;
                }
            }
            rect_t sw_nl = { px + pw - 58, y0 + 196 + 32, 44, 22 };
            if (rect_contains_point(&sw_nl, e->x, e->y)) {
                g_ui_night_light = !g_ui_night_light;
                settings_refresh_theme(ui_theme_is_dark(), ui_theme_get_accent(), g_ui_cur_accent_hover);
                settings_persist_all();
                settings_set_msg(st, g_ui_night_light ? "Night Light tint ON" : "Night Light tint OFF", false);
                sound_play_click();
                desktop_invalidate();
                wm_invalidate_all();
                return true;
            }
            rect_t bg = { px + 14, y0 + 196 + 92, pw - 28, 16 };
            if (rect_contains_point(&bg, e->x, e->y)) {
                st->br_drag = 1;
                g_ui_brightness = (uint8_t)settings_slider_val(&bg, e->x, 30, 100);
                backlight_set_percent(g_ui_brightness);
                settings_refresh_theme(ui_theme_is_dark(), ui_theme_get_accent(), g_ui_cur_accent_hover);
                wm_invalidate_all();
                desktop_invalidate();
                return true;
            }
            rect_t b_3d = { px + pw - 142, y0 + 196 + 122 + 10 + 42, 128, 26 };
            if (rect_contains_point(&b_3d, e->x, e->y)) {
                app_open_demo3d();
                return true;
            }
        } else if (st->tab == 2) {
            rect_t b_beep  = { px + 14, y0 + 72, 112, 26 };
            rect_t b_chime = { px + 134, y0 + 72, 112, 26 };
            rect_t b_mute  = { px + 254, y0 + 72, 104, 26 };
            if (rect_contains_point(&b_beep, e->x, e->y)) {
                sound_play_tone(880, 120);
                settings_set_msg(st, "Played test beep (880 Hz)", false);
                wm_invalidate(w);
                return true;
            }
            if (rect_contains_point(&b_chime, e->x, e->y)) {
                sound_play_chime();
                settings_set_msg(st, "Played audio chime", false);
                wm_invalidate(w);
                return true;
            }
            if (rect_contains_point(&b_mute, e->x, e->y)) {
                int cv = sound_get_volume();
                if (cv > 0) {
                    st->pre_mute_vol = cv;
                    sound_set_volume(0);
                    settings_set_msg(st, "Audio muted", false);
                } else {
                    int rv = (st->pre_mute_vol > 0) ? st->pre_mute_vol : 80;
                    sound_set_volume(rv);
                    char b[40];
                    snprintf(b, sizeof(b), "Audio unmuted (%d%%)", rv);
                    settings_set_msg(st, b, false);
                }
                settings_persist_all();
                wm_invalidate(w);
                return true;
            }
            rect_t vg = { px + 14, y0 + 118 + 40, pw - 28, 16 };
            if (rect_contains_point(&vg, e->x, e->y)) {
                st->vol_drag = 1;
                int v = settings_slider_val(&vg, e->x, 0, 100);
                sound_set_volume(v);
                char b[40];
                snprintf(b, sizeof(b), "Volume: %d%%", v);
                settings_set_msg(st, b, false);
                wm_invalidate(w);
                return true;
            }
        } else if (st->tab == 3) {
            rect_t mg = { px + 14, y0 + 56, pw - 28, 16 };
            if (rect_contains_point(&mg, e->x, e->y)) {
                st->ms_drag = 1;
                int ns = settings_slider_val(&mg, e->x, 1, 10);
                mouse_set_sensitivity((uint8_t)ns);
                char b[40];
                snprintf(b, sizeof(b), "Mouse sensitivity: %d / 10", ns);
                settings_set_msg(st, b, false);
                wm_invalidate(w);
                return true;
            }
            rect_t b_sl = { px + 14, y0 + 80, 96, 26 };
            rect_t b_fa = { px + 118, y0 + 80, 96, 26 };
            uint8_t s0 = mouse_get_sensitivity();
            if (rect_contains_point(&b_sl, e->x, e->y) && s0 > 1) {
                mouse_set_sensitivity((uint8_t)(s0 - 1));
                settings_persist_all();
                sound_play_click();
                wm_invalidate(w);
                return true;
            }
            if (rect_contains_point(&b_fa, e->x, e->y) && s0 < 10) {
                mouse_set_sensitivity((uint8_t)(s0 + 1));
                settings_persist_all();
                sound_play_click();
                wm_invalidate(w);
                return true;
            }
            rect_t sw_ac = { px + pw - 58, y0 + 115, 44, 22 };
            if (rect_contains_point(&sw_ac, e->x, e->y)) {
                mouse_set_acceleration(!mouse_get_acceleration());
                settings_persist_all();
                settings_set_msg(st, mouse_get_acceleration() ? "Acceleration enabled" : "Acceleration disabled", false);
                sound_play_click();
                wm_invalidate(w);
                return true;
            }
            rect_t pad = { px + 14, y0 + 158 + 74, pw - 28, 80 };
            if (rect_contains_point(&pad, e->x, e->y)) {
                st->pad_x = e->x - pad.x;
                st->pad_y = e->y - pad.y;
                st->pad_clicks++;
                st->pad_active = true;
                sound_play_click();
                wm_invalidate(w);
                return true;
            }
        } else if (st->tab == 4) {
            rect_t b_dhcp = { px + 14, y0 + 184, 152, 28 };
            rect_t b_ref  = { px + 176, y0 + 184, 100, 28 };
            if (rect_contains_point(&b_dhcp, e->x, e->y)) {
                if (dhcp_renew() == 0) {
                    settings_set_msg(st, "DHCP lease renewed", false);
                } else if (dhcp_discover() == 0) {
                    char q[20], b[48];
                    settings_ipv4(dhcp_get_ip(), q, sizeof(q));
                    snprintf(b, sizeof(b), "DHCP acquired: %s", q);
                    settings_set_msg(st, b, false);
                } else {
                    settings_set_msg(st, "DHCP: no server response", true);
                }
                sound_play_click();
                wm_invalidate(w);
                return true;
            }
            if (rect_contains_point(&b_ref, e->x, e->y)) {
                settings_set_msg(st, "Network stats refreshed", false);
                sound_play_click();
                wm_invalidate(w);
                return true;
            }
        } else if (st->tab == 5) {
            storage_device_info_t devs[8];
            int ndevs = storage_get_devices(devs, 8);
            int show = (ndevs > 0) ? (ndevs < 6 ? ndevs : 6) : 0;
            int sh = 38 + (show > 0 ? show * 36 : 24);
            int act_y = y0 + 124 + sh + 10;
            rect_t b_save = { px + 14, act_y + 13, 132, 28 };
            rect_t b_rst  = { px + 156, act_y + 13, 132, 28 };
            if (rect_contains_point(&b_save, e->x, e->y)) {
                settings_persist_all();
                settings_set_msg(st, "All settings saved to persistent storage", false);
                sound_play_click();
                wm_invalidate(w);
                return true;
            }
            if (rect_contains_point(&b_rst, e->x, e->y)) {
                settings_reset_defaults(st);
                sound_play_click();
                wm_invalidate(w);
                return true;
            }
        } else if (st->tab == 7) {
            desktop_shell_cfg_t sc;
            desktop_get_shell_cfg(&sc);
            int bw = (pw - 28 - 16) / 3;
            uint8_t hvals[3] = { 36, 46, 54 };
            for (int i = 0; i < 3; i++) {
                rect_t br = { px + 14 + i * (bw + 8), y0 + 34, bw, 28 };
                if (rect_contains_point(&br, e->x, e->y)) {
                    sc.topbar_h = hvals[i];
                    desktop_set_shell_cfg(&sc);
                    settings_set_msg(st, "Top bar height updated", false);
                    sound_play_click();
                    wm_invalidate_all();
                    return true;
                }
            }
            rect_t b_flt = { px + 14, y0 + 74, (pw - 36) / 2, 28 };
            rect_t b_clk = { b_flt.x + b_flt.w + 8, y0 + 74, (pw - 36) / 2, 28 };
            if (rect_contains_point(&b_flt, e->x, e->y)) {
                sc.topbar_floating = sc.topbar_floating ? 0 : 1;
                desktop_set_shell_cfg(&sc);
                settings_set_msg(st, "Top bar style updated", false);
                sound_play_click();
                wm_invalidate_all();
                return true;
            }
            if (rect_contains_point(&b_clk, e->x, e->y)) {
                sc.clock_24h = sc.clock_24h ? 0 : 1;
                desktop_set_shell_cfg(&sc);
                settings_set_msg(st, "Clock format updated", false);
                sound_play_click();
                wm_invalidate(w);
                return true;
            }
            int dy0 = y0 + 128 + 10;
            uint8_t dvals[3] = { 32, 40, 48 };
            for (int i = 0; i < 3; i++) {
                rect_t dr = { px + 14 + i * (bw + 8), dy0 + 34, bw, 28 };
                if (rect_contains_point(&dr, e->x, e->y)) {
                    sc.dock_size = dvals[i];
                    desktop_set_shell_cfg(&sc);
                    settings_set_msg(st, "Dock size updated", false);
                    sound_play_click();
                    wm_invalidate_all();
                    return true;
                }
            }
            int tw3 = (pw - 28 - 16) / 3;
            rect_t b_ah   = { px + 14, dy0 + 74, tw3, 28 };
            rect_t b_dots = { b_ah.x + tw3 + 8, dy0 + 74, tw3, 28 };
            rect_t b_ico  = { b_dots.x + tw3 + 8, dy0 + 74, tw3, 28 };
            if (rect_contains_point(&b_ah, e->x, e->y)) {
                sc.dock_autohide = sc.dock_autohide ? 0 : 1;
                desktop_set_shell_cfg(&sc);
                settings_set_msg(st, "Dock auto-hide updated", false);
                sound_play_click();
                wm_invalidate_all();
                return true;
            }
            if (rect_contains_point(&b_dots, e->x, e->y)) {
                sc.dock_dots = sc.dock_dots ? 0 : 1;
                desktop_set_shell_cfg(&sc);
                settings_set_msg(st, "Dock dots updated", false);
                sound_play_click();
                wm_invalidate(w);
                return true;
            }
            if (rect_contains_point(&b_ico, e->x, e->y)) {
                sc.show_desktop_icons = sc.show_desktop_icons ? 0 : 1;
                desktop_set_shell_cfg(&sc);
                settings_set_msg(st, "Desktop icons updated", false);
                sound_play_click();
                wm_invalidate(w);
                return true;
            }
        } else if (st->tab == 6) {
            rect_t b_lock = { px + pw - 126, y0 + 28, 112, 28 };
            if (rect_contains_point(&b_lock, e->x, e->y)) {
                login_lock();
                desktop_invalidate();
                return true;
            }
            int c_usr_y = y0 + 82;
            int c_usr_h = c.h - (c_usr_y - c.y) - 44;
            if (c_usr_h < 220) c_usr_h = 220;
            rect_t scard = { px - c.x + WM_BORDER_W,
                             c_usr_y - c.y + WM_BORDER_W + WM_TITLEBAR_H,
                             pw, c_usr_h };
            settings_layout_users(st, &scard, scard.y + 32);
            gui_event_t ev = *e;
            ev.x = e->x - c.x + WM_BORDER_W;
            ev.y = e->y - c.y + WM_BORDER_W + WM_TITLEBAR_H;
            if (wg_event(&st->users_root, &ev)) {
                sound_play_click();
                wm_invalidate(w);
                return true;
            }
        }
    }

    if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_ESCAPE) {
        wm_close(w);
        return true;
    }

    if ((e->type == EV_MOUSE_MOVE || e->type == EV_KEY_DOWN) && st->tab == 6) {
        int y0 = pane.y - st->scroll_y;
        int c_usr_y = y0 + 82;
        int c_usr_h = c.h - (c_usr_y - c.y) - 44;
        if (c_usr_h < 220) c_usr_h = 220;
        rect_t scard = { px - c.x + WM_BORDER_W,
                         c_usr_y - c.y + WM_BORDER_W + WM_TITLEBAR_H,
                         pw, c_usr_h };
        settings_layout_users(st, &scard, scard.y + 32);
        gui_event_t ev = *e;
        ev.x = e->x - c.x + WM_BORDER_W;
        ev.y = e->y - c.y + WM_BORDER_W + WM_TITLEBAR_H;
        bool ret = wg_event(&st->users_root, &ev);
        if (ret) wm_invalidate(w);
        return ret;
    }

    return false;
}

static void settings_on_close(wm_window_t *w) {
    settings_state_t *st = (settings_state_t *)w->user;
    if (!st) return;
    kfree(st);
    w->user = NULL;
}

void app_open_settings(void) {
    settings_load_saved_once();
    wm_window_t *existing = wm_find("Settings & Control Center");
    if (existing) {
        wm_focus(existing);
        return;
    }
    wm_window_t *w = wm_create("Settings & Control Center", 140, 68, 700, 500);
    if (!w) return;
    settings_state_t *st = (settings_state_t *)kmalloc(sizeof(settings_state_t));
    if (!st) return;
    memset(st, 0, sizeof(settings_state_t));
    st->hover_tab = -1;
    st->pre_mute_vol = 80;
    w->user = st;
    w->paint = settings_paint;
    w->event = settings_event;
    w->on_close = settings_on_close;

    /* Users page toolkit widgets */
    wg_init(&st->users_root, rect_make(0, 0, 1, 1));
    wg_label_init(&st->add_title, rect_make(0, 0, 1, 1), "Add local user", TH_TEXT_SECONDARY);
    wg_label_init(&st->pw_title, rect_make(0, 0, 1, 1), st->pw_title_text, TH_TEXT_SECONDARY);
    for (int i = 0; i < SETTINGS_USER_ROWS; i++) {
        wg_row_init(&st->users_rows[i], rect_make(0, 0, 1, 1), "", "", i,
                    NULL, NULL, NULL, st);
        wg_add(&st->users_root, &st->users_rows[i].w);
        st->users_rows[i].w.visible = false;
    }
    wg_textfield_init(&st->add_user_field, rect_make(0, 0, 1, 1), "Username", NULL, st);
    wg_textfield_init(&st->add_pass_field, rect_make(0, 0, 1, 1), "Password", NULL, st);
    wg_button_init(&st->add_user_btn, rect_make(0, 0, 1, 1), "Create", settings_add_user_click, st);
    wg_textfield_init(&st->newpass_field, rect_make(0, 0, 1, 1), "New password", NULL, st);
    wg_button_init(&st->change_pass_btn, rect_make(0, 0, 1, 1), "Update", settings_change_pass_click, st);
    wg_add(&st->users_root, &st->add_title.w);
    wg_add(&st->users_root, &st->add_user_field.w);
    wg_add(&st->users_root, &st->add_pass_field.w);
    wg_add(&st->users_root, &st->add_user_btn.w);
    wg_add(&st->users_root, &st->pw_title.w);
    wg_add(&st->users_root, &st->newpass_field.w);
    wg_add(&st->users_root, &st->change_pass_btn.w);
    st->add_title.w.visible       = false;
    st->pw_title.w.visible        = false;
    st->add_user_field.w.visible  = false;
    st->add_pass_field.w.visible  = false;
    st->add_user_btn.w.visible    = false;
    st->newpass_field.w.visible   = false;
    st->change_pass_btn.w.visible = false;
}

/* ---- Calendar App ------------------------------------------------------- */

typedef struct cal_state {
    int year;
    int month; /* 1 - 12 */
    int cur_year;
    int cur_month;
    int cur_day;
} cal_state_t;

static int is_leap_year(int y) {
    return (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0));
}

static int days_in_month(int y, int m) {
    static const int d[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m == 2) return 28 + is_leap_year(y);
    if (m >= 1 && m <= 12) return d[m - 1];
    return 30;
}

static int first_day_of_month(int y, int m) {
    static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y -= 1;
    return (y + y/4 - y/100 + y/400 + t[m-1] + 1) % 7;
}

static const char *month_names[] = {
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December"
};

static void cal_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    cal_state_t *st = (cal_state_t *)w->user;
    surface_fill_rect(s, c, TH_BG_DEEP);

    /* Header with Month Year, Today jump, and Prev/Next buttons */
    rect_t hdr = { c->x + 10, c->y + 8, c->w - 20, 34 };
    surface_rounded_fill(s, &hdr, 7, TH_SURFACE);
    surface_rounded_outline(s, &hdr, 7, TH_BORDER, 1);

    rect_t btn_prev = { hdr.x + 8, hdr.y + 5, 28, 24 };
    rect_t btn_next = { hdr.x + hdr.w - 36, hdr.y + 5, 28, 24 };
    surface_rounded_fill(s, &btn_prev, 4, TH_SURFACE_ALT);
    surface_rounded_outline(s, &btn_prev, 4, TH_BORDER, 1);
    surface_rounded_fill(s, &btn_next, 4, TH_SURFACE_ALT);
    surface_rounded_outline(s, &btn_next, 4, TH_BORDER, 1);
    text_draw(s, font_bold(), btn_prev.x + 9, btn_prev.y + 4, "<", TH_TEXT_PRIMARY);
    text_draw(s, font_bold(), btn_next.x + 10, btn_next.y + 4, ">", TH_TEXT_PRIMARY);

    char title_buf[64];
    snprintf(title_buf, sizeof(title_buf), "%s %d", month_names[st->month - 1], st->year);
    int tw = text_width(font_bold(), title_buf);
    text_draw(s, font_bold(), hdr.x + (hdr.w - tw) / 2, hdr.y + 8, title_buf, TH_TEXT_PRIMARY);

    /* Weekday columns */
    static const char *wk_names[] = { "Su", "Mo", "Tu", "We", "Th", "Fr", "Sa" };
    int col_w = (c->w - 24) / 7;
    int row_h = (c->h - 110) / 6;
    if (row_h < 22) row_h = 22;
    if (row_h > 42) row_h = 42;
    int start_y = c->y + 50;

    for (int i = 0; i < 7; i++) {
        int wx = c->x + 12 + i * col_w;
        color_t col = (i == 0 || i == 6) ? TH_ACCENT_PRIMARY : TH_TEXT_SECONDARY;
        int ww = text_width(font_bold(), wk_names[i]);
        text_draw(s, font_bold(), wx + (col_w - ww) / 2, start_y, wk_names[i], col);
    }

    /* Day numbers */
    int fday = first_day_of_month(st->year, st->month);
    int total_days = days_in_month(st->year, st->month);
    int cell_y = start_y + 22;

    for (int d = 1; d <= total_days; d++) {
        int slot = fday + d - 1;
        int row = slot / 7;
        int col = slot % 7;
        int dx = c->x + 12 + col * col_w;
        int dy = cell_y + row * row_h;

        bool is_today = (st->year == st->cur_year && st->month == st->cur_month && d == st->cur_day);

        if (is_today) {
            rect_t pill = { dx + (col_w - 26) / 2, dy - 2, 26, 22 };
            surface_rounded_fill(s, &pill, 11, TH_ACCENT_PRIMARY);
        }

        char num_str[8];
        snprintf(num_str, sizeof(num_str), "%d", d);
        int nw = text_width(is_today ? font_bold() : font_ui(), num_str);
        color_t tc = is_today ? ui_on_color(TH_ACCENT_PRIMARY) : TH_TEXT_PRIMARY;
        text_draw(s, is_today ? font_bold() : font_ui(), dx + (col_w - nw) / 2, dy + 2, num_str, tc);
    }

    /* Footer: Current accurate RTC time + Today button */
    datetime_t dt;
    rtc_get_time(&dt);
    rect_t foot_box = { c->x + 12, c->y + c->h - 32, c->w - 24, 24 };
    surface_rounded_fill(s, &foot_box, 5, TH_SURFACE);
    surface_rounded_outline(s, &foot_box, 5, TH_BORDER, 1);
    char foot_buf[64];
    snprintf(foot_buf, sizeof(foot_buf), "RTC: %02u:%02u:%02u UTC", dt.hour, dt.minute, dt.second);
    text_draw(s, font_mono(), foot_box.x + 10, foot_box.y + 5, foot_buf, TH_ACCENT_PRIMARY);
    rect_t btn_today = { foot_box.x + foot_box.w - 58, foot_box.y + 3, 52, 18 };
    surface_rounded_fill(s, &btn_today, 9, ui_mix(TH_SURFACE_ALT, TH_ACCENT_PRIMARY, 24));
    text_draw(s, font_bold(), btn_today.x + (btn_today.w - text_width(font_bold(), "Today")) / 2,
              btn_today.y + 2, "Today", TH_ACCENT_PRIMARY);
}

static bool cal_event(wm_window_t *w, const gui_event_t *e) {
    cal_state_t *st = (cal_state_t *)w->user;
    rect_t c;
    wm_client_screen_rect(w, &c);

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        rect_t hdr = { c.x + 10, c.y + 8, c.w - 20, 34 };
        rect_t btn_prev = { hdr.x + 8, hdr.y + 5, 28, 24 };
        rect_t btn_next = { hdr.x + hdr.w - 36, hdr.y + 5, 28, 24 };
        rect_t foot_box = { c.x + 12, c.y + c.h - 32, c.w - 24, 24 };
        rect_t btn_today = { foot_box.x + foot_box.w - 58, foot_box.y + 3, 52, 18 };

        if (rect_contains_point(&btn_prev, e->x, e->y)) {
            st->month--;
            if (st->month < 1) { st->month = 12; st->year--; }
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&btn_next, e->x, e->y)) {
            st->month++;
            if (st->month > 12) { st->month = 1; st->year++; }
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&btn_today, e->x, e->y)) {
            st->year = st->cur_year;
            st->month = st->cur_month;
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
    }

    if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_ESCAPE) {
        wm_close(w);
        return true;
    }
    return false;
}

static void cal_on_close(wm_window_t *w) {
    cal_state_t *st = (cal_state_t *)w->user;
    if (!st) return;
    kfree(st);
    w->user = NULL;
}

void app_open_calendar(void) {
    wm_window_t *existing = wm_find("Calendar");
    if (existing) {
        wm_focus(existing);
        return;
    }

    datetime_t dt;
    rtc_get_time(&dt);

    wm_window_t *w = wm_create("Calendar", 260, 80, 340, 300);
    if (!w) return;
    cal_state_t *st = (cal_state_t *)kmalloc(sizeof(cal_state_t));
    if (!st) return;
    st->year = dt.year ? dt.year : 2026;
    st->month = dt.month ? dt.month : 10;
    st->cur_year = st->year;
    st->cur_month = st->month;
    st->cur_day = dt.day ? dt.day : 8;

    w->user = st;
    w->paint = cal_paint;
    w->event = cal_event;
    w->on_close = cal_on_close;
}

/* ---- Network Manager App ------------------------------------------------ */

static void net_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    (void)w;
    surface_fill_rect(s, c, TH_BG_DEEP);

    net_state_t net;
    net_get_state(&net);

    int card_w = c->w - 24;

    /* Card 1: Ethernet */
    rect_t card_eth = { c->x + 12, c->y + 12, card_w, 76 };
    surface_rounded_fill(s, &card_eth, RADIUS_CARD, TH_SURFACE);
    surface_rounded_outline(s, &card_eth, RADIUS_CARD, TH_BORDER, 1);
    text_draw(s, font_bold(), card_eth.x + 16, card_eth.y + 10, "Ethernet (eth0)", TH_TEXT_PRIMARY);
    text_draw(s, font_ui(), card_eth.x + 16, card_eth.y + 30,
              net.eth_connected ? "Status: Connected" : "Status: Cable Disconnected",
              net.eth_connected ? ui_theme.success : TH_TEXT_MUTED);
    char dns_str[20];
    uint32_t dns_ip = dns_get_server();
    if (dns_ip) settings_ipv4(dns_ip, dns_str, sizeof(dns_str));
    else        ui_strcpy(dns_str, sizeof(dns_str), "n/a");
    char eth_ip_str[80];
    snprintf(eth_ip_str, sizeof(eth_ip_str), "IPv4: %s  |  DNS: %s",
             net.eth_ip[0] ? net.eth_ip : "0.0.0.0", dns_str);
    text_draw_fit(s, font_mono(), card_eth.x + 16, card_eth.y + 50, eth_ip_str, card_eth.w - 32, TH_TEXT_MUTED);

    rect_t btn_eth = { card_eth.x + card_eth.w - 96, card_eth.y + 10, 84, 24 };
    color_t eth_bg = net.eth_connected ? TH_SURFACE_ALT : TH_ACCENT_PRIMARY;
    surface_rounded_fill(s, &btn_eth, 6, eth_bg);
    if (net.eth_connected) surface_rounded_outline(s, &btn_eth, 6, TH_BORDER, 1);
    const char *eth_lbl = net.eth_connected ? "Disconnect" : "Connect";
    text_draw(s, font_ui(), btn_eth.x + (btn_eth.w - text_width(font_ui(), eth_lbl)) / 2,
              btn_eth.y + 5, eth_lbl, net.eth_connected ? TH_TEXT_PRIMARY : ui_on_color(eth_bg));

    /* Card 2: Wi-Fi (placeholder - no driver implemented) */
    rect_t card_wifi = { c->x + 12, c->y + 96, card_w, 80 };
    surface_rounded_fill(s, &card_wifi, RADIUS_CARD, TH_SURFACE);
    surface_rounded_outline(s, &card_wifi, RADIUS_CARD, TH_BORDER, 1);
    text_draw(s, font_bold(), card_wifi.x + 16, card_wifi.y + 10, "Wi-Fi (wlan0)", TH_TEXT_PRIMARY);
    text_draw(s, font_ui(), card_wifi.x + 16, card_wifi.y + 30, "No driver installed", TH_TEXT_MUTED);
    text_draw(s, font_mono(), card_wifi.x + 16, card_wifi.y + 50, "Install a compatible 802.11 driver to enable", TH_TEXT_MUTED);

    rect_t btn_wifi = { card_wifi.x + card_wifi.w - 96, card_wifi.y + 10, 84, 24 };
    surface_rounded_fill(s, &btn_wifi, 6, TH_SURFACE_ALT);
    text_draw(s, font_ui(), btn_wifi.x + (btn_wifi.w - text_width(font_ui(), "Unavailable")) / 2,
              btn_wifi.y + 5, "Unavailable", TH_TEXT_MUTED);

    /* Card 3: Bluetooth (placeholder - no driver implemented) */
    rect_t card_bt = { c->x + 12, c->y + 184, card_w, 80 };
    surface_rounded_fill(s, &card_bt, RADIUS_CARD, TH_SURFACE);
    surface_rounded_outline(s, &card_bt, RADIUS_CARD, TH_BORDER, 1);
    text_draw(s, font_bold(), card_bt.x + 16, card_bt.y + 10, "Bluetooth (bt0)", TH_TEXT_PRIMARY);
    text_draw(s, font_ui(), card_bt.x + 16, card_bt.y + 30, "No driver installed", TH_TEXT_MUTED);
    text_draw(s, font_mono(), card_bt.x + 16, card_bt.y + 50, "Install a compatible BT driver to enable", TH_TEXT_MUTED);

    rect_t btn_bt = { card_bt.x + card_bt.w - 96, card_bt.y + 10, 84, 24 };
    surface_rounded_fill(s, &btn_bt, 6, TH_SURFACE_ALT);
    text_draw(s, font_ui(), btn_bt.x + (btn_bt.w - text_width(font_ui(), "Unavailable")) / 2,
              btn_bt.y + 5, "Unavailable", TH_TEXT_MUTED);
}

static bool net_event(wm_window_t *w, const gui_event_t *e) {
    rect_t c;
    wm_client_screen_rect(w, &c);
    int card_w = c.w - 24;

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        rect_t btn_eth = { c.x + 12 + card_w - 96, c.y + 12 + 10, 84, 24 };
        /* Wi-Fi and Bluetooth buttons are disabled - no drivers */

        if (rect_contains_point(&btn_eth, e->x, e->y)) {
            net_toggle_eth();
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
        /* Wi-Fi and Bluetooth toggles are placeholders only */
    }

    if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_ESCAPE) {
        wm_close(w);
        return true;
    }
    return false;
}

void app_open_network(void) {
    wm_window_t *existing = wm_find("Network Connections");
    if (existing) {
        wm_focus(existing);
        return;
    }
    wm_window_t *w = wm_create("Network Connections", 180, 80, 440, 290);
    if (!w) return;
    w->paint = net_paint;
    w->event = net_event;
}

/* ---- Power & Battery Manager App ---------------------------------------- */

static int  g_power_profile = 0; /* 0: Balanced, 1: Performance, 2: Power Saver */
static bool g_pwr_sim_on    = false; /* OFF by default — truthful hardware readout */
static int  g_pwr_sim_pct   = 72;    /* UI preview battery level (0..100) */
static bool g_pwr_sim_chg   = false; /* UI preview charging toggle */
static bool g_pwr_sim_drag  = false; /* slider drag tracking */

typedef struct {
    rect_t card_bat;
    rect_t card_hw;
    rect_t card_sim;
    rect_t sim_toggle;
    rect_t sim_slider;
    rect_t sim_chg_btn;
    rect_t card_ctrl;
    rect_t prof[3];
    rect_t btn_ac;
    rect_t btn_sleep;
    bool   hw_two_col;
} power_layout_t;

static void power_compute_layout(const rect_t *c, power_layout_t *L) {
    int pad = 16;
    int card_w = c->w - pad * 2;
    if (card_w < 220) card_w = 220;
    int cx = c->x + pad;
    int y = c->y + pad;

    L->card_bat = (rect_t){ cx, y, card_w, 96 };
    y += L->card_bat.h + 8;

    L->hw_two_col = (card_w >= 400);
    L->card_hw = (rect_t){ cx, y, card_w, L->hw_two_col ? 68 : 108 };
    y += L->card_hw.h + 8;

    /* Clearly labeled UI Test / Preview card (does not affect hardware state) */
    int sim_h = g_pwr_sim_on ? 72 : 40;
    L->card_sim = (rect_t){ cx, y, card_w, sim_h };
    L->sim_toggle = (rect_t){ cx + card_w - 58, y + 9, 44, 22 };
    int sim_inner_w = card_w - 28;
    int chg_btn_w = 104;
    L->sim_slider  = (rect_t){ cx + 14, y + 44, sim_inner_w - chg_btn_w - 12, 14 };
    if (L->sim_slider.w < 80) L->sim_slider.w = 80;
    L->sim_chg_btn = (rect_t){ cx + card_w - 14 - chg_btn_w, y + 38, chg_btn_w, 24 };
    y += L->card_sim.h + 8;

    /* Check whether all 3 profile buttons fit on one row with generous padding */
    int inner_w = card_w - 32;
    int p_gap = 8;
    int pw3 = (inner_w - p_gap * 2) / 3;
    bool prof_one_row = (pw3 >= 104);
    bool act_one_row  = (inner_w >= 340);

    int ctrl_h = 34; /* title */
    ctrl_h += prof_one_row ? 36 : (28 * 3 + 16 + 4);
    ctrl_h += 8;
    ctrl_h += act_one_row ? 36 : (28 * 2 + 12);
    ctrl_h += 12;

    L->card_ctrl = (rect_t){ cx, y, card_w, ctrl_h };

    int py = L->card_ctrl.y + 32;
    if (prof_one_row) {
        int used = 0;
        for (int i = 0; i < 3; i++) {
            int w_i = (i == 2) ? (inner_w - used) : pw3;
            L->prof[i] = (rect_t){ cx + 16 + used, py, w_i, 28 };
            used += w_i + p_gap;
        }
        py += 38;
    } else {
        for (int i = 0; i < 3; i++) {
            L->prof[i] = (rect_t){ cx + 16, py, inner_w, 28 };
            py += 34;
        }
        py += 4;
    }

    if (act_one_row) {
        int bw = (inner_w - 8) / 2;
        L->btn_ac    = (rect_t){ cx + 16, py, bw, 28 };
        L->btn_sleep = (rect_t){ cx + 16 + bw + 8, py, inner_w - bw - 8, 28 };
    } else {
        L->btn_ac    = (rect_t){ cx + 16, py, inner_w, 28 };
        L->btn_sleep = (rect_t){ cx + 16, py + 34, inner_w, 28 };
    }
}

static void power_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    (void)w;
    color_t surf    = TH_SURFACE;
    color_t surf_al = TH_SURFACE_ALT;
    color_t border  = TH_BORDER;
    color_t accent  = TH_ACCENT_PRIMARY;
    color_t txt     = TH_TEXT_PRIMARY;
    color_t muted   = TH_TEXT_MUTED;
    color_t ok_col  = ui_theme.success;
    color_t warn_col = ui_theme.warning;

    surface_fill_rect(s, c, TH_BG_DEEP);

    power_state_t p;
    power_get_state(&p);

    power_layout_t L;
    power_compute_layout(c, &L);

    bool real_batt = (p.battery_percent > 0 || p.voltage_mv > 0);
    bool show_batt = real_batt || g_pwr_sim_on;
    bool is_sim    = (!real_batt && g_pwr_sim_on);
    int  disp_pct  = real_batt ? (int)p.battery_percent : g_pwr_sim_pct;
    bool disp_chg  = real_batt ? p.is_charging : g_pwr_sim_chg;
    if (disp_pct < 0) disp_pct = 0;
    if (disp_pct > 100) disp_pct = 100;

    /* Card 1: Power Source & Battery Gauge */
    surface_rounded_fill(s, &L.card_bat, RADIUS_CARD, surf);
    surface_rounded_outline(s, &L.card_bat, RADIUS_CARD, border, 1);

    text_draw(s, font_bold(), L.card_bat.x + 16, L.card_bat.y + 10,
              is_sim ? "Power Source [UI Preview]" : "Power Source", txt);
    const char *src_pill = is_sim ? "[UI Preview]"
                         : (real_batt ? (p.is_charging ? "Charging" : "Battery") : "AC Online");
    color_t src_col = is_sim ? warn_col
                    : (real_batt ? (p.is_charging ? ok_col : warn_col) : ok_col);
    ui_draw_pill(s, L.card_bat.x + L.card_bat.w - 16 - text_width(font_bold(), src_pill) - 14,
                 L.card_bat.y + 8, 18, src_pill, ui_mix(surf_al, src_col, 18), src_col);

    rect_t b_frame = { L.card_bat.x + 16, L.card_bat.y + 38, 60, 24 };
    surface_rounded_outline(s, &b_frame, 5, show_batt ? muted : border, 1);
    rect_t b_nub = { b_frame.x + b_frame.w, b_frame.y + 6, 4, 12 };
    surface_rounded_fill(s, &b_nub, 2, show_batt ? muted : border);

    if (show_batt) {
        int fill_w = (54 * disp_pct) / 100;
        if (fill_w < 3 && disp_pct > 0) fill_w = 3;
        color_t fill_col = disp_chg ? ok_col
                         : (disp_pct > 35 ? ok_col : (disp_pct > 15 ? warn_col : TH_TERM_ERR));
        if (fill_w > 0)
            surface_rounded_fill(s, &(rect_t){ b_frame.x + 3, b_frame.y + 3, fill_w, 18 }, 3, fill_col);

        char pct_buf[56];
        if (is_sim) {
            snprintf(pct_buf, sizeof(pct_buf), "Battery %d%% (%s) [UI Preview]",
                     disp_pct, disp_chg ? "Charging" : "Discharging");
        } else {
            snprintf(pct_buf, sizeof(pct_buf), "Battery %d%% (%s)",
                     disp_pct, disp_chg ? "Charging" : "Discharging");
        }
        text_draw_fit(s, font_bold(), L.card_bat.x + 92, L.card_bat.y + 35, pct_buf,
                      L.card_bat.w - 108, txt);

        char detail_buf[64];
        if (is_sim) {
            ui_strcpy(detail_buf, sizeof(detail_buf), "Preview only — acpi_pm hardware state unchanged");
        } else {
            snprintf(detail_buf, sizeof(detail_buf), "Voltage: %u mV  |  %s",
                     p.voltage_mv, p.status_str[0] ? p.status_str : "Active");
        }
        text_draw_fit(s, font_mono(), L.card_bat.x + 92, L.card_bat.y + 53, detail_buf,
                      L.card_bat.w - 108, muted);
        gui_usage_bar(s, L.card_bat.x + 16, L.card_bat.y + 76, L.card_bat.w - 32, 8,
                      (uint64_t)disp_pct, 100ULL, fill_col);
    } else {
        surface_rounded_fill(s, &(rect_t){ b_frame.x + 12, b_frame.y + 6, 36, 12 }, 3,
                             ui_mix(surf_al, ok_col, 20));
        ui_fill_dot(s, b_frame.x + 30, b_frame.y + 12, 3, ok_col);
        text_draw_fit(s, font_bold(), L.card_bat.x + 92, L.card_bat.y + 35,
                      "AC Power (No Battery)", L.card_bat.w - 108, txt);
        text_draw_fit(s, font_mono(), L.card_bat.x + 92, L.card_bat.y + 53,
                      p.status_str[0] ? p.status_str : "No Batt detected (mains power)",
                      L.card_bat.w - 108, muted);
        rect_t ac_bar = { L.card_bat.x + 16, L.card_bat.y + 78, L.card_bat.w - 32, 6 };
        surface_rounded_fill(s, &ac_bar, 3, ui_mix(surf_al, ok_col, 28));
    }

    /* Card 2: ACPI & Sleep/Idle Info (responsive 2-col or stacked) */
    surface_rounded_fill(s, &L.card_hw, RADIUS_CARD, surf);
    surface_rounded_outline(s, &L.card_hw, RADIUS_CARD, border, 1);
    text_draw(s, font_bold(), L.card_hw.x + 16, L.card_hw.y + 8, "Hardware Status", txt);

    if (L.hw_two_col) {
        int col2 = L.card_hw.x + L.card_hw.w / 2 + 8;
        text_draw(s, font_ui(), L.card_hw.x + 16, L.card_hw.y + 28, "ACPI Battery", muted);
        text_draw(s, font_mono(), L.card_hw.x + 112, L.card_hw.y + 28,
                  real_batt ? "PNP0C0A" : "No Batt", txt);
        text_draw(s, font_ui(), col2, L.card_hw.y + 28, "AC Adapter", muted);
        text_draw(s, font_mono(), col2 + 84, L.card_hw.y + 28, "ACPI0003", ok_col);

        text_draw(s, font_ui(), L.card_hw.x + 16, L.card_hw.y + 46, "Sleep / Idle", muted);
        text_draw(s, font_mono(), L.card_hw.x + 112, L.card_hw.y + 46,
                  p.is_standby ? "Standby" : "HLT", p.is_standby ? warn_col : txt);
        text_draw(s, font_ui(), col2, L.card_hw.y + 46, "Source", muted);
        text_draw(s, font_mono(), col2 + 84, L.card_hw.y + 46,
                  real_batt ? "Live ACPI" : "VM / AC", muted);
    } else {
        int ry = L.card_hw.y + 28;
        int rx = L.card_hw.x + L.card_hw.w - 16;
        const char *bv = real_batt ? "PNP0C0A" : "No Batt";
        text_draw(s, font_ui(), L.card_hw.x + 16, ry, "ACPI Battery", muted);
        text_draw(s, font_mono(), rx - text_width(font_mono(), bv), ry, bv, txt);
        ry += 19;
        text_draw(s, font_ui(), L.card_hw.x + 16, ry, "AC Adapter", muted);
        text_draw(s, font_mono(), rx - text_width(font_mono(), "ACPI0003"), ry, "ACPI0003", ok_col);
        ry += 19;
        const char *st_t = p.is_standby ? "Standby" : "HLT";
        text_draw(s, font_ui(), L.card_hw.x + 16, ry, "Sleep / Idle", muted);
        text_draw(s, font_mono(), rx - text_width(font_mono(), st_t), ry, st_t,
                  p.is_standby ? warn_col : txt);
        ry += 19;
        const char *sr_t = real_batt ? "Live ACPI" : "VM / AC";
        text_draw(s, font_ui(), L.card_hw.x + 16, ry, "Source", muted);
        text_draw(s, font_mono(), rx - text_width(font_mono(), sr_t), ry, sr_t, muted);
    }

    /* Card 3: Simulate Battery (UI Test) toggle — OFF by default! */
    surface_rounded_fill(s, &L.card_sim, RADIUS_CARD, surf);
    surface_rounded_outline(s, &L.card_sim, RADIUS_CARD, border, 1);
    text_draw(s, font_ui(), L.card_sim.x + 16, L.card_sim.y + 12,
              "Simulate Battery (UI Test)", txt);
    ui_draw_toggle(s, &L.sim_toggle, g_pwr_sim_on);
    if (g_pwr_sim_on) {
        settings_draw_slider(s, &L.sim_slider, g_pwr_sim_pct, 0, 100,
                             g_pwr_sim_chg ? ok_col : accent);
        surface_rounded_fill(s, &L.sim_chg_btn, 6,
                             g_pwr_sim_chg ? ui_mix(surf_al, ok_col, 24) : surf_al);
        surface_rounded_outline(s, &L.sim_chg_btn, 6,
                                g_pwr_sim_chg ? ok_col : border, 1);
        const char *cl = g_pwr_sim_chg ? "Charging" : "Discharging";
        int clw = text_width(font_ui(), cl);
        text_draw(s, font_ui(),
                  L.sim_chg_btn.x + (L.sim_chg_btn.w - clw) / 2,
                  L.sim_chg_btn.y + 5, cl, g_pwr_sim_chg ? ok_col : txt);
    }

    /* Card 4: Responsive Power Profile selector + Standby control */
    surface_rounded_fill(s, &L.card_ctrl, RADIUS_CARD, surf);
    surface_rounded_outline(s, &L.card_ctrl, RADIUS_CARD, border, 1);

    text_draw(s, font_bold(), L.card_ctrl.x + 16, L.card_ctrl.y + 9, "Power Profile", txt);

    const char *profs[3] = { "Balanced", "Performance", "Power Saver" };
    for (int i = 0; i < 3; i++) {
        rect_t pr = L.prof[i];
        bool active = (g_power_profile == i);
        color_t bg = active ? accent : surf_al;
        const baked_font_t *pf = active ? font_bold() : font_ui();
        surface_rounded_fill(s, &pr, 6, bg);
        if (!active)
            surface_rounded_outline(s, &pr, 6, border, 1);
        int lw = text_width(pf, profs[i]);
        int tx = (pr.w > lw + 8) ? (pr.x + (pr.w - lw) / 2) : (pr.x + 4);
        text_draw_fit(s, pf, tx, pr.y + 7, profs[i], pr.w - 8,
                      active ? ui_on_color(bg) : txt);
    }

    if (real_batt) {
        color_t bg = p.is_charging ? ui_mix(surf_al, ok_col, 24) : surf_al;
        surface_rounded_fill(s, &L.btn_ac, 6, bg);
        surface_rounded_outline(s, &L.btn_ac, 6, p.is_charging ? ok_col : border, 1);
        const char *al = p.is_charging ? "Unplug AC Charger" : "Plug In AC Charger";
        int lw = text_width(font_ui(), al);
        int tx = (L.btn_ac.w > lw + 8) ? (L.btn_ac.x + (L.btn_ac.w - lw) / 2) : (L.btn_ac.x + 4);
        text_draw_fit(s, font_ui(), tx, L.btn_ac.y + 7, al, L.btn_ac.w - 8, txt);
    } else {
        surface_rounded_fill(s, &L.btn_ac, 6, surf_al);
        const char *al = "AC Charger (N/A)";
        int lw = text_width(font_ui(), al);
        int tx = (L.btn_ac.w > lw + 8) ? (L.btn_ac.x + (L.btn_ac.w - lw) / 2) : (L.btn_ac.x + 4);
        text_draw_fit(s, font_ui(), tx, L.btn_ac.y + 7, al, L.btn_ac.w - 8, muted);
    }

    color_t sbg = p.is_standby ? warn_col : surf_al;
    surface_rounded_fill(s, &L.btn_sleep, 6, sbg);
    surface_rounded_outline(s, &L.btn_sleep, 6, p.is_standby ? warn_col : border, 1);
    const char *sl = p.is_standby ? "Exit Standby Mode" : "Enter Standby (HLT)";
    int slw = text_width(font_ui(), sl);
    int stx = (L.btn_sleep.w > slw + 8) ? (L.btn_sleep.x + (L.btn_sleep.w - slw) / 2) : (L.btn_sleep.x + 4);
    text_draw_fit(s, font_ui(), stx, L.btn_sleep.y + 7, sl, L.btn_sleep.w - 8,
                  p.is_standby ? ui_on_color(sbg) : txt);
}

static bool power_event(wm_window_t *w, const gui_event_t *e) {
    rect_t c;
    wm_client_screen_rect(w, &c);

    power_state_t p;
    power_get_state(&p);
    bool real_batt = (p.battery_percent > 0 || p.voltage_mv > 0);
    power_layout_t L;
    power_compute_layout(&c, &L);

    if (e->type == EV_MOUSE_MOVE && g_pwr_sim_drag && g_pwr_sim_on) {
        if (input_button_down(0)) {
            g_pwr_sim_pct = settings_slider_val(&L.sim_slider, e->x, 0, 100);
            wm_invalidate(w);
        } else {
            g_pwr_sim_drag = false;
        }
        return true;
    }

    if (e->type == EV_MOUSE_UP && e->button == 0 && g_pwr_sim_drag) {
        g_pwr_sim_drag = false;
        return true;
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        if (rect_contains_point(&L.sim_toggle, e->x, e->y)) {
            g_pwr_sim_on = !g_pwr_sim_on;
            g_pwr_sim_drag = false;
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
        if (g_pwr_sim_on) {
            if (rect_contains_point(&L.sim_slider, e->x, e->y)) {
                g_pwr_sim_drag = true;
                g_pwr_sim_pct = settings_slider_val(&L.sim_slider, e->x, 0, 100);
                wm_invalidate(w);
                return true;
            }
            if (rect_contains_point(&L.sim_chg_btn, e->x, e->y)) {
                g_pwr_sim_chg = !g_pwr_sim_chg;
                sound_play_click();
                wm_invalidate(w);
                return true;
            }
        }
        for (int i = 0; i < 3; i++) {
            if (rect_contains_point(&L.prof[i], e->x, e->y)) {
                g_power_profile = i;
                sound_play_click();
                wm_invalidate(w);
                return true;
            }
        }
        if (real_batt && rect_contains_point(&L.btn_ac, e->x, e->y)) {
            power_toggle_charging();
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
        if (rect_contains_point(&L.btn_sleep, e->x, e->y)) {
            power_set_standby(!p.is_standby);
            sound_play_click();
            wm_invalidate(w);
            return true;
        }
    }

    if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_ESCAPE) {
        wm_close(w);
        return true;
    }
    return false;
}

void app_open_power(void) {
    wm_window_t *existing = wm_find("Power & Battery Manager");
    if (existing) {
        wm_focus(existing);
        return;
    }
    wm_window_t *w = wm_create("Power & Battery Manager", 200, 80, 496, 424);
    if (!w) return;
    w->paint = power_paint;
    w->event = power_event;
}

/* ---- Screenshot ----------------------------------------------------------- */

/* There is no image encoder in the kernel, so a capture is stored as a plain
 * P6 PPM (header followed by raw RGB triples) under /screens. The back buffer
 * holds 32-bit XRGB pixels, which live in memory as B,G,R,X bytes on this
 * little-endian target, so red and blue swap on the way into the file. */
#define SHOT_DIR "/screens"

typedef struct {
    char path[96];       /* VFS path of the most recent capture   */
    char status[96];     /* result of the last operation          */
    int  count;          /* captures written by this window       */
    int  hover;          /* 1 while the pointer is over Capture   */
} shot_state_t;

static void shot_say(shot_state_t *st, const char *msg) {
    ui_strcpy(st->status, sizeof(st->status), msg);
}

/* First unused <n>.ppm slot in `dir` (finddir keeps this cheap). */
static uint32_t shot_free_index(vfs_node_t *dir) {
    for (uint32_t i = 1; i <= 999; i++) {
        char name[32];
        snprintf(name, sizeof(name), "%u.ppm", i);
        if (!vfs_finddir(dir, name)) return i;
    }
    return 0;
}

static void shot_capture(shot_state_t *st) {
    shot_say(st, "");

    fb_info_t *info = fb_get_info();
    uint32_t *bb = fb_get_backbuffer();
    if (!info || !bb || info->bpp < 24 || !info->width || !info->height) {
        shot_say(st, "No framebuffer available");
        sound_play_click();
        return;
    }

    int stride = fb_get_stride();
    if (stride <= 0) stride = (int)info->width;
    uint32_t w = info->width, h = info->height;

    vfs_node_t *root = vfs_resolve_path("/");
    vfs_node_t *dir = vfs_resolve_path(SHOT_DIR);
    if (!dir && root) dir = ramfs_create_dir(root, "screens");
    if (!dir) {
        shot_say(st, "Cannot open /screens");
        sound_play_click();
        return;
    }

    uint32_t idx = shot_free_index(dir);
    if (idx == 0) {
        shot_say(st, "No free slot in /screens");
        sound_play_click();
        return;
    }

    char name[32];
    snprintf(name, sizeof(name), "%u.ppm", idx);
    vfs_node_t *file = ramfs_create_file(dir, name);
    if (!file) {
        snprintf(st->status, sizeof(st->status), "Cannot create %s", name);
        sound_play_click();
        return;
    }

    char header[48];
    int hlen = snprintf(header, sizeof(header), "P6\n%u %u\n255\n", w, h);
    if (ramfs_write(file, 0, (uint32_t)hlen, header) != hlen) {
        shot_say(st, "Write failed");
        sound_play_click();
        return;
    }

    /* One row at a time: a full-frame buffer would be three bytes per pixel
     * of heap on top of the same amount inside the file. */
    uint32_t row_bytes = w * 3;
    uint8_t *row = kmalloc(row_bytes);
    if (!row) {
        shot_say(st, "Out of memory");
        sound_play_click();
        return;
    }

    for (uint32_t y = 0; y < h; y++) {
        const uint32_t *src = bb + (size_t)y * (size_t)stride;
        for (uint32_t x = 0; x < w; x++) {
            uint32_t px = src[x];
            row[x * 3 + 0] = (uint8_t)(px >> 16);
            row[x * 3 + 1] = (uint8_t)(px >> 8);
            row[x * 3 + 2] = (uint8_t)(px);
        }
        if (ramfs_write(file, (uint32_t)hlen + y * row_bytes, row_bytes, row) != (int)row_bytes) {
            kfree(row);
            shot_say(st, "Write failed");
            sound_play_click();
            return;
        }
    }
    kfree(row);

    st->count++;
    path_join(st->path, sizeof(st->path), SHOT_DIR, name);
    snprintf(st->status, sizeof(st->status), "Saved %ux%u RGB", w, h);
    /* The notification toast already chimes. */
    desktop_show_notification("Screenshot", st->path, TH_ACCENT_PRIMARY);
}

static rect_t shot_button_rect(const rect_t *c) {
    rect_t r = { c->x + 24, c->y + 44, 160, 34 };
    return r;
}

static void shot_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    shot_state_t *st = (shot_state_t *)w->user;
    surface_fill_rect(s, c, TH_BG_LOW);

    rect_t card = { c->x + 12, c->y + 10, c->w - 24, c->h - 20 };
    panel(s, &card, "Screen capture");

    rect_t btn = shot_button_rect(c);
    ui_surface_button(s, &btn, "Capture screen", font_bold(), st->hover == 1, false,
                      TH_TEXT_PRIMARY);

    fb_info_t *info = fb_get_info();
    char res[48];
    if (info) {
        snprintf(res, sizeof(res), "%ux%u, %u bpp", info->width, info->height, info->bpp);
    } else {
        ui_strcpy(res, sizeof(res), "no framebuffer");
    }
    text_draw(s, font_mono(), card.x + 12, card.y + 88, res, TH_TEXT_SECONDARY);

    char last[128];
    if (st->path[0]) {
        snprintf(last, sizeof(last), "Last: %s", st->path);
    } else {
        ui_strcpy(last, sizeof(last), "Last: (nothing captured yet)");
    }
    text_draw(s, font_ui(), card.x + 12, card.y + 112, last, TH_TEXT_PRIMARY);

    char count_line[64];
    snprintf(count_line, sizeof(count_line), "%d capture(s) from this window", st->count);
    text_draw(s, font_ui(), card.x + 12, card.y + 134, count_line, TH_TEXT_SECONDARY);

    if (st->status[0]) {
        text_draw(s, font_ui(), card.x + 12, card.y + card.h - 32, st->status,
                  TH_ACCENT_PRIMARY);
    }
}

static bool shot_event(wm_window_t *w, const gui_event_t *e) {
    shot_state_t *st = (shot_state_t *)w->user;
    rect_t c;
    wm_client_screen_rect(w, &c);
    rect_t btn = shot_button_rect(&c);

    if (e->type == EV_MOUSE_MOVE) {
        int hover = rect_contains_point(&btn, e->x, e->y) ? 1 : 0;
        if (hover != st->hover) {
            st->hover = hover;
            wm_invalidate(w);
        }
        return false;
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0 &&
        rect_contains_point(&btn, e->x, e->y)) {
        shot_capture(st);
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_ESCAPE) {
        wm_close(w);
        return true;
    }
    return false;
}

static void shot_on_close(wm_window_t *w) {
    shot_state_t *st = (shot_state_t *)w->user;
    if (!st) return;
    kfree(st);
    w->user = NULL;
}

void app_open_screenshot(void) {
    wm_window_t *existing = wm_find("Screenshot");
    if (existing) {
        wm_focus(existing);
        return;
    }
    wm_window_t *w = wm_create("Screenshot", 220, 120, 420, 300);
    if (!w) return;
    shot_state_t *st = kmalloc(sizeof(shot_state_t));
    if (!st) return;
    memset(st, 0, sizeof(shot_state_t));
    ui_strcpy(st->status, sizeof(st->status), "Ready");
    w->user = st;
    w->paint = shot_paint;
    w->event = shot_event;
    w->on_close = shot_on_close;
}

/* ---- Notes ---------------------------------------------------------------- */

/* Notes persisted to /home/notes.txt, falling back to /nova/notes.txt when
 * /home is unavailable or not writable. Uses proper VFS read/write/create
 * calls so FAT-backed /home and NovaFS-backed /nova both work safely. */
#define NOTES_TEXT_MAX  2048

typedef struct {
    wg_widget_t root;
    wg_button_t btn_save;
    wg_button_t btn_clear;
    wg_button_t btn_reload;

    char path[64];
    char text[NOTES_TEXT_MAX];
    int  len;
    int  cursor;
    bool dirty;
    char status[96];
} notes_state_t;

static void notes_pick_path(notes_state_t *st) {
    if (vfs_resolve_path("/home"))
        ui_strcpy(st->path, sizeof(st->path), "/home/notes.txt");
    else if (vfs_resolve_path("/nova"))
        ui_strcpy(st->path, sizeof(st->path), "/nova/notes.txt");
    else
        ui_strcpy(st->path, sizeof(st->path), "/notes.txt");
}

static bool notes_write_file(const char *path, const char *data, int len) {
    vfs_node_t *f = vfs_resolve_path(path);
    if (!f || !(f->flags & VFS_FILE)) {
        char dirpath[64];
        const char *slash = strrchr(path, '/');
        const char *name = slash ? (slash + 1) : path;
        if (!slash || slash == path) {
            dirpath[0] = '/'; dirpath[1] = '\0';
        } else {
            size_t dl = (size_t)(slash - path);
            if (dl >= sizeof(dirpath)) dl = sizeof(dirpath) - 1;
            memcpy(dirpath, path, dl);
            dirpath[dl] = '\0';
        }
        vfs_node_t *dir = vfs_resolve_path(dirpath);
        if (!dir || !(dir->flags & VFS_DIRECTORY)) return false;
        if (dir->create) {
            if (dir->create(dir, name, 0644) == 0 && dir->finddir)
                f = dir->finddir(dir, name);
        } else {
            f = ramfs_create_file(dir, name);
        }
        if (!f) return false;
    }
    if (vfs_write(f, 0, (uint32_t)len, (const uint8_t *)data) != len)
        return false;
    extern int bcache_sync(void *dev);
    bcache_sync(NULL);
    return true;
}

static void notes_load(notes_state_t *st) {
    st->len = 0;
    st->cursor = 0;
    st->text[0] = '\0';
    st->dirty = false;

    const char *candidates[2] = { "/home/notes.txt", "/nova/notes.txt" };
    vfs_node_t *f = NULL;
    for (int i = 0; i < 2; i++) {
        vfs_node_t *cand = vfs_resolve_path(candidates[i]);
        if (cand && (cand->flags & VFS_FILE)) {
            f = cand;
            ui_strcpy(st->path, sizeof(st->path), candidates[i]);
            break;
        }
    }
    if (!f) {
        notes_pick_path(st);
        snprintf(st->status, sizeof(st->status), "Ready (%s)", st->path);
        return;
    }

    uint32_t want = f->length;
    if (want > NOTES_TEXT_MAX - 1) want = NOTES_TEXT_MAX - 1;
    if (want > 0) {
        int got = vfs_read(f, 0, want, st->text);
        if (got > 0) {
            st->len = got;
            st->text[got] = '\0';
            st->cursor = got;
        }
    }
    snprintf(st->status, sizeof(st->status), "Loaded %s", st->path);
}

static void notes_save(notes_state_t *st) {
    if (notes_write_file("/home/notes.txt", st->text, st->len)) {
        ui_strcpy(st->path, sizeof(st->path), "/home/notes.txt");
    } else if (notes_write_file("/nova/notes.txt", st->text, st->len)) {
        ui_strcpy(st->path, sizeof(st->path), "/nova/notes.txt");
    } else {
        ui_strcpy(st->status, sizeof(st->status), "Save failed (/home and /nova)");
        sound_play_click();
        return;
    }
    st->dirty = false;
    snprintf(st->status, sizeof(st->status), "Saved %s", st->path);
    sound_play_chime();
}

static void notes_clear_click(wg_widget_t *w, void *user) {
    (void)w;
    notes_state_t *st = (notes_state_t *)user;
    st->len = 0;
    st->cursor = 0;
    st->text[0] = '\0';
    st->dirty = true;
    ui_strcpy(st->status, sizeof(st->status), "Cleared (unsaved)");
    sound_play_click();
}

static void notes_save_click(wg_widget_t *w, void *user) {
    (void)w;
    notes_save((notes_state_t *)user);
}

static void notes_reload_click(wg_widget_t *w, void *user) {
    (void)w;
    notes_load((notes_state_t *)user);
    sound_play_click();
}

static rect_t notes_area_rect(const rect_t *c) {
    return rect_make(c->x + 12, c->y + 42, c->w - 24, c->h - 42 - 30);
}

static void notes_layout(notes_state_t *st, const rect_t *c) {
    int ox = c->x, oy = c->y;
    st->root.r = rect_make(ox, oy, c->w, c->h);
    st->btn_save.w.r   = rect_make(ox + 12,  oy + 8, 68, 26);
    st->btn_reload.w.r = rect_make(ox + 88,  oy + 8, 68, 26);
    st->btn_clear.w.r  = rect_make(ox + 164, oy + 8, 68, 26);
}

static void notes_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    notes_state_t *st = (notes_state_t *)w->user;
    surface_fill_rect(s, c, TH_BG_DEEP);
    notes_layout(st, c);

    /* Subtle toolbar band */
    surface_fill_rect(s, &(rect_t){ c->x, c->y, c->w, 40 }, TH_SURFACE_ALT);
    surface_fill_rect(s, &(rect_t){ c->x, c->y + 39, c->w, 1 }, TH_BORDER);

    /* Saved (green dot) / Modified (amber dot) pill in header */
    const char *badge = st->dirty ? "Modified" : "Saved";
    color_t bcol = st->dirty ? ui_theme.warning : ui_theme.success;
    int bw = text_width(font_bold(), badge) + 26;
    rect_t pill = { c->x + c->w - 12 - bw, c->y + 10, bw, 20 };
    surface_rounded_fill(s, &pill, 10, ui_mix(TH_SURFACE, bcol, 22));
    surface_rounded_outline(s, &pill, 10, ui_mix(TH_BORDER, bcol, 55), 1);
    ui_fill_dot(s, pill.x + 10, pill.y + 10, 3, bcol);
    text_draw(s, font_bold(), pill.x + 18, pill.y + 3, badge, bcol);

    /* Paper-like editing area with comfortable padding and subtle margin rule */
    rect_t area = notes_area_rect(c);
    surface_rounded_fill(s, &area, RADIUS_CARD, TH_SURFACE);
    surface_rounded_outline(s, &area, RADIUS_CARD, TH_BORDER, 1);
    /* Subtle vertical margin rule */
    surface_fill_rect(s, &(rect_t){ area.x + 14, area.y + 10, 1, area.h - 20 },
                      ui_mix(TH_BORDER, TH_SURFACE, 50));

    int line_h = 19;
    int pad_x = 24;
    int cx = area.x + pad_x;
    int cy = area.y + 14;
    int caret_x = cx, caret_y = cy;
    int lines = 1;
    for (int i = 0; i <= st->len; i++) {
        if (i == st->cursor) {
            caret_x = cx;
            caret_y = cy;
        }
        if (i == st->len) break;

        char ch = st->text[i];
        if (ch == '\n') {
            lines++;
            cx = area.x + pad_x;
            cy += line_h;
            if (cy > area.y + area.h - line_h - 6) break;
            continue;
        }
        if (cx <= area.x + area.w - 18) {
            char one[2] = { ch, 0 };
            text_draw(s, font_mono(), cx, cy, one, TH_TEXT_PRIMARY);
            cx += 8;
        }
    }

    if ((timer_get_ms() / 500) % 2 == 0) {
        rect_t caret = { caret_x, caret_y + 1, 2, 14 };
        surface_fill_rect(s, &caret, TH_ACCENT_PRIMARY);
    }

    wg_paint(&st->root, s);

    /* Footer with character count, path, and status */
    rect_t bar = { c->x, c->y + c->h - 28, c->w, 28 };
    surface_fill_rect(s, &bar, TH_SURFACE_ALT);
    surface_fill_rect(s, &(rect_t){ c->x, c->y + c->h - 28, c->w, 1 }, TH_BORDER);

    char meta[112];
    snprintf(meta, sizeof(meta), "%d chars  |  %d lines  |  %s", st->len, lines, st->path);
    text_draw_fit(s, font_mono(), bar.x + 12, bar.y + 8, meta, bar.w - 160, TH_TEXT_SECONDARY);
    int sx = bar.x + bar.w - 12 - text_width(font_ui(), st->status);
    int min_sx = bar.x + 20 + text_width(font_mono(), meta);
    if (sx >= min_sx)
        text_draw(s, font_ui(), sx, bar.y + 8, st->status, bcol);
}

static bool notes_event(wm_window_t *w, const gui_event_t *e) {
    notes_state_t *st = (notes_state_t *)w->user;
    if (!st) return false;
    rect_t c;
    wm_client_screen_rect(w, &c);

    /* Widget rects live in window-surface space, the client origin of which is
     * the border plus the title bar. */
    gui_event_t sev = *e;
    sev.x = e->x - c.x + WM_BORDER_W;
    sev.y = e->y - c.y + WM_BORDER_W + WM_TITLEBAR_H;
    if (wg_event(&st->root, &sev)) {
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_KEY_DOWN) {
        if (e->keycode == GUIKEY_ESCAPE) {
            wm_close(w);
            return true;
        }
        if (e->modifiers & KMOD_CTRL) {
            if (e->keycode == KEY_S) {
                notes_save(st);
                wm_invalidate(w);
                return true;
            }
            return false;
        }
        if (e->keycode == GUIKEY_BACKSPACE) {
            if (st->cursor > 0) {
                for (int i = st->cursor - 1; i < st->len; i++)
                    st->text[i] = st->text[i + 1];
                st->cursor--;
                st->len--;
                st->dirty = true;
                sound_play_click();
                wm_invalidate(w);
            }
            return true;
        }
        if (e->keycode == GUIKEY_ENTER) {
            if (st->len < NOTES_TEXT_MAX - 2) {
                for (int i = st->len; i >= st->cursor; i--)
                    st->text[i + 1] = st->text[i];
                st->text[st->cursor++] = '\n';
                st->len++;
                st->dirty = true;
                sound_play_click();
                wm_invalidate(w);
            }
            return true;
        }
        if (e->keycode == GUIKEY_LEFT) {
            if (st->cursor > 0) {
                st->cursor--;
                wm_invalidate(w);
            }
            return true;
        }
        if (e->keycode == GUIKEY_RIGHT) {
            if (st->cursor < st->len) {
                st->cursor++;
                wm_invalidate(w);
            }
            return true;
        }
        if (e->ascii >= 32 && e->ascii <= 126) {
            if (st->len < NOTES_TEXT_MAX - 2) {
                for (int i = st->len; i >= st->cursor; i--)
                    st->text[i + 1] = st->text[i];
                st->text[st->cursor++] = (char)e->ascii;
                st->len++;
                st->dirty = true;
                sound_play_click();
                wm_invalidate(w);
            }
            return true;
        }
    }

    return false;
}

static void notes_on_close(wm_window_t *w) {
    notes_state_t *st = (notes_state_t *)w->user;
    if (!st) return;
    kfree(st);
    w->user = NULL;
}

void app_open_notes(void) {
    wm_window_t *existing = wm_find("Notes");
    if (existing) {
        wm_focus(existing);
        return;
    }
    wm_window_t *w = wm_create("Notes", 200, 110, 560, 400);
    if (!w) return;
    notes_state_t *st = kmalloc(sizeof(notes_state_t));
    if (!st) return;
    memset(st, 0, sizeof(notes_state_t));

    wg_init(&st->root, rect_make(0, 0, 1, 1));
    wg_button_init(&st->btn_save, rect_make(0, 0, 68, 26), "Save", notes_save_click, st);
    wg_button_init(&st->btn_reload, rect_make(0, 0, 68, 26), "Reload", notes_reload_click, st);
    wg_button_init(&st->btn_clear, rect_make(0, 0, 68, 26), "Clear", notes_clear_click, st);
    wg_add(&st->root, &st->btn_save.w);
    wg_add(&st->root, &st->btn_reload.w);
    wg_add(&st->root, &st->btn_clear.w);

    notes_load(st);
    notes_layout(st, &w->client);

    w->user = st;
    w->paint = notes_paint;
    w->event = notes_event;
    w->on_close = notes_on_close;
}

/* ---- Disk Usage ----------------------------------------------------------- */

/* One bar per top-level directory. The ramfs nodes carry finddir but no
 * readdir, so a folder the VFS cannot iterate is left out of the bars and
 * counted in the status line instead of being reported as zero bytes. NovaFS
 * keeps "." and ".." as real directory entries, so the walk skips them
 * (following them would never terminate). */
#define DU_MAX_ROWS  12
#define DU_MAX_DEPTH  8

static const char *const du_roots[] = {
    "/nova",     /* NovaFS extent volume      */
    "/dev",      /* device files              */
    "/home",     /* notes                     */
    "/screens",  /* captures                  */
    "/bin",      /* user programs             */
    "/sbin",     /* system daemons            */
    "/etc",      /* configuration             */
    "/tmp",      /* scratch                   */
    "/var",      /* logs and spool            */
    "/usr",      /* shared data               */
};

typedef struct {
    uint64_t bytes;
    uint32_t files;
    uint32_t dirs;
} du_totals_t;

typedef struct {
    char     name[16];
    uint64_t bytes;
    uint32_t files;
    uint32_t dirs;
} du_row_t;

typedef struct {
    du_row_t rows[DU_MAX_ROWS];
    int      count;
    uint64_t total;
    uint32_t files;
    uint32_t dirs;
    int      hover;      /* 1 while the pointer is over Rescan */
    char     status[96];
} du_state_t;

static void du_walk(const char *path, du_totals_t *t, int depth) {
    if (depth > DU_MAX_DEPTH) return;
    vfs_node_t *node = vfs_resolve_path(path);
    if (!node || !node->readdir) return;

    for (uint32_t i = 0; ; i++) {
        vfs_node_t *child = node->readdir(node, i);
        if (!child) break;
        if (strcmp(child->name, ".") == 0 || strcmp(child->name, "..") == 0) continue;

        char child_path[192];
        path_join(child_path, sizeof(child_path), path, child->name);
        if (child->flags & VFS_DIRECTORY) {
            t->dirs++;
            du_walk(child_path, t, depth + 1);
        } else {
            t->files++;
            t->bytes += child->length;
        }
    }
}

static void du_format(uint64_t bytes, char *out, int cap) {
    if (bytes >= 1024ULL * 1024ULL) {
        snprintf(out, cap, "%llu.%llu MB", (unsigned long long)(bytes / (1024ULL * 1024ULL)),
                 (unsigned long long)((bytes % (1024ULL * 1024ULL)) / 104858ULL));
    } else if (bytes >= 1024ULL) {
        snprintf(out, cap, "%llu KB", (unsigned long long)(bytes / 1024ULL));
    } else {
        snprintf(out, cap, "%llu B", (unsigned long long)bytes);
    }
}

static void du_scan(du_state_t *st) {
    memset(st->rows, 0, sizeof(st->rows));
    st->count = 0;
    st->total = 0;
    st->files = 0;
    st->dirs = 0;
    int skipped = 0;

    for (size_t i = 0; i < ARRAY_SIZE(du_roots); i++) {
        vfs_node_t *node = vfs_resolve_path(du_roots[i]);
        if (!node || !(node->flags & VFS_DIRECTORY)) continue;
        if (!node->readdir) {
            skipped++;
            continue;
        }
        if (st->count >= DU_MAX_ROWS) break;

        du_totals_t t;
        memset(&t, 0, sizeof(t));
        du_walk(du_roots[i], &t, 0);

        du_row_t *row = &st->rows[st->count++];
        const char *base = strrchr(du_roots[i], '/');
        base = base ? base + 1 : du_roots[i];
        ui_strcpy(row->name, sizeof(row->name), base);
        row->bytes = t.bytes;
        row->files = t.files;
        row->dirs = t.dirs;

        st->total += t.bytes;
        st->files += t.files;
        st->dirs += t.dirs;
    }

    /* Largest consumer first, so the bars read as a ranking. */
    for (int i = 1; i < st->count; i++) {
        du_row_t key = st->rows[i];
        int j = i - 1;
        while (j >= 0 && st->rows[j].bytes < key.bytes) {
            st->rows[j + 1] = st->rows[j];
            j--;
        }
        st->rows[j + 1] = key;
    }

    if (skipped > 0) {
        snprintf(st->status, sizeof(st->status), "%d folder(s) not indexed by the VFS", skipped);
    } else {
        snprintf(st->status, sizeof(st->status), "Scanned %d location(s)", st->count);
    }
}

static rect_t du_button_rect(const rect_t *c) {
    rect_t r = { c->x + c->w - 12 - 76, c->y + 10 + 28, 76, 26 };
    return r;
}

static void du_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    du_state_t *st = (du_state_t *)w->user;
    surface_fill_rect(s, c, TH_BG_LOW);

    rect_t card = { c->x + 12, c->y + 8, c->w - 24, c->h - 16 };
    panel(s, &card, "Disk usage");

    rect_t btn = du_button_rect(c);
    ui_surface_button(s, &btn, "Rescan", font_ui(), st->hover == 1, false, TH_TEXT_PRIMARY);

    char total[64], items[64];
    du_format(st->total, total, sizeof(total));
    snprintf(items, sizeof(items), "%u files, %u folders", st->files, st->dirs);
    text_draw(s, font_bold(), card.x + 12, card.y + 30, total, TH_TEXT_PRIMARY);
    text_draw(s, font_ui(), card.x + 12, card.y + 52, items, TH_TEXT_SECONDARY);

    int bar_x = card.x + 12;
    int bar_w = card.w - 24;
    int y = card.y + 78;

    /* Real block devices from storage_get_devices() */
    storage_device_info_t devs[4];
    int ndevs = storage_get_devices(devs, 4);
    if (ndevs > 0) {
        text_draw(s, font_bold(), card.x + 12, y, "Block Devices", TH_ACCENT_PRIMARY);
        y += 20;
        for (int i = 0; i < ndevs; i++) {
            uint64_t tmb = devs[i].total_bytes / (1024ULL * 1024ULL);
            uint64_t fmb = devs[i].free_bytes / (1024ULL * 1024ULL);
            uint64_t umb = (tmb > fmb) ? (tmb - fmb) : 0;
            text_draw(s, font_mono(), card.x + 12, y + 1, devs[i].device_name, TH_TEXT_PRIMARY);
            int px = card.x + 82;
            px += ui_draw_pill(s, px, y, 16,
                               devs[i].mount_point[0] ? devs[i].mount_point : "-",
                               ui_mix(TH_SURFACE_ALT, TH_ACCENT_PRIMARY, 22), TH_ACCENT_PRIMARY) + 6;
            ui_draw_pill(s, px, y, 16,
                         devs[i].fs_type[0] ? devs[i].fs_type : "raw",
                         TH_SURFACE_ALT, TH_TEXT_SECONDARY);
            char mstr[32];
            snprintf(mstr, sizeof(mstr), "%llu/%llu MiB",
                     (unsigned long long)umb, (unsigned long long)tmb);
            text_draw(s, font_mono(), card.x + card.w - 12 - text_width(font_mono(), mstr),
                      y + 1, mstr, TH_TEXT_SECONDARY);
            y += 19;
            if (tmb > 0) {
                gui_usage_bar(s, bar_x, y, bar_w, 9, umb, tmb, TH_TERM_OK);
                y += 17;
            }
        }
        y += 6;
    }

    int row_h = 40;

    /* Keep the bars inside the card whatever the window size. */
    int shown = st->count;
    if (shown > (card.y + card.h - 12 - y) / row_h) {
        shown = (card.y + card.h - 12 - y) / row_h;
    }

    for (int i = 0; i < shown; i++) {
        du_row_t *row = &st->rows[i];
        char label[32], size[32];
        snprintf(label, sizeof(label), "/%s", row->name);
        du_format(row->bytes, size, sizeof(size));

        text_draw(s, font_ui(), card.x + 12, y, label, TH_TEXT_PRIMARY);
        int sw = text_width(font_mono(), size);
        text_draw(s, font_mono(), card.x + card.w - 12 - sw, y, size, TH_TEXT_SECONDARY);

        rect_t track = { bar_x, y + 18, bar_w, 14 };
        surface_rounded_fill(s, &track, 4, TH_SURFACE_ALT);
        surface_rounded_outline(s, &track, 4, TH_BORDER, 1);
        if (row->bytes > 0 && st->total > 0) {
            rect_t fill = { track.x + 1, track.y + 1, 1, track.h - 2 };
            fill.w = (int)((row->bytes * (uint64_t)(track.w - 2)) / st->total);
            if (fill.w < 3) fill.w = 3;
            surface_rounded_fill(s, &fill, 4, TH_ACCENT_PRIMARY);
        }
        y += row_h;
    }

    if (shown < st->count) {
        char more[48];
        snprintf(more, sizeof(more), "... and %d more location(s)", st->count - shown);
        text_draw(s, font_ui(), card.x + 12, y + 4, more, TH_TEXT_MUTED);
        y += 20;
    }

    text_draw(s, font_ui(), card.x + 12, y + 4, st->status, TH_TEXT_SECONDARY);
}

static bool du_event(wm_window_t *w, const gui_event_t *e) {
    du_state_t *st = (du_state_t *)w->user;
    rect_t c;
    wm_client_screen_rect(w, &c);
    rect_t btn = du_button_rect(&c);

    if (e->type == EV_MOUSE_MOVE) {
        int hover = rect_contains_point(&btn, e->x, e->y) ? 1 : 0;
        if (hover != st->hover) {
            st->hover = hover;
            wm_invalidate(w);
        }
        return false;
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0 &&
        rect_contains_point(&btn, e->x, e->y)) {
        du_scan(st);
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_ESCAPE) {
        wm_close(w);
        return true;
    }
    return false;
}

static void du_on_close(wm_window_t *w) {
    du_state_t *st = (du_state_t *)w->user;
    if (!st) return;
    kfree(st);
    w->user = NULL;
}

void app_open_diskusage(void) {
    wm_window_t *existing = wm_find("Disk Usage");
    if (existing) {
        wm_focus(existing);
        return;
    }
    wm_window_t *w = wm_create("Disk Usage", 210, 100, 440, 480);
    if (!w) return;
    du_state_t *st = kmalloc(sizeof(du_state_t));
    if (!st) return;
    memset(st, 0, sizeof(du_state_t));
    du_scan(st);
    w->user = st;
    w->paint = du_paint;
    w->event = du_event;
    w->on_close = du_on_close;
}

/* ---- Package Manager ----------------------------------------------------- */

/* The package database in kernel/pkg.c is a fixed repository table that the
 * app can enumerate: pkg_count()/pkg_get() hand back every entry with its
 * status, so the installed set is simply the PKG_STATUS_INSTALLED rows.
 * Installs reuse the paths the Files app already drives: pkg_install_deb_file
 * for a .deb on the VFS and pkg_install for a bare repository name.
 *
 * The window is a singleton (wm_find guard) and its state is static: the
 * title-bar X and Alt+F4 call wm_destroy() directly, which runs no on_close
 * hook, so a per-open allocation could not be released on those paths. The
 * About app keeps static state for the same reason. */
#include "../kernel/pkg.h"

#define PKG_UI_MAX  PKG_MAX_COUNT   /* repository table size */
#define PKG_ROW_H   40

typedef struct {
    wg_widget_t    root;
    wg_textfield_t field;
    wg_textfield_t filter_field;
    wg_button_t    btn_install;
    wg_button_t    btn_refresh;
    wg_row_t       rows[PKG_UI_MAX];
    wg_button_t    btn_remove[PKG_UI_MAX];

    char  names[PKG_UI_MAX][PKG_NAME_MAX];
    char  versions[PKG_UI_MAX][PKG_VER_MAX];
    char  archs[PKG_UI_MAX][16];
    char  descs[PKG_UI_MAX][96];
    char  row_desc[PKG_UI_MAX][40];
    int   count;
    int   filtered[PKG_UI_MAX];
    int   filter_count;
    int   shown;        /* rows that fit in the current window */
    int   sel;
    char  status[128];
} pkg_state_t;

static pkg_state_t pkg_st;

static void pkg_copy_line_val(const char *src, char *dst, int cap) {
    int i = 0;
    while (src[i] && src[i] != '\n' && src[i] != '\r' && i < cap - 1) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void pkg_flush_entry(pkg_state_t *st, const char *name, const char *ver,
                            const char *arch, const char *desc, bool installed) {
    if (!installed || !name[0] || st->count >= PKG_UI_MAX) return;
    int slot = st->count++;
    ui_strcpy(st->names[slot], sizeof(st->names[slot]), name);
    ui_strcpy(st->versions[slot], sizeof(st->versions[slot]), ver[0] ? ver : "?");
    ui_strcpy(st->archs[slot], sizeof(st->archs[slot]), arch[0] ? arch : "amd64");
    ui_strcpy(st->descs[slot], sizeof(st->descs[slot]), desc);
    snprintf(st->row_desc[slot], sizeof(st->row_desc[slot]), "%s (%s)",
             st->versions[slot], st->archs[slot]);
    st->rows[slot].title = st->names[slot];
    st->rows[slot].desc  = st->row_desc[slot];
}

static void pkg_apply_filter(pkg_state_t *st);

/* Parse live entries from /var/lib/dpkg/status (matching dpkg -l). */
static void pkg_refresh(pkg_state_t *st) {
    st->count = 0;
    vfs_node_t *node = vfs_resolve_path("/var/lib/dpkg/status");
    if (node && node->read && node->length > 0) {
        uint32_t sz = node->length;
        if (sz > 65536u) sz = 65536u;
        char *buf = (char *)kmalloc((size_t)sz + 1);
        if (buf) {
            int got = vfs_read(node, 0, sz, buf);
            if (got > 0) {
                buf[got] = '\0';
                char name[PKG_NAME_MAX] = "", ver[PKG_VER_MAX] = "";
                char arch[16] = "", desc[96] = "";
                bool installed = false;
                char *p = buf;
                while (*p) {
                    char *nl = p;
                    while (*nl && *nl != '\n') nl++;
                    if (p == nl || (*p == '\r' && p + 1 == nl)) {
                        pkg_flush_entry(st, name, ver, arch, desc, installed);
                        name[0] = ver[0] = arch[0] = desc[0] = '\0';
                        installed = false;
                    } else if (strncmp(p, "Package: ", 9) == 0) {
                        pkg_flush_entry(st, name, ver, arch, desc, installed);
                        ver[0] = arch[0] = desc[0] = '\0';
                        installed = false;
                        pkg_copy_line_val(p + 9, name, sizeof(name));
                    } else if (strncmp(p, "Version: ", 9) == 0) {
                        pkg_copy_line_val(p + 9, ver, sizeof(ver));
                    } else if (strncmp(p, "Architecture: ", 14) == 0) {
                        pkg_copy_line_val(p + 14, arch, sizeof(arch));
                    } else if (strncmp(p, "Status: ", 8) == 0) {
                        char sval[64];
                        pkg_copy_line_val(p + 8, sval, sizeof(sval));
                        installed = (strstr(sval, "install ok installed") != NULL);
                    } else if (strncmp(p, "Description: ", 13) == 0) {
                        pkg_copy_line_val(p + 13, desc, sizeof(desc));
                    }
                    p = (*nl == '\n') ? (nl + 1) : nl;
                }
                pkg_flush_entry(st, name, ver, arch, desc, installed);
            }
            kfree(buf);
        }
    }
    for (int i = st->count; i < PKG_UI_MAX; i++) {
        st->rows[i].title = "";
        st->rows[i].desc = "";
    }
    if (st->sel >= st->count) st->sel = st->count - 1;
    pkg_apply_filter(st);
}

/* "/var/cache/apt/archives/htop_3.2.2-1_amd64.deb" -> "htop": basename with
 * the version and ".deb" suffix stripped, matching how pkg_install_deb_file
 * derives the package name from the same file name. */
static void pkg_deb_name(const char *path, char *out, int cap) {
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    int n = 0;
    while (base[n] && n < cap - 1 && base[n] != '_') {
        out[n] = base[n];
        n++;
    }
    out[n] = '\0';
    char *dot = strstr(out, ".deb");
    if (dot) *dot = '\0';
}

static bool pkg_icontains(const char *hay, const char *needle) {
    if (!needle || !needle[0]) return true;
    if (!hay) return false;
    for (int i = 0; hay[i]; i++) {
        int j = 0;
        while (needle[j] && hay[i + j]) {
            char a = hay[i + j], b = needle[j];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b) break;
            j++;
        }
        if (!needle[j]) return true;
    }
    return false;
}

static void pkg_apply_filter(pkg_state_t *st) {
    const char *q = wg_textfield_text(&st->filter_field);
    st->filter_count = 0;
    for (int i = 0; i < st->count && st->filter_count < PKG_UI_MAX; i++) {
        if (!q || !q[0] ||
            pkg_icontains(st->names[i], q) ||
            pkg_icontains(st->versions[i], q) ||
            pkg_icontains(st->descs[i], q)) {
            st->filtered[st->filter_count++] = i;
        }
    }
    if (st->sel >= st->filter_count) st->sel = st->filter_count - 1;
}

static void pkg_filter_changed(wg_widget_t *w, void *user) {
    (void)w;
    pkg_state_t *st = (pkg_state_t *)user;
    if (st) pkg_apply_filter(st);
}

static void pkg_path_changed(wg_widget_t *w, void *user) {
    (void)w;
    (void)user;
}

static void pkg_row_click(wg_widget_t *w, void *user) {
    wg_row_t *row = (wg_row_t *)w;
    pkg_state_t *st = (pkg_state_t *)user;
    st->sel = row->tag;
    if (st->sel >= 0 && st->sel < st->filter_count) {
        int idx = st->filtered[st->sel];
        snprintf(st->status, sizeof(st->status), "%s %s (%s) - %s",
                 st->names[idx], st->versions[idx],
                 st->archs[idx], st->descs[idx]);
    }
}

static void pkg_refresh_click(wg_widget_t *w, void *user) {
    (void)w;
    pkg_state_t *st = (pkg_state_t *)user;
    pkg_refresh(st);
    snprintf(st->status, sizeof(st->status), "Refreshed: %d package(s) installed", st->count);
    sound_play_click();
}

static void pkg_install_click(wg_widget_t *w, void *user) {
    (void)w;
    pkg_state_t *st = (pkg_state_t *)user;
    const char *p = wg_textfield_text(&st->field);
    if (!p || !p[0]) {
        ui_strcpy(st->status, sizeof(st->status),
                  "Enter path to a local .deb file");
        sound_play_click();
        return;
    }

    char name[WG_TEXT_MAX];
    pkg_deb_name(p, name, sizeof(name));
    if (p[0] != '/' || !files_has_ext(p, ".deb") || !name[0]) {
        ui_strcpy(st->status, sizeof(st->status),
                  "Use full .deb path (e.g. /nova/pkg.deb)");
        sound_play_click();
        return;
    }

    int rc = pkg_install_deb_file(p);
    if (rc == 0) {
        snprintf(st->status, sizeof(st->status), "Installed %s from %s", name, p);
        sound_play_chime();
    } else {
        snprintf(st->status, sizeof(st->status), "Install failed (%d): %s", rc, p);
        sound_play_click();
    }
    pkg_refresh(st);
}

/* One Remove button per row: the clicked widget identifies its row, since
 * wg_button_t carries no tag of its own. */
static void pkg_remove_click(wg_widget_t *w, void *user) {
    pkg_state_t *st = (pkg_state_t *)user;
    int idx = -1;
    for (int i = 0; i < PKG_UI_MAX; i++) {
        if (&st->btn_remove[i].w == w) {
            idx = i;
            break;
        }
    }
    if (idx < 0 || idx >= st->filter_count) return;
    int real_idx = st->filtered[idx];

    char name[PKG_NAME_MAX];
    ui_strcpy(name, sizeof(name), st->names[real_idx]);
    if (pkg_remove(name) == 0) {
        snprintf(st->status, sizeof(st->status), "Removed %s", name);
    } else {
        snprintf(st->status, sizeof(st->status), "Cannot remove %s", name);
    }
    pkg_refresh(st);
    sound_play_click();
}

static rect_t pkg_card_rect(const rect_t *c) {
    rect_t r = { c->x + 12, c->y + 82, c->w - 24, c->h - 82 - 30 };
    return r;
}

static void pkg_layout(pkg_state_t *st, const rect_t *c) {
    int ox = c->x, oy = c->y;
    st->root.r = rect_make(ox, oy, c->w, c->h);
    /* Row 1: Install .deb path + Install + Refresh */
    st->field.w.r = rect_make(ox + 60, oy + 8, c->w - 60 - 178, 26);
    st->btn_install.w.r = rect_make(ox + c->w - 12 - 154, oy + 8, 78, 26);
    st->btn_refresh.w.r = rect_make(ox + c->w - 12 - 70,  oy + 8, 70, 26);
    /* Row 2: Live search/filter bar */
    st->filter_field.w.r = rect_make(ox + 60, oy + 42, c->w - 72, 26);

    rect_t card = pkg_card_rect(c);
    int row_w = card.w - 20 - 70;
    if (row_w < 40) row_w = 40;
    int fit = (card.h - 46 - 8) / PKG_ROW_H;
    if (fit < 0) fit = 0;
    if (fit > PKG_UI_MAX) fit = PKG_UI_MAX;
    st->shown = (st->filter_count < fit) ? st->filter_count : fit;

    int ly = card.y + 46;
    for (int i = 0; i < PKG_UI_MAX; i++) {
        bool vis = (i < st->shown);
        st->rows[i].w.visible = vis;
        st->btn_remove[i].w.visible = vis;
        if (vis) {
            int ri = st->filtered[i];
            st->rows[i].title = st->names[ri];
            st->rows[i].desc  = st->row_desc[ri];
        }
        st->rows[i].w.r = rect_make(card.x + 10, ly, row_w, 36);
        st->btn_remove[i].w.r = rect_make(card.x + card.w - 10 - 62, ly + 6, 62, 24);
        ly += PKG_ROW_H;
    }
}

static void pkg_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    pkg_state_t *st = (pkg_state_t *)w->user;
    surface_fill_rect(s, c, TH_BG_DEEP);
    pkg_layout(st, c);

    /* Toolbar labels */
    text_draw(s, font_ui(), c->x + 12, c->y + 14, "Install", TH_TEXT_SECONDARY);
    text_draw(s, font_ui(), c->x + 12, c->y + 48, "Filter", TH_TEXT_SECONDARY);

    rect_t card = pkg_card_rect(c);
    surface_rounded_fill(s, &card, 8, TH_SURFACE);
    surface_rounded_outline(s, &card, 8, TH_BORDER, 1);

    /* Card header bar with Installed + Status badges */
    text_draw(s, font_bold(), card.x + 12, card.y + 8, "Packages", TH_TEXT_PRIMARY);
    char inst_b[32];
    snprintf(inst_b, sizeof(inst_b), "%d installed", st->count);
    int bx = card.x + 88;
    bx += ui_draw_pill(s, bx, card.y + 6, 17, inst_b,
                       TH_SURFACE_ALT, TH_TEXT_SECONDARY) + 6;
    if (wg_textfield_text(&st->filter_field)[0]) {
        char f_b[32];
        snprintf(f_b, sizeof(f_b), "%d shown", st->filter_count);
        ui_draw_pill(s, bx, card.y + 6, 17, f_b, TH_SURFACE_ALT, TH_TEXT_SECONDARY);
    }
    const char *src_b = "dpkg";
    int sbw = text_width(font_bold(), src_b) + 14;
    ui_draw_pill(s, card.x + card.w - 12 - sbw, card.y + 6, 17, src_b,
                 ui_mix(TH_SURFACE_ALT, ui_theme.success, 18), ui_theme.success);

    /* Column header strip */
    rect_t chdr = { card.x + 1, card.y + 27, card.w - 2, 17 };
    surface_fill_rect(s, &chdr, TH_SURFACE_ALT);
    surface_fill_rect(s, &(rect_t){ card.x + 1, card.y + 44, card.w - 2, 1 }, TH_BORDER);
    text_draw(s, font_bold(), card.x + 16, card.y + 29, "Package / Version", TH_TEXT_MUTED);
    text_draw(s, font_bold(), card.x + card.w - 64, card.y + 29, "Action", TH_TEXT_MUTED);

    if (st->count == 0) {
        int cx = card.x + card.w / 2;
        int cy = card.y + 62;
        rect_t ebox = { card.x + 28, cy, card.w - 56, 128 };
        surface_rounded_fill(s, &ebox, 8, TH_SURFACE_ALT);
        surface_rounded_outline(s, &ebox, 8, TH_BORDER, 1);

        ui_draw_pkg_icon(s, cx - 18, cy + 16, 36, TH_ACCENT_PRIMARY);
        const char *m1 = "No packages installed - run dpkg -i <file.deb>";
        int m1w = text_width(font_bold(), m1);
        text_draw(s, font_bold(), cx - m1w / 2, cy + 62, m1, TH_TEXT_PRIMARY);
        const char *m2 = "Or enter a local .deb path above and click Install.";
        int m2w = text_width(font_ui(), m2);
        text_draw(s, font_ui(), cx - m2w / 2, cy + 82, m2, TH_TEXT_SECONDARY);
        const char *m3 = "Source: /var/lib/dpkg/status";
        int m3w = text_width(font_mono(), m3);
        text_draw(s, font_mono(), cx - m3w / 2, cy + 102, m3, TH_TEXT_MUTED);
    } else if (st->filter_count == 0) {
        int cx = card.x + card.w / 2;
        const char *m = "No packages match your filter";
        text_draw(s, font_bold(), cx - text_width(font_bold(), m) / 2,
                  card.y + 72, m, TH_TEXT_SECONDARY);
    }

    wg_paint(&st->root, s);

    if (st->sel >= 0 && st->sel < st->shown) {
        rect_t sel = st->rows[st->sel].w.r;
        surface_rounded_outline(s, &sel, RADIUS_CARD, TH_ACCENT_PRIMARY, 1);
    }

    int bottom = card.y + 46 + st->shown * PKG_ROW_H;
    if (st->filter_count > st->shown) {
        char more[56];
        snprintf(more, sizeof(more), "... and %d more (enlarge the window)",
                 st->filter_count - st->shown);
        text_draw(s, font_ui(), card.x + 12, bottom + 4, more, TH_TEXT_MUTED);
    }

    rect_t bar = { c->x, c->y + c->h - 28, c->w, 28 };
    surface_fill_rect(s, &bar, TH_SURFACE_ALT);
    surface_fill_rect(s, &(rect_t){ c->x, c->y + c->h - 28, c->w, 1 }, TH_BORDER);
    text_draw_fit(s, font_ui(), bar.x + 12, bar.y + 8, st->status, bar.w - 24, TH_ACCENT_PRIMARY);
}

static bool pkg_event(wm_window_t *w, const gui_event_t *e) {
    pkg_state_t *st = (pkg_state_t *)w->user;
    if (!st) return false;
    rect_t c;
    wm_client_screen_rect(w, &c);

    /* Widget rects live in window-surface space. */
    gui_event_t sev = *e;
    sev.x = e->x - c.x + WM_BORDER_W;
    sev.y = e->y - c.y + WM_BORDER_W + WM_TITLEBAR_H;
    if (wg_event(&st->root, &sev)) {
        wm_invalidate(w);
        return true;
    }

    /* Enter in the path field installs, the same way the Install button does. */
    if (e->type == EV_KEY_DOWN && st->field.w.focused &&
        (e->ascii == '\r' || e->keycode == GUIKEY_ENTER)) {
        pkg_install_click(NULL, st);
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_MOUSE_DOWN) {
        /* A click on bare background drops text field focus. */
        st->field.w.focused = false;
        st->filter_field.w.focused = false;
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_ESCAPE) {
        if (st->field.w.focused || st->filter_field.w.focused) {
            st->field.w.focused = false;
            st->filter_field.w.focused = false;
            wm_invalidate(w);
            return true;
        }
        wm_close(w);
        return true;
    }
    return false;
}

void app_open_packagemanager(void) {
    wm_window_t *existing = wm_find("Packages");
    if (existing) {
        wm_focus(existing);
        return;
    }
    wm_window_t *w = wm_create("Packages", 240, 120, 520, 440);
    if (!w) return;

    pkg_state_t *st = &pkg_st;
    memset(st, 0, sizeof(*st));
    st->sel = -1;
    ui_strcpy(st->status, sizeof(st->status),
              "Ready - select a package, or install from a path");

    wg_init(&st->root, rect_make(0, 0, 1, 1));
    wg_textfield_init(&st->field, rect_make(0, 0, 1, 1),
                      "/var/cache/apt/archives/htop_3.2.2-1_amd64.deb",
                      pkg_path_changed, st);
    wg_textfield_init(&st->filter_field, rect_make(0, 0, 1, 1),
                      "Search installed packages...",
                      pkg_filter_changed, st);
    wg_button_init(&st->btn_install, rect_make(0, 0, 78, 26), "Install",
                   pkg_install_click, st);
    wg_button_init(&st->btn_refresh, rect_make(0, 0, 70, 26), "Refresh",
                   pkg_refresh_click, st);
    wg_add(&st->root, &st->field.w);
    wg_add(&st->root, &st->filter_field.w);
    wg_add(&st->root, &st->btn_install.w);
    wg_add(&st->root, &st->btn_refresh.w);

    for (int i = 0; i < PKG_UI_MAX; i++) {
        wg_row_init(&st->rows[i], rect_make(0, 0, 1, 1), "", "", i, NULL, NULL,
                    pkg_row_click, st);
        wg_add(&st->root, &st->rows[i].w);
        wg_button_init(&st->btn_remove[i], rect_make(0, 0, 62, 24), "Remove",
                       pkg_remove_click, st);
        wg_add(&st->root, &st->btn_remove[i].w);
    }

    pkg_refresh(st);
    w->user = st;
    w->paint = pkg_paint;
    w->event = pkg_event;
}

/* ---- Image Viewer --------------------------------------------------------- */

/* Decoding is done by libnsbmp (BMP) and libnsgif (GIF), vendored under
 * netsurf-all-3.11/ and compiled in by the Makefile's IMGLIB_SRCS rule. The
 * decoder TU (imgcompat/src/imgviewer_decode.c) owns the lib headers, so this
 * file only sees a flat, integer-only entry point. */
#define IV_TEST_PATH  "/home/pics/test.bmp" /* pre-filled sample path         */

/* Decode the image at `path` into a freshly kmalloc'd 0xAARRGGBB buffer
 * (top-down rows; free it with kfree). `info` receives a short "BMP 800x600"
 * style summary. Returns 0 on success, or 1 unreadable, 2 unsupported format,
 * 3 decode failed, 4 out of memory. - DISABLED (NetSurf not built) */
int iv_decode_file(const char *path, uint32_t **pixels_out, int *w_out,
                   int *h_out, char *info, int info_cap) {
    (void)path; (void)pixels_out; (void)w_out; (void)h_out; (void)info; (void)info_cap;
    return 2; /* unsupported format */
}

typedef struct {
    uint32_t *pixels;
    int       w, h;
} iv_image_t;

typedef struct {
    wg_widget_t    root;
    wg_textfield_t path;
    wg_button_t    btn_open;
    wg_button_t    btn_mode;
    iv_image_t     img;
    bool           bilinear;   /* false = nearest neighbour when upscaling */
    char           mode_label[16];
    char           status[96];
    wm_window_t   *win;
} iv_state_t;

static void iv_image_free(iv_image_t *img) {
    if (img->pixels) kfree(img->pixels);
    img->pixels = NULL;
    img->w = img->h = 0;
}

/* Replace the decoded image with the file at the current path. The previous
 * bitmap is released first, so a failed load never leaks it. */
static bool iv_load(iv_state_t *st) {
    iv_image_free(&st->img);

    uint32_t *pixels = NULL;
    int w = 0, h = 0;
    char info[48];
    switch (iv_decode_file(wg_textfield_text(&st->path), &pixels, &w, &h,
                           info, (int)sizeof(info))) {
        case 0:
            st->img.pixels = pixels;
            st->img.w = w;
            st->img.h = h;
            snprintf(st->status, sizeof(st->status), "Decoded %s", info);
            return true;
        case 2:
            ui_strcpy(st->status, sizeof(st->status),
                      "Unsupported format (BMP/GIF only)");
            return false;
        case 4:
            ui_strcpy(st->status, sizeof(st->status), "Out of memory");
            return false;
        case 1:
            ui_strcpy(st->status, sizeof(st->status),
                      "Cannot read file (missing, empty or over 4 MiB)");
            return false;
        default:
            snprintf(st->status, sizeof(st->status), "Decode failed (%s)", info);
            return false;
    }
}

/* --- scaling --------------------------------------------------------------- */

/* Average every source pixel of the block a destination pixel covers (area
 * filter). Blocks are capped so a heavy downscale cannot stall the compositor. */
#define IV_BLOCK_MAX 64

static uint32_t iv_sample_area(const iv_image_t *img, int x, int y,
                               int dw, int dh) {
    int iw = img->w, ih = img->h;
    int x0 = (int)((uint64_t)x * (uint64_t)iw / (uint64_t)dw);
    int x1 = (int)((uint64_t)(x + 1) * (uint64_t)iw / (uint64_t)dw);
    int y0 = (int)((uint64_t)y * (uint64_t)ih / (uint64_t)dh);
    int y1 = (int)((uint64_t)(y + 1) * (uint64_t)ih / (uint64_t)dh);
    if (x1 <= x0) x1 = x0 + 1;
    if (y1 <= y0) y1 = y0 + 1;
    if (x1 > iw) x1 = iw;
    if (y1 > ih) y1 = ih;
    if (x1 - x0 > IV_BLOCK_MAX) x1 = x0 + IV_BLOCK_MAX;
    if (y1 - y0 > IV_BLOCK_MAX) y1 = y0 + IV_BLOCK_MAX;

    uint64_t r = 0, g = 0, b = 0, a = 0;
    uint32_t n = 0;
    for (int sy = y0; sy < y1; sy++) {
        const uint32_t *row = img->pixels + (size_t)sy * iw;
        for (int sx = x0; sx < x1; sx++) {
            uint32_t p = row[sx];
            a += (p >> 24) & 0xff;
            r += (p >> 16) & 0xff;
            g += (p >> 8) & 0xff;
            b += p & 0xff;
            n++;
        }
    }
    if (!n) return 0;
    return ((a / n) << 24) | (((r / n) & 0xff) << 16) |
           (((g / n) & 0xff) << 8) | ((b / n) & 0xff);
}

/* Bilinear sample of the 2x2 neighbourhood, 24.8 fixed-point source position. */
static uint32_t iv_sample_bilinear(const iv_image_t *img, int x, int y,
                                   int dw, int dh) {
    int iw = img->w, ih = img->h;
    int fx = (int)(((int64_t)x * iw << 8) / dw);
    int fy = (int)(((int64_t)y * ih << 8) / dh);
    int sx = fx >> 8, sy = fy >> 8;
    if (sx > iw - 2) sx = iw - 2;
    if (sy > ih - 2) sy = ih - 2;
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;
    int wx = fx & 0xff, wy = fy & 0xff;

    const uint32_t *row0 = img->pixels + (size_t)sy * iw;
    const uint32_t *row1 = row0 + iw;
    uint32_t p00 = row0[sx], p01 = row0[sx + 1];
    uint32_t p10 = row1[sx], p11 = row1[sx + 1];

    uint32_t out = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        uint32_t top = ((p00 >> shift) & 0xff) * (256 - wx) +
                       ((p01 >> shift) & 0xff) * wx;
        uint32_t bot = ((p10 >> shift) & 0xff) * (256 - wx) +
                       ((p11 >> shift) & 0xff) * wx;
        uint32_t v = (top * (256 - wy) + bot * wy) >> 16;
        out |= (v & 0xff) << shift;
    }
    return out;
}

/* Blit `img` into the destination rect (surface coordinates, already fitted).
 * Source pixels with alpha < 128 are skipped so transparent areas let the
 * panel behind the image show through. */
static void iv_blit(surface_t *s, const iv_image_t *img, const rect_t *d,
                    bool bilinear) {
    if (!img->pixels || img->w <= 0 || img->h <= 0) return;
    if (d->w <= 0 || d->h <= 0) return;
    bool shrink = (d->w < img->w) || (d->h < img->h);

    for (int y = 0; y < d->h; y++) {
        int py = d->y + y;
        if (py < 0 || py >= s->h) continue;
        uint32_t *dst = (uint32_t *)((uint8_t *)s->pixels + (size_t)py * s->pitch);
        for (int x = 0; x < d->w; x++) {
            int px = d->x + x;
            if (px < 0 || px >= s->w) continue;
            uint32_t c;
            if (shrink) {
                c = iv_sample_area(img, x, y, d->w, d->h);
            } else if (bilinear) {
                c = iv_sample_bilinear(img, x, y, d->w, d->h);
            } else {
                int sx = x * img->w / d->w;
                int sy = y * img->h / d->h;
                c = img->pixels[(size_t)sy * img->w + sx];
            }
            if ((c >> 24) < 128) continue;
            dst[px] = c & 0x00ffffffu;
        }
    }
}

/* Scale-to-fit rect, centered in `avail`, integer math only (20.12 fixed
 * point) so the viewer never pulls in floating point. */
static rect_t iv_fit(const iv_image_t *img, const rect_t *avail) {
    rect_t d = *avail;
    d.w = d.h = 0;
    if (!img->pixels || img->w <= 0 || img->h <= 0) return d;
    if (avail->w <= 0 || avail->h <= 0) return d;

    int32_t sw = (int32_t)(((int64_t)avail->w << 12) / img->w);
    int32_t sh = (int32_t)(((int64_t)avail->h << 12) / img->h);
    int32_t k = sw < sh ? sw : sh;
    d.w = (int)(((int64_t)img->w * k) >> 12);
    d.h = (int)(((int64_t)img->h * k) >> 12);
    if (d.w < 1) d.w = 1;
    if (d.h < 1) d.h = 1;
    if (d.w > avail->w) d.w = avail->w;
    if (d.h > avail->h) d.h = avail->h;
    d.x = avail->x + (avail->w - d.w) / 2;
    d.y = avail->y + (avail->h - d.h) / 2;
    return d;
}

/* --- layout / painting ----------------------------------------------------- */

static rect_t iv_image_rect(const rect_t *c) {
    return rect_make(c->x + 12, c->y + 78, c->w - 24, c->h - 78 - 30);
}

static void iv_layout(iv_state_t *st, const rect_t *c) {
    int ox = c->x, oy = c->y;
    st->root.r = rect_make(ox, oy, c->w, c->h);

    int fw = c->w - 12 - 48 - 12 - 64 - 12;
    if (fw < 40) fw = 40;
    st->path.w.r      = rect_make(ox + 48, oy + 10, fw, 26);
    st->btn_open.w.r  = rect_make(ox + 48 + fw + 12, oy + 10, 64, 26);
    st->btn_mode.w.r  = rect_make(ox + 48, oy + 44, 96, 24);
}

static void iv_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    iv_state_t *st = (iv_state_t *)w->user;
    if (!st) return;
    surface_fill_rect(s, c, TH_BG_LOW);
    iv_layout(st, c);

    text_draw(s, font_ui(), c->x + 12, c->y + 16, "Path", TH_TEXT_SECONDARY);
    text_draw(s, font_ui(), c->x + 12, c->y + 50, "Scale", TH_TEXT_SECONDARY);

    char info[48];
    if (st->img.pixels) {
        snprintf(info, sizeof(info), "%dx%d px", st->img.w, st->img.h);
    } else {
        ui_strcpy(info, sizeof(info), "no image");
    }
    text_draw(s, font_ui(), c->x + 156, c->y + 50, info, TH_TEXT_MUTED);

    rect_t card = iv_image_rect(c);
    if (card.w > 0 && card.h > 0) {
        panel(s, &card, "Image");
        if (st->img.pixels) {
            rect_t avail = rect_make(card.x + 8, card.y + 24,
                                     card.w - 16, card.h - 32);
            rect_t d = iv_fit(&st->img, &avail);
            iv_blit(s, &st->img, &d, st->bilinear);
        } else {
            text_draw(s, font_ui(), card.x + 12, card.y + 28,
                      "No image loaded", TH_TEXT_MUTED);
        }
    }

    wg_paint(&st->root, s);

    rect_t bar = { c->x, c->y + c->h - 28, c->w, 28 };
    surface_fill_rect(s, &bar, TH_SURFACE);
    surface_fill_rect(s, &(rect_t){ c->x, c->y + c->h - 28, c->w, 1 }, TH_BORDER);
    text_draw(s, font_ui(), c->x + 12, c->y + c->h - 21, st->status,
              TH_ACCENT_PRIMARY);
}

/* --- events ---------------------------------------------------------------- */

static void iv_btn_open_click(wg_widget_t *w, void *user) {
    (void)w;
    iv_state_t *st = (iv_state_t *)user;
    iv_load(st);
    if (st->win) wm_invalidate(st->win);
    sound_play_click();
}

static void iv_btn_mode_click(wg_widget_t *w, void *user) {
    (void)w;
    iv_state_t *st = (iv_state_t *)user;
    st->bilinear = !st->bilinear;
    ui_strcpy(st->mode_label, sizeof(st->mode_label),
              st->bilinear ? "Bilinear" : "Nearest");
    if (st->win) wm_invalidate(st->win);
    sound_play_click();
}

static void iv_path_changed(wg_widget_t *w, void *user) {
    (void)w;
    (void)user;
}

static bool iv_event(wm_window_t *w, const gui_event_t *e) {
    iv_state_t *st = (iv_state_t *)w->user;
    if (!st) return false;
    rect_t sc;
    wm_client_screen_rect(w, &sc);

    /* Widget rects live in window-surface space. */
    gui_event_t sev = *e;
    sev.x = e->x - sc.x + WM_BORDER_W;
    sev.y = e->y - sc.y + WM_BORDER_W + WM_TITLEBAR_H;

    if (e->type == EV_KEY_DOWN) {
        if (e->keycode == GUIKEY_ESCAPE) {
            wm_close(w);
            return true;
        }
        if (e->keycode == GUIKEY_ENTER) {
            iv_load(st);
            wm_invalidate(w);
            return true;
        }
        if (wg_event(&st->root, &sev)) {
            wm_invalidate(w);
            return true;
        }
        return false;
    }

    if (wg_event(&st->root, &sev)) {
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        /* A click outside the path field drops its keyboard focus. */
        st->path.w.focused = false;
        wm_invalidate(w);
        return true;
    }
    return false;
}

static void iv_on_close(wm_window_t *w) {
    iv_state_t *st = (iv_state_t *)w->user;
    if (!st) return;
    w->user = NULL;
    iv_image_free(&st->img);
    kfree(st);
}

void app_open_imageviewer(void) {
    wm_window_t *existing = wm_find("Images");
    if (existing) {
        wm_focus(existing);
        return;
    }
    wm_window_t *w = wm_create("Images", 220, 100, 560, 430);
    if (!w) return;
    iv_state_t *st = (iv_state_t *)kmalloc(sizeof(iv_state_t));
    if (!st) return;
    memset(st, 0, sizeof(iv_state_t));
    st->bilinear = true;
    ui_strcpy(st->mode_label, sizeof(st->mode_label), "Bilinear");
    ui_strcpy(st->status, sizeof(st->status),
              "Enter a .bmp or .gif path, then press Open");
    st->win = w;

    wg_init(&st->root, rect_make(0, 0, 1, 1));
    wg_textfield_init(&st->path, rect_make(0, 0, 1, 1), "/path/image.bmp",
                      iv_path_changed, st);
    wg_textfield_set(&st->path, IV_TEST_PATH);
    wg_button_init(&st->btn_open, rect_make(0, 0, 64, 26), "Open",
                   iv_btn_open_click, st);
    wg_button_init(&st->btn_mode, rect_make(0, 0, 96, 24), st->mode_label,
                   iv_btn_mode_click, st);
    wg_add(&st->root, &st->path.w);
    wg_add(&st->root, &st->btn_open.w);
    wg_add(&st->root, &st->btn_mode.w);

    w->user = st;
    w->paint = iv_paint;
    w->event = iv_event;
    w->on_close = iv_on_close;
}

void app_open_imageviewer_path(const char *path) {
    app_open_imageviewer();
    wm_window_t *w = wm_find("Images");
    if (!w || !w->user || !path || !path[0]) return;
    iv_state_t *st = (iv_state_t *)w->user;
    wg_textfield_set(&st->path, path);
    iv_load(st);
    wm_focus(w);
    wm_invalidate(w);
}

/* ---- Archive Manager ----------------------------------------------------- */

#define ARCH_TITLE       "Archive Manager"
#define ARCH_MAX_ENTRIES 64
#define ARCH_ROW_H       24
#define ARCH_FMT_COUNT   3

static const int arch_create_fmts[ARCH_FMT_COUNT] = {
    ARCHIVE_FMT_TAR_GZ,
    ARCHIVE_FMT_ZIP,
    ARCHIVE_FMT_GZ
};

static const char *const arch_create_labels[ARCH_FMT_COUNT] = {
    ".tar.gz",
    ".zip",
    ".gz"
};

typedef struct {
    wg_widget_t     root;
    wg_textfield_t  path_field;
    wg_textfield_t  src_field;
    wg_button_t     btn_open;
    wg_button_t     btn_fmt;
    wg_button_t     btn_create;
    wg_button_t     btn_ext_home;
    wg_button_t     btn_ext_nova;
    archive_entry_t entries[ARCH_MAX_ENTRIES];
    int             entry_count;
    int             sel;
    int             scroll_off;
    int             format;
    int             create_fmt_idx;
    int             status_kind;   /* 0 neutral, 1 ok, 2 err */
    char            status[128];
    wm_window_t    *win;
} archive_state_t;

/* Uninitialized static state lives in .bss (zero kernel.bin bloat). */
static archive_state_t arch_st;

static const char *arch_fmt_badge(int fmt) {
    switch (fmt) {
        case ARCHIVE_FMT_GZ:     return "GZ";
        case ARCHIVE_FMT_TAR:    return "TAR";
        case ARCHIVE_FMT_TAR_GZ: return "TAR.GZ";
        case ARCHIVE_FMT_ZIP:    return "ZIP";
        case ARCHIVE_FMT_RLE:    return "RLE";
        default:                 return "AUTO";
    }
}

static const char *arch_method_str(uint8_t method) {
    switch (method) {
        case 0:  return "store";
        case 1:  return "deflate";
        case 2:  return "rle";
        case 8:  return "deflate";
        default: return "store";
    }
}

static void arch_format_size(uint32_t sz, uint8_t is_dir, char *out, size_t cap) {
    if (is_dir) {
        ui_strcpy(out, (int)cap, "<DIR>");
    } else if (sz >= 1024U * 1024U) {
        snprintf(out, cap, "%uM", sz / (1024U * 1024U));
    } else if (sz >= 1024U) {
        snprintf(out, cap, "%uK", sz / 1024U);
    } else {
        snprintf(out, cap, "%uB", sz);
    }
}

static void arch_format_ratio(uint32_t orig, uint32_t comp, uint8_t is_dir,
                              char *out, size_t cap) {
    if (is_dir || orig == 0) {
        ui_strcpy(out, (int)cap, "--");
        return;
    }
    uint64_t pct = ((uint64_t)comp * 100ULL) / (uint64_t)orig;
    if (pct > 999ULL) pct = 999ULL;
    snprintf(out, cap, "%u%%", (uint32_t)pct);
}

static void arch_load(archive_state_t *st, const char *path) {
    if (!st) return;
    if (!path || !path[0]) {
        st->entry_count = 0;
        st->sel = -1;
        st->scroll_off = 0;
        st->format = ARCHIVE_FMT_UNKNOWN;
        st->status_kind = 2;
        ui_strcpy(st->status, sizeof(st->status), "Enter an archive path first");
        return;
    }

    st->format = archive_detect_format(path);
    int n = archive_list(path, st->entries, ARCH_MAX_ENTRIES);
    if (n < 0) {
        st->entry_count = 0;
        st->sel = -1;
        st->scroll_off = 0;
        st->status_kind = 2;
        snprintf(st->status, sizeof(st->status), "Cannot open archive (%d): %s", n, path);
        return;
    }
    st->entry_count = n;
    st->sel = (n > 0) ? 0 : -1;
    st->scroll_off = 0;
    st->status_kind = 1;
    snprintf(st->status, sizeof(st->status), "Opened %s (%d %s, %s)",
             path, n, (n == 1) ? "entry" : "entries", arch_fmt_badge(st->format));
}

static void arch_do_extract(archive_state_t *st, const char *dest_dir) {
    if (!st) return;
    const char *p = wg_textfield_text(&st->path_field);
    if (!p || !p[0]) {
        st->status_kind = 2;
        ui_strcpy(st->status, sizeof(st->status), "Enter an archive path to extract");
        sound_play_click();
        return;
    }
    char msg[128];
    msg[0] = '\0';
    int rc = archive_extract(p, dest_dir, msg, sizeof(msg));
    if (msg[0]) {
        ui_strcpy(st->status, sizeof(st->status), msg);
    } else if (rc == 0) {
        snprintf(st->status, sizeof(st->status), "Extracted to %s", dest_dir);
    } else {
        snprintf(st->status, sizeof(st->status), "Extract failed (%d)", rc);
    }
    st->status_kind = (rc == 0) ? 1 : 2;
    if (rc == 0) sound_play_chime();
    else sound_play_click();
}

static void arch_open_click(wg_widget_t *w, void *user) {
    (void)w;
    archive_state_t *st = (archive_state_t *)user;
    if (!st) return;
    arch_load(st, wg_textfield_text(&st->path_field));
    sound_play_click();
}

static void arch_fmt_click(wg_widget_t *w, void *user) {
    (void)w;
    archive_state_t *st = (archive_state_t *)user;
    if (!st) return;
    st->create_fmt_idx = (st->create_fmt_idx + 1) % ARCH_FMT_COUNT;
    st->btn_fmt.label = arch_create_labels[st->create_fmt_idx];
    st->status_kind = 0;
    snprintf(st->status, sizeof(st->status), "Create format set to %s",
             arch_create_labels[st->create_fmt_idx]);
    sound_play_click();
}

static void arch_create_click(wg_widget_t *w, void *user) {
    (void)w;
    archive_state_t *st = (archive_state_t *)user;
    if (!st) return;

    const char *src = wg_textfield_text(&st->src_field);
    if (!src || !src[0]) {
        st->status_kind = 2;
        ui_strcpy(st->status, sizeof(st->status), "Enter a source file or folder path");
        sound_play_click();
        return;
    }

    int fmt = arch_create_fmts[st->create_fmt_idx];
    const char *ext = arch_create_labels[st->create_fmt_idx];
    const char *dst_in = wg_textfield_text(&st->path_field);
    char dst[128];
    if (dst_in && dst_in[0]) {
        ui_strcpy(dst, sizeof(dst), dst_in);
    } else {
        int slen = (int)strlen(src);
        int elen = (int)strlen(ext);
        if (slen + elen >= (int)sizeof(dst)) {
            st->status_kind = 2;
            ui_strcpy(st->status, sizeof(st->status), "Source path too long");
            sound_play_click();
            return;
        }
        memcpy(dst, src, (size_t)slen);
        memcpy(dst + slen, ext, (size_t)elen + 1);
        wg_textfield_set(&st->path_field, dst);
    }

    char msg[128];
    msg[0] = '\0';
    int rc = archive_create(dst, src, fmt, msg, sizeof(msg));
    if (rc == 0) {
        arch_load(st, dst);
        if (msg[0]) ui_strcpy(st->status, sizeof(st->status), msg);
        st->status_kind = 1;
        sound_play_chime();
    } else {
        if (msg[0]) ui_strcpy(st->status, sizeof(st->status), msg);
        else snprintf(st->status, sizeof(st->status), "Create failed (%d)", rc);
        st->status_kind = 2;
        sound_play_click();
    }
}

static void arch_ext_home_click(wg_widget_t *w, void *user) {
    (void)w;
    arch_do_extract((archive_state_t *)user, "/home");
}

static void arch_ext_nova_click(wg_widget_t *w, void *user) {
    (void)w;
    arch_do_extract((archive_state_t *)user, "/nova");
}

static void arch_field_changed(wg_widget_t *w, void *user) {
    (void)w;
    (void)user;
}

static rect_t arch_card_rect(const rect_t *c) {
    return rect_make(c->x + 12, c->y + 106, c->w - 24, c->h - 106 - 36);
}

static void arch_layout(archive_state_t *st, const rect_t *c) {
    int ox = c->x, oy = c->y;
    st->root.r = rect_make(ox, oy, c->w, c->h);

    int open_w = 68;
    int pf_w = c->w - 72 - 12 - open_w - 8;
    if (pf_w < 80) pf_w = 80;
    st->path_field.w.r = rect_make(ox + 72, oy + 10, pf_w, 26);
    st->btn_open.w.r   = rect_make(ox + 72 + pf_w + 8, oy + 10, open_w, 26);

    int fmt_w = 72;
    int cr_w  = 72;
    int sf_w  = c->w - 72 - 12 - fmt_w - 8 - cr_w - 8;
    if (sf_w < 80) sf_w = 80;
    st->src_field.w.r  = rect_make(ox + 72, oy + 42, sf_w, 26);
    st->btn_fmt.w.r    = rect_make(ox + 72 + sf_w + 8, oy + 42, fmt_w, 26);
    st->btn_create.w.r = rect_make(ox + 72 + sf_w + 8 + fmt_w + 8, oy + 42, cr_w, 26);

    st->btn_ext_home.w.r = rect_make(ox + 12, oy + 74, 134, 24);
    st->btn_ext_nova.w.r = rect_make(ox + 154, oy + 74, 134, 24);
}

static void arch_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    archive_state_t *st = (archive_state_t *)w->user;
    if (!st) return;

    surface_fill_rect(s, c, TH_BG_DEEP);
    arch_layout(st, c);

    text_draw(s, font_ui(), c->x + 12, c->y + 16, "Archive", TH_TEXT_MUTED);
    text_draw(s, font_ui(), c->x + 12, c->y + 48, "Source",  TH_TEXT_MUTED);

    /* Right-aligned format + count pills on the action strip */
    const char *fbadge = arch_fmt_badge(st->format);
    int fbw = text_width(font_bold(), fbadge) + 14;
    ui_draw_pill(s, c->x + c->w - 12 - fbw, c->y + 77, 18, fbadge,
                 TH_SURFACE_RAISED, TH_ACCENT_PRIMARY);
    if (st->entry_count > 0) {
        char cbuf[32];
        snprintf(cbuf, sizeof(cbuf), "%d items", st->entry_count);
        int cw = text_width(font_bold(), cbuf) + 14;
        ui_draw_pill(s, c->x + c->w - 12 - fbw - 6 - cw, c->y + 77, 18, cbuf,
                     TH_SURFACE, TH_TEXT_MUTED);
    }

    /* Main entries card */
    rect_t card = arch_card_rect(c);
    if (card.w > 20 && card.h > 40) {
        surface_rounded_fill(s, &card, 8, TH_SURFACE);
        surface_rounded_outline(s, &card, 8, TH_BORDER, 1);

        /* Column headers */
        rect_t hdr = { card.x + 1, card.y + 1, card.w - 2, 24 };
        surface_fill_rect(s, &hdr, TH_SURFACE_RAISED);
        surface_fill_rect(s, &(rect_t){ card.x + 1, card.y + 25, card.w - 2, 1 }, TH_BORDER);

        int col_method = card.x + card.w - 64;
        int col_ratio  = col_method - 58;
        int col_comp   = col_ratio - 68;
        int col_orig   = col_comp - 68;
        text_draw(s, font_bold(), card.x + 12, card.y + 6, "Name",   TH_TEXT_MUTED);
        text_draw(s, font_bold(), col_orig,    card.y + 6, "Orig",   TH_TEXT_MUTED);
        text_draw(s, font_bold(), col_comp,    card.y + 6, "Comp",   TH_TEXT_MUTED);
        text_draw(s, font_bold(), col_ratio,   card.y + 6, "Ratio",  TH_TEXT_MUTED);
        text_draw(s, font_bold(), col_method,  card.y + 6, "Method", TH_TEXT_MUTED);

        int list_y = card.y + 28;
        int list_h = card.h - 32;
        int vis_rows = list_h / ARCH_ROW_H;
        if (vis_rows < 1) vis_rows = 1;

        if (st->entry_count == 0) {
            int cx = card.x + card.w / 2;
            int cy = list_y + (list_h - 116) / 2;
            if (cy < list_y + 8) cy = list_y + 8;
            int bw = card.w - 64;
            if (bw > 420) bw = 420;
            rect_t ebox = { cx - bw / 2, cy, bw, 112 };
            if (ebox.h <= list_h - 8 && ebox.w > 120) {
                surface_rounded_fill(s, &ebox, 8, TH_SURFACE_RAISED);
                surface_rounded_outline(s, &ebox, 8, TH_BORDER, 1);
                ui_draw_pkg_icon(s, cx - 16, cy + 14, 32, TH_ACCENT_PRIMARY);
                const char *m1 = (st->format != ARCHIVE_FMT_UNKNOWN)
                                 ? "Archive is empty" : "No archive loaded";
                text_draw(s, font_bold(), cx - text_width(font_bold(), m1) / 2,
                          cy + 54, m1, TH_TEXT_PRIMARY);
                const char *m2 = "Open a .tar.gz, .tar, .zip, .gz or .rle file above";
                text_draw(s, font_ui(), cx - text_width(font_ui(), m2) / 2,
                          cy + 74, m2, TH_TEXT_MUTED);
                const char *m3 = "Or set a Source path and click Create";
                text_draw(s, font_ui(), cx - text_width(font_ui(), m3) / 2,
                          cy + 90, m3, TH_TEXT_MUTED);
            }
        } else {
            int max_scroll = st->entry_count - vis_rows;
            if (max_scroll < 0) max_scroll = 0;
            if (st->scroll_off > max_scroll) st->scroll_off = max_scroll;
            if (st->scroll_off < 0) st->scroll_off = 0;

            int max_name_w = col_orig - (card.x + 12) - 10;
            if (max_name_w < 60) max_name_w = 60;

            for (int r = 0; r < vis_rows; r++) {
                int idx = st->scroll_off + r;
                if (idx >= st->entry_count) break;
                const archive_entry_t *en = &st->entries[idx];
                int ry = list_y + r * ARCH_ROW_H;
                rect_t row_r = { card.x + 4, ry, card.w - 8, ARCH_ROW_H - 2 };
                bool is_sel = (idx == st->sel);
                if (is_sel) {
                    surface_rounded_fill(s, &row_r, 4,
                                         ui_mix(TH_SURFACE_RAISED, TH_ACCENT_PRIMARY, 24));
                    surface_rounded_outline(s, &row_r, 4, TH_ACCENT_PRIMARY, 1);
                } else if ((r & 1) == 1) {
                    surface_fill_rect(s, &row_r, ui_mix(TH_SURFACE, TH_SURFACE_RAISED, 45));
                }

                color_t name_col = en->is_dir ? TH_ACCENT_PRIMARY : TH_TEXT_PRIMARY;
                text_draw_fit(s, is_sel ? font_bold() : font_ui(),
                              card.x + 12, ry + 5, en->name, max_name_w, name_col);

                char osz[16], csz[16], rat[16];
                arch_format_size(en->orig_size, en->is_dir, osz, sizeof(osz));
                arch_format_size(en->comp_size, en->is_dir, csz, sizeof(csz));
                arch_format_ratio(en->orig_size, en->comp_size, en->is_dir, rat, sizeof(rat));

                text_draw(s, font_mono(), col_orig,   ry + 5, osz, TH_TEXT_MUTED);
                text_draw(s, font_mono(), col_comp,   ry + 5, csz, TH_TEXT_MUTED);
                text_draw(s, font_mono(), col_ratio,  ry + 5, rat, TH_TEXT_MUTED);
                text_draw(s, font_mono(), col_method, ry + 5,
                          arch_method_str(en->method), TH_TEXT_MUTED);
            }
        }
    }

    wg_paint(&st->root, s);

    /* Footer status bar displaying msg_buf returned by archive_extract/create */
    rect_t bar = { c->x, c->y + c->h - 28, c->w, 28 };
    surface_fill_rect(s, &bar, TH_SURFACE_RAISED);
    surface_fill_rect(s, &(rect_t){ c->x, c->y + c->h - 28, c->w, 1 }, TH_BORDER);
    color_t scol = (st->status_kind == 2) ? TH_TERM_ERR
                 : (st->status_kind == 1) ? ui_theme.success
                 : TH_ACCENT_PRIMARY;
    text_draw_fit(s, font_ui(), bar.x + 12, bar.y + 8, st->status, bar.w - 24, scol);
}

static bool arch_event(wm_window_t *w, const gui_event_t *e) {
    archive_state_t *st = (archive_state_t *)w->user;
    if (!st) return false;

    rect_t sc;
    wm_client_screen_rect(w, &sc);
    gui_event_t sev = *e;
    sev.x = e->x - sc.x + WM_BORDER_W;
    sev.y = e->y - sc.y + WM_BORDER_W + WM_TITLEBAR_H;

    if (e->type == EV_KEY_DOWN) {
        if (e->keycode == GUIKEY_ESCAPE) {
            if (st->path_field.w.focused || st->src_field.w.focused) {
                st->path_field.w.focused = false;
                st->src_field.w.focused = false;
                wm_invalidate(w);
                return true;
            }
            wm_close(w);
            return true;
        }
        if (e->keycode == GUIKEY_ENTER || e->ascii == '\r') {
            if (st->path_field.w.focused) {
                arch_load(st, wg_textfield_text(&st->path_field));
                wm_invalidate(w);
                return true;
            }
            if (st->src_field.w.focused) {
                arch_create_click(NULL, st);
                wm_invalidate(w);
                return true;
            }
        }
        if (wg_event(&st->root, &sev)) {
            wm_invalidate(w);
            return true;
        }
        return false;
    }

    if (wg_event(&st->root, &sev)) {
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_MOUSE_SCROLL && st->entry_count > 0) {
        int step = (e->scroll > 0) ? -2 : 2;
        st->scroll_off += step;
        if (st->scroll_off < 0) st->scroll_off = 0;
        if (st->scroll_off >= st->entry_count) st->scroll_off = st->entry_count - 1;
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        st->path_field.w.focused = false;
        st->src_field.w.focused = false;

        rect_t c = { WM_BORDER_W, WM_BORDER_W + WM_TITLEBAR_H, sc.w, sc.h };
        rect_t card = arch_card_rect(&c);
        int list_y = card.y + 28;
        int list_h = card.h - 32;
        if (sev.x >= card.x + 4 && sev.x < card.x + card.w - 4 &&
            sev.y >= list_y && sev.y < list_y + list_h) {
            int row = (sev.y - list_y) / ARCH_ROW_H;
            int idx = st->scroll_off + row;
            if (idx >= 0 && idx < st->entry_count) {
                st->sel = idx;
                const archive_entry_t *en = &st->entries[idx];
                char osz[16], csz[16], rat[16];
                arch_format_size(en->orig_size, en->is_dir, osz, sizeof(osz));
                arch_format_size(en->comp_size, en->is_dir, csz, sizeof(csz));
                arch_format_ratio(en->orig_size, en->comp_size, en->is_dir, rat, sizeof(rat));
                st->status_kind = 0;
                snprintf(st->status, sizeof(st->status), "%s  (%s -> %s, %s, %s)",
                         en->name, osz, csz, rat, arch_method_str(en->method));
            }
        }
        wm_invalidate(w);
        return true;
    }
    return false;
}

void app_open_archive(void) {
    wm_window_t *existing = wm_find(ARCH_TITLE);
    if (existing) {
        wm_focus(existing);
        return;
    }
    wm_window_t *w = wm_create(ARCH_TITLE, 190, 96, 660, 470);
    if (!w) return;

    archive_state_t *st = &arch_st;
    memset(st, 0, sizeof(*st));
    st->sel = -1;
    st->format = ARCHIVE_FMT_UNKNOWN;
    st->create_fmt_idx = 0;
    st->win = w;
    ui_strcpy(st->status, sizeof(st->status),
              "Ready - open an archive or enter a source path to create one");

    wg_init(&st->root, rect_make(0, 0, 1, 1));
    wg_textfield_init(&st->path_field, rect_make(0, 0, 1, 1),
                      "/home/bundle.tar.gz", arch_field_changed, st);
    wg_textfield_init(&st->src_field, rect_make(0, 0, 1, 1),
                      "/home/notes", arch_field_changed, st);
    wg_button_init(&st->btn_open, rect_make(0, 0, 68, 26), "Open",
                   arch_open_click, st);
    wg_button_init(&st->btn_fmt, rect_make(0, 0, 72, 26),
                   arch_create_labels[st->create_fmt_idx],
                   arch_fmt_click, st);
    wg_button_init(&st->btn_create, rect_make(0, 0, 72, 26), "Create",
                   arch_create_click, st);
    wg_button_init(&st->btn_ext_home, rect_make(0, 0, 134, 24), "Extract -> /home",
                   arch_ext_home_click, st);
    wg_button_init(&st->btn_ext_nova, rect_make(0, 0, 134, 24), "Extract -> /nova",
                   arch_ext_nova_click, st);

    wg_add(&st->root, &st->path_field.w);
    wg_add(&st->root, &st->src_field.w);
    wg_add(&st->root, &st->btn_open.w);
    wg_add(&st->root, &st->btn_fmt.w);
    wg_add(&st->root, &st->btn_create.w);
    wg_add(&st->root, &st->btn_ext_home.w);
    wg_add(&st->root, &st->btn_ext_nova.w);

    w->user = st;
    w->paint = arch_paint;
    w->event = arch_event;
}

void app_open_archive_path(const char *path) {
    app_open_archive();
    wm_window_t *w = wm_find(ARCH_TITLE);
    if (!w || !w->user || !path || !path[0]) return;
    archive_state_t *st = (archive_state_t *)w->user;
    wg_textfield_set(&st->path_field, path);
    arch_load(st, path);
    wm_focus(w);
    wm_invalidate(w);
}

