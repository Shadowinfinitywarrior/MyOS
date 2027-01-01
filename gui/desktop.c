#include "desktop.h"
#include "myos_wallpaper_baked.h"
#include "myos_icons_baked.h"
#include "browser.h"
#include "theme.h"
#include "text.h"
#include "util.h"
#include "input.h"
#include "cursor.h"
#include "term.h"
#include "clipboard.h"
#include "apps.h"
#include "../net/dhcp.h"
#include "../net/ip.h"
#include "../net/dns.h"
#include "../fs/vfs.h"
#include "media_player.h"
#include "camera_app.h"
#include "server_mgr.h"
#include "../kernel/server.h"
#include "games.h"
#include "login.h"
#include "widgets/widget.h"
#include "widgets/popup.h"
#include "browser.h"
#include "logo.h"
#include "../graphics/graphics.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../kernel/timer.h"
#include "../kernel/vtty.h"
#include "../include/dbgcmd.h"
#include "../drivers/ac97.h"
#include "../drivers/rtc.h"
#include "../kernel/process.h"
#include "../kernel/storage.h"
#include "../kernel/pmm.h"
#include "../kernel/paging.h"
#include "../drivers/framebuffer.h"
#include "../drivers/rtc.h"
#include "../drivers/keyboard.h"
#include "../drivers/speaker.h"
#include "../kernel/power_net.h"
#include "../kernel/acpi.h"
#include "../include/c_gui.h"
#include "icons_baked.h"


/* ---- layout & geometry -------------------------------------------------- */

static int scr_w, scr_h;
static int topbar_h = 46;
static int dock_w = 420, dock_h = 56, dock_x, dock_y;
static bool show_desktop_icons = true;
static bool show_desktop_widget = true;
static int g_wallpaper_dim = 20;
static desktop_shell_cfg_t g_shell_cfg = {
    .topbar_h           = 46,
    .topbar_floating    = 1,
    .clock_24h          = 1,
    .clock_seconds      = 1,
    .tray_mask          = 0x1Fu,
    .dock_size          = 36,
    .dock_autohide      = 0,
    .dock_dots          = 1,
    .show_desktop_icons = 1
};

static void desktop_apply_shell_cfg_local(void) {
    topbar_h = (g_shell_cfg.topbar_h == 36 || g_shell_cfg.topbar_h == 46 ||
                g_shell_cfg.topbar_h == 54) ? g_shell_cfg.topbar_h : 46;
    show_desktop_icons = (g_shell_cfg.show_desktop_icons != 0);
    int isz = (g_shell_cfg.dock_size == 32 || g_shell_cfg.dock_size == 40 ||
               g_shell_cfg.dock_size == 48) ? g_shell_cfg.dock_size : 36;
    dock_h = isz + 20;
    dock_w = (isz + 24) * 7;
    if (scr_w > 0) {
        dock_x = (scr_w - dock_w) / 2;
        dock_y = scr_h - dock_h - 8;
    }
    int dock_reserve = g_shell_cfg.dock_autohide ? 8 : (dock_h + 18);
    wm_set_work_margins(topbar_h, dock_reserve);
    fb_add_damage(0, 0, scr_w, scr_h);
}

void desktop_get_shell_cfg(desktop_shell_cfg_t *out) {
    if (!out) return;
    *out = g_shell_cfg;
}

void desktop_set_shell_cfg(const desktop_shell_cfg_t *cfg) {
    if (!cfg) return;
    g_shell_cfg = *cfg;
    desktop_apply_shell_cfg_local();
    (void)storage_save_shell_config(g_shell_cfg.topbar_h,
                                    g_shell_cfg.topbar_floating,
                                    g_shell_cfg.clock_24h,
                                    g_shell_cfg.clock_seconds,
                                    g_shell_cfg.tray_mask,
                                    g_shell_cfg.dock_size,
                                    g_shell_cfg.dock_autohide,
                                    g_shell_cfg.dock_dots,
                                    g_shell_cfg.show_desktop_icons);
}
static int workarea_bottom;

typedef struct icon_slot {
    const app_entry_t *app;
    int  x, y;
    bool hot;
} icon_slot_t;

static icon_slot_t icons[DESKTOP_MAX_ICONS];
static int         icon_count;

/* Desktop icon selection: a single tap highlights the icon; a second tap on
 * the same icon within 400 ms opens the app (single vs double tap). */
#define DESKTOP_DOUBLE_TAP_MS 400
static int     icon_selected = -1;  /* currently selected icon, -1 = none  */
static int     tap_icon = -1;       /* icon of the last single tap         */
static uint32_t tap_ms;              /* when that tap happened              */

/* Drag-and-drop: dragging a desktop icon over an open Files window copies the
 * file that icon stands for into the directory the window has open. */
static bool dnd_dragging;      /* past the move threshold, a drag is live */
static int  dnd_icon = -1;     /* icon under the pointer at mouse-down  */
static int  dnd_px, dnd_py;    /* press origin                        */
static int  dnd_x, dnd_y;      /* current pointer position            */
static bool dnd_over_files;    /* hovering the Files drop target      */
static bool        menu_open;
static int         menu_hot = -1;
static int         dock_hot = -1;
static bool        wallpaper_done;
static bool        lock_force_full = true;
static uint32_t    last_clock_s;
static char        clock_buf[48];
static int         hit_launcher_x0 = 0, hit_launcher_x1 = 0;
static int         hit_clock_x0 = 0, hit_clock_x1 = 0;
static int         hit_batt_x0 = 0, hit_batt_x1 = 0;
static int         hit_net_x0 = 0, hit_net_x1 = 0;
static int         hit_bell_x0 = 0, hit_bell_x1 = 0;
static int         hit_vol_x0 = 0, hit_vol_x1 = 0;
static bool        meta_held;
static bool        meta_consumed;
static int         hit_lock_x0 = 0, hit_lock_x1 = 0;

/* Pointer position, tracked for hover-paused toasts. -1 = not on screen. */
static int ptr_x = -1, ptr_y = -1;

/* Top-bar control ids for hover/pressed feedback (draw order == hit order). */
#define TB_LAUNCHER 0
#define TB_CLOCK    1
#define TB_USER     2
#define TB_VOL      3
#define TB_BELL     4
#define TB_BATT     5
#define TB_NET      6
#define TB_LOCK     7
#define TB_POWEROFF 8
#define TB_RESTART  9
#define TB_SERVER   10
#define TB_TOOLTIP_DELAY_MS 400
static int topbar_hot = -1;
static int topbar_pressed = -1;
static int dock_pressed = -1;

/* Notification toasts: a short stack, newest on top, each auto-dismissing
 * after TOAST_MS. A toast under the pointer pauses its timer until the
 * pointer leaves, so long messages can be read without racing the dismiss. */
#define TOAST_MAX  3
#define TOAST_W    290
#define TOAST_H    62
#define TOAST_GAP  8
#define TOAST_MS   4000

typedef struct {
    char     title[32];
    char     msg[64];
    color_t  accent;
    uint32_t expire_ms;
    int      remain_ms;    /* time left while hover-paused */
    bool     paused;
    bool     active;
} desktop_toast_t;

static desktop_toast_t toasts[TOAST_MAX];
static int toast_count;

static rect_t toast_rect(int i) {
    rect_t r = { scr_w - TOAST_W - 16, topbar_h + 12 + i * (TOAST_H + TOAST_GAP),
                 TOAST_W, TOAST_H };
    return r;
}

static void toast_drop(int i) {
    if (i < 0 || i >= toast_count) return;
    rect_t r = toast_rect(i);
    fb_add_damage(r.x - 2, r.y - 2, r.w + 6, r.h + 6);
    for (int k = i; k < toast_count - 1; k++) toasts[k] = toasts[k + 1];
    toast_count--;
}

/* ---- Right-click desktop context menu & Quick Settings popover ---- */
#define DCTX_COUNT 12
#define DCTX_W     224
#define DCTX_ROW_H 26
#define DCTX_H     (DCTX_COUNT * DCTX_ROW_H + 12)

static bool   dctx_open;
static int    dctx_x, dctx_y;
static int    dctx_hot = -1;

static const char *const dctx_labels[DCTX_COUNT] = {
    "Refresh",
    "Arrange Icons",
    "Toggle Desktop Icons",
    "New Folder",
    "New Text File",
    "Open in Terminal",
    "Display Settings",
    "Personalize",
    "Server Manager",
    "Task Manager",
    "About MyOS",
    "Lock Screen"
};

#define QS_W 292
#define QS_H 268
static bool   qs_open;
static int    qs_hot = -1;

static rect_t dctx_rect(void) {
    int x = dctx_x, y = dctx_y;
    if (x + DCTX_W > scr_w - 8) x = scr_w - DCTX_W - 8;
    if (y + DCTX_H > scr_h - 8) y = scr_h - DCTX_H - 8;
    if (x < 8) x = 8;
    if (y < topbar_h + 4) y = topbar_h + 4;
    rect_t r = { x, y, DCTX_W, DCTX_H };
    return r;
}

static rect_t qs_rect(void) {
    rect_t r = { scr_w - QS_W - 10, topbar_h + 4, QS_W, QS_H };
    if (r.x < 8) r.x = 8;
    return r;
}

static void dctx_open_at(int x, int y) {
    dctx_x = x;
    dctx_y = y;
    dctx_hot = -1;
    dctx_open = true;
    qs_open = false;
    menu_open = false;
    rect_t r = dctx_rect();
    fb_add_damage(r.x - 8, r.y - 8, r.w + 16, r.h + 16);
}

static void dctx_close(void) {
    if (!dctx_open) return;
    rect_t r = dctx_rect();
    dctx_open = false;
    dctx_hot = -1;
    fb_add_damage(r.x - 8, r.y - 8, r.w + 16, r.h + 16);
}

/* Forward declarations for static backbuffer helpers defined below. */
int  desktop_get_wallpaper_style(void);
void desktop_set_wallpaper_style(int style);
static void draw_round_rect(uint32_t *bb, int stride, const rect_t *r, int radius,
                            color_t c, int alpha);
static void draw_text_bb(uint32_t *bb, int stride, const baked_font_t *f, int x, int y,
                         const char *text, color_t c);

static void dctx_draw(uint32_t *bb, int stride) {
    if (!dctx_open) return;
    rect_t r = dctx_rect();
    ui_render_panel(bb, stride, &r);
    for (int i = 0; i < DCTX_COUNT; i++) {
        rect_t row = { r.x + 6, r.y + 6 + i * DCTX_ROW_H, r.w - 12, DCTX_ROW_H - 2 };
        if (i == dctx_hot) {
            draw_round_rect(bb, stride, &row, 5, ui_theme.hover, 255);
        }
        draw_text_bb(bb, stride, font_ui(), row.x + 10, row.y + 6,
                     dctx_labels[i], ui_theme.text);
    }
    fb_add_damage(r.x - 8, r.y - 8, r.w + 16, r.h + 16);
}

static bool dctx_handle_event(const gui_event_t *ev) {
    if (!dctx_open || !ev) return false;
    rect_t r = dctx_rect();
    if (ev->type == EV_KEY_DOWN && ev->keycode == KEY_ESCAPE) {
        dctx_close();
        return true;
    }
    if (ev->type == EV_MOUSE_MOVE) {
        int nh = -1;
        if (rect_contains_point(&r, ev->x, ev->y)) {
            nh = (ev->y - r.y - 6) / DCTX_ROW_H;
            if (nh < 0 || nh >= DCTX_COUNT) nh = -1;
        }
        if (nh != dctx_hot) {
            dctx_hot = nh;
            fb_add_damage(r.x - 4, r.y - 4, r.w + 8, r.h + 8);
        }
        return false;
    }
    if (ev->type == EV_MOUSE_DOWN) {
        if (!rect_contains_point(&r, ev->x, ev->y)) {
            dctx_close();
            return false;
        }
        int idx = (ev->y - r.y - 6) / DCTX_ROW_H;
        dctx_close();
        switch (idx) {
            case 0: /* Refresh */
                fb_add_damage(0, 0, scr_w, scr_h);
                break;
            case 1: /* Arrange Icons */
                for (int i = 0; i < icon_count; i++) {
                    int col = i / 5;
                    int row = i % 5;
                    icons[i].x = scr_w - 100 - col * 100;
                    icons[i].y = topbar_h + 12 + row * 92;
                }
                fb_add_damage(0, 0, scr_w, scr_h);
                break;
            case 2: /* Toggle Desktop Icons */
                show_desktop_icons = !show_desktop_icons;
                fb_add_damage(0, 0, scr_w, scr_h);
                break;
            case 3: { /* New Folder */
                vfs_node_t *home = vfs_resolve_path("/home");
                if (home && home->mkdir) (void)home->mkdir(home, "NewFolder", 0755);
                break;
            }
            case 4: { /* New Text File */
                vfs_node_t *home = vfs_resolve_path("/home");
                if (home && home->create) (void)home->create(home, "note.txt", 0644);
                break;
            }
            case 5: term_open_shell(); break;
            case 6: app_open_settings(); break;
            case 7: /* Personalize */
                app_open_settings();
                break;
            case 8: app_open_server_mgr(); break;
            case 9: app_open_sysinfo(); break;
            case 10: app_open_about(); break;
            case 11: login_lock(); break;
            default: break;
        }
        return true;
    }
    return false;
}

static void qs_toggle(void) {
    rect_t r = qs_rect();
    qs_open = !qs_open;
    if (qs_open) { dctx_open = false; menu_open = false; }
    fb_add_damage(r.x - 8, r.y - 8, r.w + 16, r.h + 16);
}

static void qs_draw(uint32_t *bb, int stride) {
    if (!qs_open) return;
    rect_t r = qs_rect();
    ui_render_panel(bb, stride, &r);
    draw_text_bb(bb, stride, font_bold(), r.x + 14, r.y + 12, "Quick Settings", ui_theme.text);

    /* Theme & Server Mode toggles */
    rect_t b_theme = { r.x + 14, r.y + 42, 128, 30 };
    rect_t b_srv   = { r.x + 150, r.y + 42, 128, 30 };
    ui_render_button(bb, stride, &b_theme, ui_theme_is_dark() ? "Mode: Dark" : "Mode: Light",
                     font_ui(), qs_hot == 0, !ui_theme_is_dark(), ui_theme.text);
    ui_render_button(bb, stride, &b_srv, server_is_mode() ? "Server: ON" : "Server: OFF",
                     font_ui(), qs_hot == 1, server_is_mode(), ui_theme.text);

    /* Volume bar + Mute */
    static int qs_saved_vol = 60;
    int vol = sound_get_volume();
    bool muted = (vol == 0);
    if (vol > 0) qs_saved_vol = vol;
    char vbuf[32];
    snprintf(vbuf, sizeof(vbuf), "Volume: %d%%%s", vol, muted ? " (Muted)" : "");
    draw_text_bb(bb, stride, font_ui(), r.x + 14, r.y + 84, vbuf, ui_theme.text_muted);
    rect_t vtrack = { r.x + 14, r.y + 104, 196, 8 };
    draw_round_rect(bb, stride, &vtrack, 4, ui_theme.surface_alt, 255);
    int fw = (vol * vtrack.w) / 100;
    if (fw > 0 && !muted) {
        rect_t vfill = { vtrack.x, vtrack.y, fw, vtrack.h };
        draw_round_rect(bb, stride, &vfill, 4, ui_theme.accent, 255);
    }
    rect_t b_mute = { r.x + 218, r.y + 94, 60, 24 };
    ui_render_button(bb, stride, &b_mute, muted ? "Unmute" : "Mute",
                     font_ui(), qs_hot == 2, muted, ui_theme.text);
    (void)qs_saved_vol;

    /* Live Network & Power info */
    uint32_t ip = dhcp_get_ip();
    if (ip == 0) ip = ip_get_my_ip();
    uint32_t dns = dns_get_server();
    char nbuf[64];
    snprintf(nbuf, sizeof(nbuf), "IP: %u.%u.%u.%u  DNS: %u.%u.%u.%u",
             (unsigned)((ip >> 24) & 0xFFu), (unsigned)((ip >> 16) & 0xFFu),
             (unsigned)((ip >> 8) & 0xFFu), (unsigned)(ip & 0xFFu),
             (unsigned)((dns >> 24) & 0xFFu), (unsigned)((dns >> 16) & 0xFFu),
             (unsigned)((dns >> 8) & 0xFFu), (unsigned)(dns & 0xFFu));
    draw_text_bb(bb, stride, font_ui(), r.x + 14, r.y + 132, nbuf, ui_theme.text_muted);
    draw_text_bb(bb, stride, font_ui(), r.x + 14, r.y + 154,
                 "Power: AC Power (No Battery)", ui_theme.text_dim);

    /* Server Manager shortcut + Power buttons */
    rect_t b_sm = { r.x + 14, r.y + 182, 264, 28 };
    ui_render_button(bb, stride, &b_sm, "Open Server Manager", font_ui(), qs_hot == 3, false, ui_theme.text);

    rect_t b_lock = { r.x + 14,  r.y + 220, 82, 28 };
    rect_t b_reb  = { r.x + 104, r.y + 220, 82, 28 };
    rect_t b_off  = { r.x + 194, r.y + 220, 84, 28 };
    ui_render_button(bb, stride, &b_lock, "Lock",     font_ui(), qs_hot == 4, false, ui_theme.text);
    ui_render_button(bb, stride, &b_reb,  "Reboot",   font_ui(), qs_hot == 5, false, ui_theme.text);
    ui_render_button(bb, stride, &b_off,  "Shutdown", font_ui(), qs_hot == 6, false, ui_theme.danger);
    fb_add_damage(r.x - 8, r.y - 8, r.w + 16, r.h + 16);
}

static bool qs_handle_event(const gui_event_t *ev) {
    if (!qs_open || !ev) return false;
    rect_t r = qs_rect();
    if (ev->type == EV_KEY_DOWN && ev->keycode == KEY_ESCAPE) {
        qs_open = false;
        fb_add_damage(r.x - 8, r.y - 8, r.w + 16, r.h + 16);
        return true;
    }
    if (ev->type == EV_MOUSE_DOWN) {
        if (!rect_contains_point(&r, ev->x, ev->y)) {
            qs_open = false;
            fb_add_damage(r.x - 8, r.y - 8, r.w + 16, r.h + 16);
            return false;
        }
        rect_t b_theme = { r.x + 14, r.y + 42, 128, 30 };
        rect_t b_srv   = { r.x + 150, r.y + 42, 128, 30 };
        rect_t vtrack  = { r.x + 14, r.y + 98, 196, 20 };
        rect_t b_mute  = { r.x + 218, r.y + 94, 60, 24 };
        rect_t b_sm    = { r.x + 14, r.y + 182, 264, 28 };
        rect_t b_lock  = { r.x + 14,  r.y + 220, 82, 28 };
        rect_t b_reb   = { r.x + 104, r.y + 220, 82, 28 };
        rect_t b_off   = { r.x + 194, r.y + 220, 84, 28 };
        if (rect_contains_point(&b_theme, ev->x, ev->y)) {
            ui_theme_set_dark(!ui_theme_is_dark());
            wallpaper_done = false;
            wm_invalidate_all();
            fb_add_damage(0, 0, scr_w, scr_h);
            return true;
        }
        if (rect_contains_point(&b_srv, ev->x, ev->y)) {
            server_set_mode(!server_is_mode());
            fb_add_damage(r.x - 4, r.y - 4, r.w + 8, r.h + 8);
            return true;
        }
        if (rect_contains_point(&vtrack, ev->x, ev->y)) {
            int pct = ((ev->x - vtrack.x) * 100) / vtrack.w;
            if (pct < 0) pct = 0;
            if (pct > 100) pct = 100;
            sound_set_volume(pct);
            fb_add_damage(r.x - 4, r.y - 4, r.w + 8, r.h + 8);
            return true;
        }
        if (rect_contains_point(&b_mute, ev->x, ev->y)) {
            sound_set_volume(sound_get_volume() == 0 ? 60 : 0);
            fb_add_damage(r.x - 4, r.y - 4, r.w + 8, r.h + 8);
            return true;
        }
        if (rect_contains_point(&b_sm, ev->x, ev->y)) {
            qs_open = false;
            app_open_server_mgr();
            return true;
        }
        if (rect_contains_point(&b_lock, ev->x, ev->y)) {
            qs_open = false;
            login_lock();
            return true;
        }
        if (rect_contains_point(&b_reb, ev->x, ev->y)) {
            acpi_reboot();
            return true;
        }
        if (rect_contains_point(&b_off, ev->x, ev->y)) {
            acpi_shutdown();
            return true;
        }
        return true;
    }
    return false;
}

static void toast_update(void) {
    uint32_t now = timer_get_ms();
    int i = 0;
    while (i < toast_count) {
        desktop_toast_t *t = &toasts[i];
        rect_t r = toast_rect(i);
        bool hov = (ptr_x >= 0 && rect_contains_point(&r, ptr_x, ptr_y));
        if (hov && !t->paused) {
            t->paused = true;
            t->remain_ms = (int)(t->expire_ms - now);
            if (t->remain_ms < 0) t->remain_ms = 0;
        } else if (!hov && t->paused) {
            t->paused = false;
            t->expire_ms = now + (uint32_t)t->remain_ms;
        }
        if (!t->paused && now >= t->expire_ms) {
            toast_drop(i);
            continue;
        }
        i++;
    }
}

/* ---- Notification center history (ring buffer) -------------------------- */

#define NOTIF_HISTORY_MAX 16
#define NC_W               320
#define NC_ROW_H           46
#define NC_VISIBLE         6

/* The shared pixel/text helpers live further down in this file. */
static void draw_round_rect(uint32_t *bb, int stride, const rect_t *r, int radius,
                            color_t c, int alpha);
static void draw_round_outline(uint32_t *bb, int stride, const rect_t *r, int radius,
                               color_t c, int width, int alpha);
static void draw_text_bb(uint32_t *bb, int stride, const baked_font_t *f, int x, int y,
                         const char *str, color_t c);

typedef struct {
    char     title[32];
    char     msg[64];
    char     time[16];
    color_t  accent;
    bool     used;
} notif_entry_t;

static notif_entry_t notif_history[NOTIF_HISTORY_MAX];
static int  notif_count;               /* valid entries (<= NOTIF_HISTORY_MAX)  */
static int  notif_head;                /* next write slot                      */
static int  notif_scroll;              /* first visible row (0 = newest)       */
static bool notif_center_open;
static int  notif_center_hot = -1;     /* -1 none, 0..count-1 entry, ==count Clear all */
static rect_t notif_center_rect;       /* last painted panel, for close damage */

/* "HH:MM" (IST), built without libc formatting. */
static void notif_time_str(char *out, int cap) {
    if (!out || cap <= 0) return;
    if (cap < 6) { out[0] = '\0'; return; }
    datetime_t t;
    rtc_get_time(&t);
    int total = (int)t.hour * 60 + (int)t.minute + 330;
    int hh = (total / 60) % 24;
    int mm = total % 60;
    out[0] = (char)('0' + hh / 10);
    out[1] = (char)('0' + hh % 10);
    out[2] = ':';
    out[3] = (char)('0' + mm / 10);
    out[4] = (char)('0' + mm % 10);
    out[5] = '\0';
}

static void notif_append(const char *title, const char *msg, color_t accent) {
    if (!title || !msg) return;
    notif_entry_t *e = &notif_history[notif_head];
    ui_strcpy(e->title, sizeof(e->title), title);
    ui_strcpy(e->msg, sizeof(e->msg), msg);
    notif_time_str(e->time, sizeof(e->time));
    e->accent = accent;
    e->used = true;
    notif_head = (notif_head + 1) % NOTIF_HISTORY_MAX;
    if (notif_count < NOTIF_HISTORY_MAX) notif_count++;
    notif_scroll = 0;
    kprintf("[NOTIF] history=%d title=%s\n", notif_count, e->title);
}

static void notif_clear_all(void) {
    for (int i = 0; i < NOTIF_HISTORY_MAX; i++) notif_history[i].used = false;
    notif_count = 0;
    notif_head = 0;
    notif_scroll = 0;
    notif_center_hot = -1;
    kprintf("[NOTIF] history cleared\n");
}

/* Newest-first display index -> ring slot. */
static int notif_slot(int i) {
    if (i < 0 || i >= notif_count) return -1;
    int newest = (notif_head - 1 + NOTIF_HISTORY_MAX) % NOTIF_HISTORY_MAX;
    return (newest - i + NOTIF_HISTORY_MAX) % NOTIF_HISTORY_MAX;
}

static int notif_visible_rows(void) {
    int n = notif_count - notif_scroll;
    if (n > NC_VISIBLE) n = NC_VISIBLE;
    if (n < 0) n = 0;
    return n;
}

static int nc_panel_x(void) {
    int x = scr_w - NC_W - 12;
    if (x < 8) x = 8;
    return x;
}

static void notif_center_layout(void) {
    int vis = notif_visible_rows();
    notif_center_rect.w = NC_W;
    notif_center_rect.h = 46 + vis * NC_ROW_H + 30 + 8;
    notif_center_rect.x = nc_panel_x();
    notif_center_rect.y = topbar_h + 8;
}

static void notif_center_open_center(void) {
    notif_center_layout();
    notif_center_open = true;
    notif_center_hot = -1;
    kprintf("[NOTIF] center open entries=%d\n", notif_count);
}

static void notif_center_toggle(void) {
    if (notif_center_open) {
        notif_center_open = false;
        fb_add_damage(notif_center_rect.x - 4, notif_center_rect.y - 4,
                      notif_center_rect.w + 8, notif_center_rect.h + 8);
        kprintf("[NOTIF] center closed\n");
    } else {
        notif_center_open_center();
    }
}

static void nc_keep_visible(void) {
    if (notif_center_hot < 0 || notif_center_hot >= notif_count) return;
    if (notif_center_hot < notif_scroll) notif_scroll = notif_center_hot;
    if (notif_center_hot >= notif_scroll + NC_VISIBLE)
        notif_scroll = notif_center_hot - NC_VISIBLE + 1;
    if (notif_scroll < 0) notif_scroll = 0;
}

static rect_t nc_row_rect(int i) {
    rect_t r = { notif_center_rect.x + 8,
                 notif_center_rect.y + 46 + i * NC_ROW_H,
                 NC_W - 16, NC_ROW_H - 6 };
    return r;
}

static rect_t nc_clear_rect(void) {
    int vis = notif_visible_rows();
    rect_t r = { notif_center_rect.x + 8,
                 notif_center_rect.y + 46 + vis * NC_ROW_H,
                 NC_W - 16, 26 };
    return r;
}

static bool notif_center_event(const gui_event_t *e) {
    if (!notif_center_open || !e) return false;

    if (e->type == EV_KEY_DOWN) {
        if (e->keycode == GUIKEY_ESCAPE) { notif_center_toggle(); return true; }
        if (e->keycode == GUIKEY_UP) {
            if (notif_center_hot <= 0) notif_center_hot = notif_count;
            else notif_center_hot--;
            nc_keep_visible();
            return true;
        }
        if (e->keycode == GUIKEY_DOWN) {
            if (notif_center_hot >= notif_count) notif_center_hot = 0;
            else notif_center_hot++;
            nc_keep_visible();
            return true;
        }
        if (e->keycode == GUIKEY_ENTER || e->ascii == '\r') {
            if (notif_center_hot == notif_count) {
                notif_clear_all();
                notif_center_layout();
                notif_center_open = false;
                fb_add_damage(notif_center_rect.x - 4, notif_center_rect.y - 4,
                              notif_center_rect.w + 8, notif_center_rect.h + 8);
            }
            return true;
        }
        return false;
    }

    if (e->type == EV_MOUSE_MOVE) {
        bool inside = rect_contains_point(&notif_center_rect, e->x, e->y);
        if (!inside) return false;
        int hit = -1;
        int vis = notif_visible_rows();
        for (int i = 0; i < vis; i++) {
            rect_t r = nc_row_rect(i);
            if (rect_contains_point(&r, e->x, e->y)) { hit = notif_scroll + i; break; }
        }
        if (hit < 0) {
            rect_t clr = nc_clear_rect();
            if (rect_contains_point(&clr, e->x, e->y)) hit = notif_count;
        }
        if (hit >= 0) notif_center_hot = hit;
        return true;
    }

    if (e->type == EV_MOUSE_DOWN) {
        if (!rect_contains_point(&notif_center_rect, e->x, e->y)) {
            notif_center_toggle();      /* outside click dismisses */
            return false;
        }
        int vis = notif_visible_rows();
        for (int i = 0; i < vis; i++) {
            rect_t r = nc_row_rect(i);
            if (rect_contains_point(&r, e->x, e->y)) {
                notif_center_hot = notif_scroll + i;
                return true;
            }
        }
        rect_t clr = nc_clear_rect();
        if (rect_contains_point(&clr, e->x, e->y)) {
            notif_center_hot = notif_count;
            notif_clear_all();
            notif_center_layout();
            notif_center_open = false;
            fb_add_damage(notif_center_rect.x - 4, notif_center_rect.y - 4,
                          notif_center_rect.w + 8, notif_center_rect.h + 8);
            return true;
        }
        return true;
    }

    return false;
}

static void draw_notif_center(uint32_t *bb, int stride) {
    if (!notif_center_open) return;
    rect_t body = notif_center_rect;
    ui_render_panel(bb, stride, &body);

    draw_text_bb(bb, stride, font_bold(), body.x + 12, body.y + 8,
                 "Notifications", TH_TEXT_PRIMARY);
    char sub[40];
    if (notif_count == 0) {
        ui_strcpy(sub, sizeof(sub), "Nothing to show");
    } else {
        ui_strcpy(sub, sizeof(sub), "");
        ui_cat_num(sub, sizeof(sub), (uint64_t)notif_count,
                   notif_count == 1 ? " notification" : " notifications");
    }
    draw_text_bb(bb, stride, font_ui(), body.x + 12, body.y + 26, sub, TH_TEXT_MUTED);
    if (notif_count > NC_VISIBLE) {
        char pos[24];
        ui_strcpy(pos, sizeof(pos), "");
        ui_cat_num(pos, sizeof(pos), (uint64_t)(notif_scroll + 1), "-");
        ui_cat_num(pos, sizeof(pos),
                   (uint64_t)(notif_scroll + notif_visible_rows()), "/");
        ui_cat_num(pos, sizeof(pos), (uint64_t)notif_count, "");
        int pw = text_width(font_ui(), pos);
        draw_text_bb(bb, stride, font_ui(), body.x + body.w - 12 - pw, body.y + 26,
                     pos, TH_TEXT_MUTED);
    }

    int vis = notif_visible_rows();
    for (int i = 0; i < vis; i++) {
        int slot = notif_slot(notif_scroll + i);
        if (slot < 0) continue;
        notif_entry_t *en = &notif_history[slot];
        rect_t r = nc_row_rect(i);
        bool hot = (notif_scroll + i == notif_center_hot);
        draw_round_rect(bb, stride, &r, 6,
                        hot ? TH_SELECTION : TH_SURFACE_ALT, 255);
        draw_round_outline(bb, stride, &r, 6,
                           hot ? TH_ACCENT_PRIMARY : TH_BORDER, 1, 255);
        rect_t bar = { r.x + 4, r.y + 4, 3, r.h - 8 };
        draw_round_rect(bb, stride, &bar, 1, en->accent, 255);
        draw_text_bb(bb, stride, font_bold(), r.x + 12, r.y + 3, en->title,
                     TH_TEXT_PRIMARY);
        draw_text_bb(bb, stride, font_ui(), r.x + 12, r.y + 20, en->msg,
                     TH_TEXT_MUTED);
        int tw = text_width(font_ui(), en->time);
        draw_text_bb(bb, stride, font_ui(), r.x + r.w - 8 - tw, r.y + 3,
                     en->time, TH_TEXT_MUTED);
    }

    if (notif_count == 0) {
        const char *empty = "No notifications yet";
        int ew = text_width(font_ui(), empty);
        draw_text_bb(bb, stride, font_ui(), body.x + (body.w - ew) / 2,
                     body.y + 60, empty, TH_TEXT_MUTED);
    }

    rect_t cl = nc_clear_rect();
    bool cl_hot = (notif_center_hot == notif_count);
    draw_round_rect(bb, stride, &cl, 6, cl_hot ? TH_BTN_HOVER : TH_SURFACE_ALT, 255);
    draw_round_outline(bb, stride, &cl, 6, TH_BORDER, 1, 255);
    draw_text_bb(bb, stride, font_bold(), cl.x + 10, cl.y + 5, "Clear all",
                 TH_TEXT_PRIMARY);

    fb_add_damage(body.x - 4, body.y - 4, body.w + 8, body.h + 8);
}

int desktop_workarea_bottom(void) { return workarea_bottom; }

/* ---- app registry -------------------------------------------------------- */

static void launch_terminal(void)   { term_open_shell(); }
static void launch_browser(void) {
    app_open_browser();
}
static void launch_files(void)      { app_open_files(); }
static void launch_editor(void)     { app_open_editor(); }
static void launch_calculator(void) { app_open_calculator(); }
static void launch_player(void)     { app_open_music(); }
static void launch_settings(void)   { app_open_settings(); }
static void launch_sysinfo(void)    { app_open_sysinfo(); }
static void launch_help(void)       { app_open_help(); }
static void launch_about(void)      { app_open_about(); }

/* Games: one launcher for the whole registry; the name in apps[] selects. */
static void launch_game_snake(void)      { games_launch("Snake"); }
static void launch_game_tetris(void)     { games_launch("Tetris"); }
static void launch_game_2048(void)       { games_launch("2048"); }
static void launch_game_pong(void)       { games_launch("Pong"); }
static void launch_game_breakout(void)   { games_launch("Breakout"); }
static void launch_game_mines(void)      { games_launch("Minesweeper"); }
static void launch_game_tictactoe(void)  { games_launch("Tic-Tac-Toe"); }
static void launch_game_memory(void)     { games_launch("Memory"); }
static void launch_game_sudoku(void)     { games_launch("Sudoku"); }
static void launch_game_solitaire(void)  { games_launch("Solitaire"); }
static void launch_game_flappy(void)     { games_launch("Flappy"); }

/* 16x16 1bpp icons, two bytes per row */
static const uint8_t icon_terminal[32] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0c, 0x00,
    0x18, 0x00, 0x30, 0x00, 0x60, 0x00, 0x60, 0x00,
    0x20, 0x00, 0x10, 0x00, 0x08, 0x00, 0x04, 0x00,
    0x80, 0x3f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};
static const uint8_t icon_browser[32] = {
    0x00, 0x00, 0xe0, 0x07, 0x18, 0x18, 0x24, 0x24,
    0x42, 0x42, 0x99, 0x99, 0x99, 0x99, 0x81, 0x81,
    0x81, 0x81, 0x99, 0x99, 0x99, 0x99, 0x42, 0x42,
    0x24, 0x24, 0x18, 0x18, 0xe0, 0x07, 0x00, 0x00,
};
static const uint8_t icon_files[32] = {
    0x00, 0x00, 0x3c, 0x00, 0x7e, 0x00, 0xc2, 0x3f,
    0x82, 0x7f, 0x02, 0x40, 0x02, 0x40, 0x02, 0x40,
    0x02, 0x40, 0x02, 0x40, 0x02, 0x40, 0x02, 0x40,
    0x02, 0x40, 0xfe, 0x7f, 0xfc, 0x3f, 0x00, 0x00,
};
static const uint8_t icon_editor[32] = {
    0x00, 0x00, 0x3c, 0x00, 0x7e, 0x00, 0x66, 0x3c,
    0x66, 0x7e, 0x66, 0x66, 0x66, 0x66, 0x7e, 0x66,
    0x7e, 0x66, 0x66, 0x7e, 0x66, 0x7e, 0x66, 0x66,
    0x7e, 0x3c, 0x3c, 0x00, 0x00, 0x00, 0x00, 0x00,
};
static const uint8_t icon_calculator[32] = {
    0x00, 0x00, 0xfc, 0x3f, 0xfe, 0x7f, 0x82, 0x41,
    0xba, 0x5d, 0x82, 0x41, 0xaa, 0x55, 0x82, 0x41,
    0xaa, 0x55, 0x82, 0x41, 0xaa, 0x55, 0x82, 0x41,
    0xfe, 0x7f, 0xfc, 0x3f, 0x00, 0x00, 0x00, 0x00,
};
static const uint8_t icon_player[32] = {
    0x00, 0x00, 0x3c, 0x3c, 0x3e, 0x3e, 0x36, 0x36,
    0x36, 0x36, 0x36, 0x36, 0x36, 0x36, 0x76, 0x36,
    0xf6, 0x36, 0xe6, 0x76, 0xc6, 0xe6, 0x00, 0xc6,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};
static const uint8_t icon_settings[32] = {
    0x00, 0x00, 0x80, 0x01, 0xe0, 0x07, 0x38, 0x1c,
    0x3e, 0x7c, 0x4f, 0xf2, 0xc6, 0x63, 0x80, 0x01,
    0x80, 0x01, 0xc6, 0x63, 0x4f, 0xf2, 0x3e, 0x7c,
    0x38, 0x1c, 0xe0, 0x07, 0x80, 0x01, 0x00, 0x00,
};
static const uint8_t icon_monitor[32] = {
    0x00, 0x00, 0xfc, 0x3f, 0xfe, 0x7f, 0x02, 0x40,
    0x02, 0x40, 0x02, 0x40, 0x02, 0x40, 0x02, 0x40,
    0x02, 0x40, 0x02, 0x40, 0x02, 0x40, 0xfe, 0x7f,
    0x80, 0x01, 0xe0, 0x07, 0xe0, 0x07, 0x00, 0x00,
};
static const uint8_t icon_help[32] = {
    0x00, 0x00, 0xe0, 0x07, 0x38, 0x1c, 0x0c, 0x30,
    0xc4, 0x21, 0x46, 0x62, 0x02, 0x46, 0x02, 0x42,
    0x82, 0x43, 0x02, 0x40, 0x06, 0x60, 0x84, 0x21,
    0x0c, 0x30, 0x38, 0x1c, 0xe0, 0x07, 0x00, 0x00,
};
static const uint8_t icon_about[32] = {
    0x00, 0x00, 0xe0, 0x07, 0x38, 0x1c, 0x0c, 0x30,
    0x04, 0x20, 0x86, 0x61, 0x02, 0x40, 0x02, 0x40,
    0x82, 0x41, 0x82, 0x41, 0x86, 0x61, 0x04, 0x20,
    0x0c, 0x30, 0x38, 0x1c, 0xe0, 0x07, 0x00, 0x00,
};

static app_entry_t apps[] = {
    { "Terminal",   "Interactive shell",          launch_terminal,   icon_terminal,   "/bin/sh" },
    { "Browser",    "NetSurf web browser",      launch_browser,    icon_browser,    NULL },
    { "Files",      "Disk & storage manager",     launch_files,      icon_files,      NULL },
    { "Editor",     "Text editor & notepad",      launch_editor,     icon_editor,     NULL },
    { "Calculator", "Interactive calculator",    launch_calculator, icon_calculator, NULL },
    { "Music",      "Sound studio & player",      launch_player,     icon_player,     NULL },
    { "Settings",   "Display, DPI & control",     launch_settings,   icon_settings,   NULL },
    { "System",     "Processes & memory",         launch_sysinfo,    icon_monitor,    "/bin/ps" },
    { "Help",       "Shortcuts & guidance",      launch_help,       icon_help,       "/bin/help" },
    { "About",      "MyOS architecture",         launch_about,      icon_about,      NULL },
    { "Screenshot", "Save the screen as a PPM",  app_open_screenshot, icon_about,    NULL },
    { "Notes",      "Notes kept under /home",    app_open_notes,    icon_editor,     NULL },
    { "Disk",       "Storage usage per folder",  app_open_diskusage, icon_files,     NULL },
    { "Packages",   "Package manager",           app_open_packagemanager, icon_settings, NULL },
    { "Images",     "Picture viewer",            app_open_imageviewer, icon_editor,  NULL },
    { "Calendar",   "Dates & events",            app_open_calendar,    icon_editor,  NULL },
    { "Network",    "Connections & status",      app_open_network,     icon_browser, NULL },
    { "Power",      "Battery & charging",        app_open_power,       icon_settings, NULL },
    { "Server",     "Services & HTTP server",    app_open_server_mgr,  icon_monitor,  NULL },
    { "Video",      "Video & GIF player",        app_open_video,       icon_player,   NULL },
    { "Archive",    "tar / gz / zip / rle",      app_open_archive,     icon_files,    NULL },
    { "Camera",     "Live camera & snapshots",   app_open_camera,      icon_about,    NULL },
    /* Phase 5 games (Games category in the Start menu) */
    { "Snake",       "Game - arcade snake",         launch_game_snake,      icon_about,    NULL },
    { "Tetris",      "Game - falling blocks",       launch_game_tetris,     icon_about,    NULL },
    { "2048",        "Game - number merge",         launch_game_2048,       icon_about,    NULL },
    { "Pong",        "Game - classic paddle",       launch_game_pong,       icon_about,    NULL },
    { "Breakout",    "Game - brick breaker",        launch_game_breakout,   icon_about,    NULL },
    { "Minesweeper", "Game - mine field",           launch_game_mines,      icon_about,    NULL },
    { "Tic-Tac-Toe", "Game - vs simple AI",         launch_game_tictactoe,  icon_about,    NULL },
    { "Memory",      "Game - match pairs",          launch_game_memory,     icon_about,    NULL },
    { "Sudoku",      "Game - number puzzle",        launch_game_sudoku,     icon_about,    NULL },
    { "Solitaire",   "Game - Klondike cards",       launch_game_solitaire,  icon_about,    NULL },
    { "Flappy",      "Game - tap to fly",           launch_game_flappy,     icon_about,    NULL },
};

#define APP_COUNT ((int)ARRAY_SIZE(apps))

int desktop_app_count(void) { return APP_COUNT; }

const app_entry_t *desktop_app_at(int i) {
    if (i < 0 || i >= APP_COUNT) return NULL;
    return &apps[i];
}

/* A launch only needs the dock's running indicator refreshed; the Start-menu
 * row handler closes the menu itself and the new window damages its own rect.
 * (A full desktop_invalidate() here forced a wallpaper regeneration and a
 * full-screen LFB copy on every launch — the visible launch hitch.) */
static void desktop_after_launch(void) {
    fb_add_damage(dock_x - 6, dock_y - 6, dock_w + 12, dock_h + 12);
}

/* Case-insensitive substring test so launch names don't have to match the
 * table's capitalisation ("MyOS Terminal" vs "Terminal"). */
static bool app_name_matches(const char *app_name, const char *want) {
    if (!app_name || !want) return false;
    for (const char *a = app_name; *a; a++) {
        const char *p = a, *q = want;
        while (*p && *q) {
            char pc = (*p >= 'A' && *p <= 'Z') ? (char)(*p + 32) : *p;
            char qc = (*q >= 'A' && *q <= 'Z') ? (char)(*q + 32) : *q;
            if (pc != qc) break;
            p++; q++;
        }
        if (!*q) return true;
    }
    return false;
}

bool desktop_launch(const char *name) {
    if (!name) return false;
    kprintf("[DBG] launch %s\n", name);
    for (int i = 0; i < APP_COUNT; i++) {
        if (strcmp(apps[i].name, name) == 0) {
            apps[i].launch();
            desktop_after_launch();
            return true;
        }
    }
    /* Substring pass: dock labels, the debug console and user typing all
     * reach this with names that only approximate the table. */
    for (int i = 0; i < APP_COUNT; i++) {
        if (app_name_matches(apps[i].name, name)) {
            apps[i].launch();
            desktop_after_launch();
            return true;
        }
    }
    if (strcmp(name, "tor") == 0 || strcmp(name, "Tor") == 0 ||
        strcmp(name, "Browser") == 0 || strcmp(name, "browser") == 0) {
        launch_browser();
        desktop_after_launch();
        return true;
    }
    if (strcmp(name, "terminal") == 0 || strcmp(name, "sh") == 0 || strcmp(name, "shell") == 0) {
        launch_terminal();
        desktop_after_launch();
        return true;
    }
    if (strcmp(name, "files") == 0 || strcmp(name, "storage") == 0 ||
        strcmp(name, "novafs") == 0 || strcmp(name, "packages") == 0 ||
        strcmp(name, "apt") == 0) {
        launch_files();
        desktop_after_launch();
        return true;
    }
    if (strcmp(name, "calc") == 0 || strcmp(name, "calculator") == 0) {
        launch_calculator();
        desktop_after_launch();
        return true;
    }
    if (strcmp(name, "editor") == 0 || strcmp(name, "notepad") == 0 || strcmp(name, "edit") == 0) {
        launch_editor();
        desktop_after_launch();
        return true;
    }
    if (strcmp(name, "music") == 0 || strcmp(name, "player") == 0 || strcmp(name, "sound") == 0) {
        launch_player();
        desktop_after_launch();
        return true;
    }
    if (strcmp(name, "settings") == 0 || strcmp(name, "control") == 0) {
        launch_settings();
        desktop_after_launch();
        return true;
    }
    if (strcmp(name, "sysinfo") == 0 || strcmp(name, "system") == 0) {
        launch_sysinfo();
        desktop_after_launch();
        return true;
    }
    if (strcmp(name, "calendar") == 0 || strcmp(name, "Calendar") == 0 || strcmp(name, "cal") == 0) {
        app_open_calendar();
        desktop_after_launch();
        return true;
    }
    if (strcmp(name, "network") == 0 || strcmp(name, "Network") == 0 || strcmp(name, "net") == 0 || strcmp(name, "wifi") == 0) {
        app_open_network();
        desktop_after_launch();
        return true;
    }
    if (strcmp(name, "power") == 0 || strcmp(name, "Power") == 0 || strcmp(name, "battery") == 0) {
        app_open_power();
        desktop_after_launch();
        return true;
    }
    return false;
}

/* ---- wallpaper ----------------------------------------------------------- */

static surface_t *wallpaper_surf;
uint32_t desktop_wallpaper_epoch;   /* bumped on every wallpaper repaint */

/* The full-screen wallpaper surface costs 5.8 MB of ARGB at 1600x900 — far
 * too much to take from the 16 MB kernel heap (the browser's page parser
 * then fails with "Out of memory"). Back it with PMM pages mapped at a
 * fixed high virtual slot, exactly like the framebuffer's back buffer. */
#define WALLPAPER_VA 0xE8000000ULL   /* LFB 0xE0000000, back buffer 0xE4000000 */
static surface_t wallpaper_storage;
static bool      wallpaper_storage_ready;
static uint64_t  wallpaper_phys;
static uint32_t  wallpaper_pages;

static bool wallpaper_storage_alloc(int w, int h) {
    if (wallpaper_storage_ready && wallpaper_storage.w >= w &&
        wallpaper_storage.h >= h)
        return true;                        /* existing run still fits */
    if (wallpaper_phys) {                   /* mode grew: release old run */
        for (uint32_t i = 0; i < wallpaper_pages; i++)
            pmm_free_page(wallpaper_phys + (uint64_t)i * PAGE_SIZE);
        wallpaper_phys = 0;
        wallpaper_storage_ready = false;
        wallpaper_surf = NULL;
    }
    wallpaper_pages = ((uint32_t)w * (uint32_t)h * 4 + PAGE_SIZE - 1) / PAGE_SIZE;
    wallpaper_phys = pmm_alloc_contiguous(wallpaper_pages);
    if (!wallpaper_phys) return false;
    for (uint32_t i = 0; i < wallpaper_pages; i++)
        paging_map(WALLPAPER_VA + (uint64_t)i * PAGE_SIZE,
                   wallpaper_phys + (uint64_t)i * PAGE_SIZE,
                   PAGE_PRESENT | PAGE_WRITE);
    wallpaper_storage_ready = true;
    return true;
}
static int current_theme_id = 0;

void desktop_set_theme(const char *name) {
    if (!name) return;
    if (strcmp(name, "emerald") == 0) current_theme_id = 1;
    else if (strcmp(name, "amber") == 0) current_theme_id = 2;
    else if (strcmp(name, "cyberpunk") == 0) current_theme_id = 3;
    else current_theme_id = 0;
    wallpaper_done = false;
    wm_invalidate_all();
}

/* Alpine mountain profile calculation. Smoothstep between anchor heights:
 * the old per-column modulo jitter made the ridge a saw-tooth that read as
 * broken pixels against the sky gradient. */
static int mountain_profile(int x) {
    /* 12 anchor heights across the screen width */
    static const int anchors[13] = {
        370, 310, 350, 280, 340, 250, 320, 270, 330, 290, 350, 320, 360
    };
    int seg = (x * 12) / (scr_w > 0 ? scr_w : 1024);
    if (seg < 0) seg = 0;
    if (seg > 11) seg = 11;
    int seg_w = scr_w / 12;
    if (seg_w <= 0) seg_w = 1;
    int rem = x - seg * seg_w;
    if (rem < 0) rem = 0;
    int y0 = anchors[seg];
    int y1 = anchors[seg + 1];
    /* smoothstep t = 3t^2 - 2t^3, *1024 fixed point */
    int t1024 = (rem * 1024) / seg_w;
    int ss = (3 * t1024 * t1024 - 2 * t1024 * t1024 * t1024 / 1024) / (1024 * 1024);
    return y0 + ((y1 - y0) * ss) / 1024;
}

/* Blend one radial glow orb. Only the orb's bounding box is touched: pixels
 * outside the radius were no-ops in the old full-screen pass, so restricting
 * the loop is visually identical but avoids a read-modify-write over the whole
 * sky region per orb. */
static void apply_orb(uint32_t *p, int stride, int w, int water_y,
                      int cx, int cy, int rad, int ar, int ag, int ab) {
    int rad2 = rad * rad;
    int y0 = cy - rad; if (y0 < 0) y0 = 0;
    int y1 = cy + rad; if (y1 > water_y - 1) y1 = water_y - 1;
    int x0 = cx - rad; if (x0 < 0) x0 = 0;
    int x1 = cx + rad; if (x1 > w - 1) x1 = w - 1;
    for (int y = y0; y <= y1; y++) {
        int dy = y - cy, dy_sq = dy * dy;
        uint32_t *row = p + (size_t)y * (size_t)stride;
        for (int x = x0; x <= x1; x++) {
            int dx = x - cx;
            int d = dx * dx + dy_sq;
            if (d >= rad2) continue;
            uint32_t cur = row[x];
            uint32_t factor = 255 - (uint32_t)(d * 255 / rad2);
            uint32_t t = (factor * factor) / 255;
            uint32_t cr = ((cur >> 16) & 0xFF) + (uint32_t)(ar * t) / 255;
            uint32_t cg = ((cur >> 8) & 0xFF) + (uint32_t)(ag * t) / 255;
            uint32_t cb = (cur & 0xFF) + (uint32_t)(ab * t) / 255;
            if (cr > 255) cr = 255;
            if (cg > 255) cg = 255;
            if (cb > 255) cb = 255;
            row[x] = (cr << 16) | (cg << 8) | cb;
        }
    }
}

static int g_wallpaper_style = 0;

int desktop_get_wallpaper_style(void) {
    return g_wallpaper_style;
}

void desktop_set_wallpaper_style(int style) {
    if (style < 0) style = 0;
    if (style > 4) style = 4;
    if (g_wallpaper_style != style) {
        g_wallpaper_style = style;
        wallpaper_done = false;
        fb_add_damage(0, 0, scr_w, scr_h);
    }
}

static void draw_wallpaper(void) {
    if (scr_w <= 0 || scr_h <= 0) {
        static bool warned_zero;
        if (!warned_zero) {
            warned_zero = true;
            kprintf("[WALLPAPER] screen size is %dx%d; skipping paint\n", scr_w, scr_h);
        }
        return;
    }
    if (!wallpaper_surf) {
        if (wallpaper_storage_alloc(scr_w, scr_h)) {
            wallpaper_storage.pixels = (uint32_t *)(uintptr_t)WALLPAPER_VA;
            wallpaper_storage.w = scr_w;
            wallpaper_storage.h = scr_h;
            wallpaper_storage.pitch = scr_w * 4;
            wallpaper_surf = &wallpaper_storage;
        } else {
            wallpaper_surf = surface_create(scr_w, scr_h);   /* heap fallback */
        }
        if (!wallpaper_surf) return;
    }
    surface_t *s = wallpaper_surf;
    uint32_t *p = s->pixels;
    int stride = s->pitch / 4;

    /* Wallpaper style 0: baked wallpaper.png (640x360 RGB565 upscaled once
     * into wallpaper_surf cache with subtle dark scrim for icon readability). */
    if (g_wallpaper_style == 0) {
        int dim = ui_theme_is_dark() ? g_wallpaper_dim : 0;
        myos_wp_render(p, stride, scr_w, scr_h, dim);
        wallpaper_done = true;
        desktop_wallpaper_epoch++;
        return;
    }

    /* Wallpaper style 1: pure matte black (#050507) with centered baked logo. */
    if (g_wallpaper_style == 1) {
        uint32_t bg = ui_theme_is_dark() ? 0x050507u : 0xF4F3F1u;
        for (int y = 0; y < scr_h; y++) {
            uint32_t *row = p + (size_t)y * (size_t)stride;
            for (int x = 0; x < scr_w; x++) row[x] = bg;
        }
        int sz = 144;
        gfx_draw_app_icon(p, stride, scr_w, scr_h,
                          (scr_w - sz) / 2, (scr_h - sz) / 2 - 12,
                          sz, GFX_ICON_MYOS);
        wallpaper_done = true;
        desktop_wallpaper_epoch++;
        return;
    }

    int water_y = (scr_h * 55) / 100;
    int moon_cx = (scr_w * 28) / 100;
    int moon_cy = (scr_h * 18) / 100;
    int moon_rad = 22;

    /* 1. Sky Gradient: Deep cosmic sapphire into luminous midnight violet */
    for (int y = 0; y < water_y; y++) {
        uint32_t t = (uint32_t)((uint64_t)y * 255 / (uint64_t)water_y);
        uint32_t r = 6 + (20 * t) / 255;
        uint32_t g = 8 + (28 * t) / 255;
        uint32_t b = 24 + (58 * t) / 255;
        if (current_theme_id == 1) { /* emerald */
            g += (45 * t) / 255; b -= (8 * t) / 255;
        } else if (current_theme_id == 2) { /* amber */
            r += (55 * t) / 255; g += (25 * t) / 255; b -= (10 * t) / 255;
        } else if (current_theme_id == 3) { /* cyberpunk */
            r += (42 * t) / 255; b += (36 * t) / 255;
        }
        uint32_t c = (r << 16) | (g << 8) | b;
        uint32_t *row = p + (size_t)y * (size_t)stride;
        for (int x = 0; x < scr_w; x++) row[x] = c;
    }

    /* 2. Ambient nebula orbs, tinted per wallpaper theme so the sky reads as
     * one designed palette instead of one fixed violet (still bounded to
     * their circles, so the sky gradient cost is unchanged). */
    int orb1_cx = (scr_w * 76) / 100;
    int orb1_cy = (scr_h * 24) / 100;
    int orb1_rad = 145;

    int orb2_cx = (scr_w * 22) / 100;
    int orb2_cy = (scr_h * 48) / 100;
    int orb2_rad = 135;

    int o1r, o1g, o1b, o2r, o2g, o2b;
    switch (current_theme_id) {
        case 1:  o1r = 30;  o1g = 120; o1b = 90;  o2r = 20;  o2g = 140; o2b = 130; break; /* emerald   */
        case 2:  o1r = 200; o1g = 110; o1b = 30;  o2r = 170; o2g = 80;  o2b = 40;  break; /* amber     */
        case 3:  o1r = 190; o1g = 30;  o1b = 140; o2r = 30;  o2g = 120; o2b = 200; break; /* cyberpunk */
        default: o1r = 135; o1g = 35;  o1b = 160; o2r = 25;  o2g = 125; o2b = 170; break; /* midnight  */
    }
    apply_orb(p, stride, scr_w, water_y, orb1_cx, orb1_cy, orb1_rad, o1r, o1g, o1b);
    apply_orb(p, stride, scr_w, water_y, orb2_cx, orb2_cy, orb2_rad, o2r, o2g, o2b);

    /* 2. Moon & Celestial Aura */
    int aura_rad = 85;
    int aura_rad2 = aura_rad * aura_rad;
    int moon_rad2 = moon_rad * moon_rad;
    for (int dy = -aura_rad; dy <= aura_rad; dy++) {
        int y = moon_cy + dy;
        if (y < 0 || y >= water_y) continue;
        uint32_t *row = p + (size_t)y * (size_t)stride;
        for (int dx = -aura_rad; dx <= aura_rad; dx++) {
            int x = moon_cx + dx;
            if (x < 0 || x >= scr_w) continue;
            int d2 = dx * dx + dy * dy;
            if (d2 <= moon_rad2) {
                /* Radiant Lunar disc, AA edge: blend the outer ring */
                int dist = 0;
                for (int g = moon_rad; g > 0; g--) {
                    if (g * g <= d2) { dist = g; break; }
                    if (g == 1) { dist = 1; break; }
                }
                if (moon_rad - dist >= 1) {
                    row[x] = RGB(255, 255, 255);
                } else {
                    /* sub-pixel rim blend */
                    uint32_t cur = row[x];
                    uint32_t a = (uint32_t)((moon_rad - dist + 1) * 128);
                    if (a > 255) a = 255;
                    uint32_t rr = ((cur >> 16) & 0xFF) * (255 - a) + 255 * a;
                    uint32_t rg = ((cur >> 8) & 0xFF) * (255 - a) + 240 * a;
                    uint32_t rb = (cur & 0xFF) * (255 - a) + 255 * a;
                    row[x] = (rr / 255 << 16) | (rg / 255 << 8) | (rb / 255);
                }
            } else if (d2 <= aura_rad2) {
                /* Atmospheric soft nebula glow */
                uint32_t factor = 255 - (d2 * 255 / aura_rad2);
                uint32_t t = (factor * factor) / 255;
                uint32_t cur = row[x];
                uint32_t cr = (cur >> 16) & 0xFF;
                uint32_t cg = (cur >> 8) & 0xFF;
                uint32_t cb = cur & 0xFF;
                cr += (45 * t) / 255;
                cg += (65 * t) / 255;
                cb += (95 * t) / 255;
                if (cr > 255) cr = 255;
                if (cg > 255) cg = 255;
                if (cb > 255) cb = 255;
                row[x] = (cr << 16) | (cg << 8) | cb;
            }
        }
    }

    /* 3. Starfield in the night sky */
    for (int i = 0; i < 150; i++) {
        int sx = (i * 211 + 53) % scr_w;
        int sy = (i * 137 + 29) % (water_y - 20);
        int ddx = sx - moon_cx, ddy = sy - moon_cy;
        if (ddx * ddx + ddy * ddy < aura_rad2) continue; /* Don't overwrite moon */

        uint32_t sc = (i % 7 == 0) ? RGB(255, 255, 255) :
                      ((i % 3 == 0) ? RGB(200, 225, 255) : RGB(140, 175, 220));
        p[(size_t)sy * (size_t)stride + sx] = sc;
        /* Twinkling 4-point cross glint for select bright stars */
        if (i % 12 == 0) {
            if (sx > 0) p[(size_t)sy * (size_t)stride + sx - 1] = RGB(160, 200, 245);
            if (sx < scr_w - 1) p[(size_t)sy * (size_t)stride + sx + 1] = RGB(160, 200, 245);
            if (sy > 0) p[(size_t)(sy - 1) * (size_t)stride + sx] = RGB(160, 200, 245);
            if (sy < water_y - 1) p[(size_t)(sy + 1) * (size_t)stride + sx] = RGB(160, 200, 245);
        }
    }

    /* 4. Alpine Mountain Ridge & Body */
    for (int x = 0; x < scr_w; x++) {
        int my = mountain_profile(x);
        if (my >= water_y) my = water_y - 1;

        /* Crest rim highlight, feathered one row into the sky */
        for (int y = my - 2; y < my + 3; y++) {
            if (y < 0 || y >= water_y) continue;
            uint32_t a = (y == my) ? 255
                       : (y == my - 1 || y == my + 1) ? 120 : 50;
            color_t rim = (y == my) ? RGB(75, 170, 235) : RGB(130, 95, 215);
            uint32_t cur = p[(size_t)y * (size_t)stride + x];
            uint32_t rr = ((cur >> 16) & 0xFF) * (255 - a) + ((rim >> 16) & 0xFF) * a;
            uint32_t rg = ((cur >> 8) & 0xFF) * (255 - a) + ((rim >> 8) & 0xFF) * a;
            uint32_t rb = (cur & 0xFF) * (255 - a) + (rim & 0xFF) * a;
            p[(size_t)y * (size_t)stride + x] =
                ((rr / 255) << 16) | ((rg / 255) << 8) | (rb / 255);
        }

        /* Granite mountain body gradient down to water */
        for (int y = my + 3; y < water_y; y++) {
            uint32_t t = (uint32_t)((uint64_t)(y - my) * 255 / (uint64_t)(water_y - my));
            uint32_t mr = 8 + (6 * t) / 255;
            uint32_t mg = 12 + (8 * t) / 255;
            uint32_t mb = 22 + (12 * t) / 255;
            p[(size_t)y * (size_t)stride + x] = (mr << 16) | (mg << 8) | mb;
        }
    }

    /* Horizon glow: a short vertical gradient where the ridge meets the lake so
     * the waterline reads as light on water instead of a hard cut. One bounded
     * pass over ~26 rows - the wallpaper is still drawn only when it changes. */
    {
        int gr = 200, gg = 220, gb = 255;
        if (current_theme_id == 2) { gr = 255; gg = 214; gb = 160; }  /* amber: warm */
        int glow_h = 26;
        int gy0 = water_y - glow_h;
        if (gy0 < 0) gy0 = 0;
        for (int y = gy0; y < water_y; y++) {
            uint32_t a = (uint32_t)((y - gy0) * 90 / glow_h);   /* 0 → horizon */
            uint32_t *row = p + (size_t)y * (size_t)stride;
            for (int x = 0; x < scr_w; x++) {
                uint32_t cur = row[x];
                uint32_t rr = ((cur >> 16) & 0xFF) * (255 - a) + (uint32_t)gr * a;
                uint32_t rg = ((cur >> 8) & 0xFF) * (255 - a) + (uint32_t)gg * a;
                uint32_t rb = (cur & 0xFF) * (255 - a) + (uint32_t)gb * a;
                row[x] = ((rr / 255) << 16) | ((rg / 255) << 8) | (rb / 255);
            }
        }
    }

    /* 5. Alpine Lake with Moon & Mountain Reflection */
    for (int y = water_y; y < scr_h; y++) {
        int dy = y - water_y;
        int ref_y = water_y - 1 - (dy * 7) / 10;
        if (ref_y < 0) ref_y = 0;

        /* Smooth horizontal wave: one period per 160px, triangle wave. */
        int wave_dx = (((y * 2) % 160) < 80) ? (((y * 2) % 160) / 20) - 2
                                             : ((160 - ((y * 2) % 160)) / 20) - 2;
        uint32_t *row = p + (size_t)y * (size_t)stride;
        uint32_t *rrow = p + (size_t)ref_y * (size_t)stride;
        for (int x = 0; x < scr_w; x++) {
            int rx = x + wave_dx;
            if (rx < 0) rx = 0;
            if (rx >= scr_w) rx = scr_w - 1;

            uint32_t ref_c = rrow[rx];
            uint32_t rr = (ref_c >> 16) & 0xFF;
            uint32_t rg = (ref_c >> 8) & 0xFF;
            uint32_t rb = ref_c & 0xFF;

            /* Attenuate reflection and blend with deep lake water */
            rr = (rr * 140) / 255 + 4;
            rg = (rg * 150) / 255 + 8;
            rb = (rb * 170) / 255 + 18;

            /* Moon vertical shimmer column: smooth triangle band, no
             * per-pixel flicker. */
            int mdx = x - moon_cx;
            if (mdx < 0) mdx = -mdx;
            if (mdx < 42) {
                int ph = (x * 3 + y * 7) % 96;
                int tri = (ph < 48) ? ph : (96 - ph);      /* 0..48..0 */
                int shim = (42 - mdx) * tri / 48;
                rr += (shim * 70) / 255;
                rg += (shim * 95) / 255;
                rb += (shim * 130) / 255;
            }

            if (rr > 255) rr = 255;
            if (rg > 255) rg = 255;
            if (rb > 255) rb = 255;
            row[x] = (rr << 16) | (rg << 8) | rb;
        }
    }

    wallpaper_done = true;
    desktop_wallpaper_epoch++;
}

static void blit_wallpaper(uint32_t *bb, int stride) {
    if (!wallpaper_surf) return;
    blit_copy_offset(bb, stride * 4, 0, 0,
                     wallpaper_surf->pixels, wallpaper_surf->pitch, 0, 0,
                     scr_w, scr_h);
}

/* Repaint the wallpaper into an arbitrary back buffer (used by the login
 * screen when its full-screen cache is unavailable). */
void desktop_paint_wallpaper(uint32_t *bb, int stride) {
    blit_wallpaper(bb, stride);
}

/* ---- drawing helpers on the back buffer ---------------------------------- */

static inline void px(uint32_t *bb, int stride, int x, int y, color_t c) {
    if (x < 0 || y < 0 || x >= scr_w || y >= scr_h) return;
    bb[(size_t)y * (size_t)stride + x] = c;
}

static void draw_rect_aa(uint32_t *bb, int stride, const rect_t *r, color_t c,
                         int alpha) {
    if (r->w <= 0 || r->h <= 0) return;
    if (alpha >= 255) {
        for (int y = r->y; y < r->y + r->h; y++)
            for (int x = r->x; x < r->x + r->w; x++) px(bb, stride, x, y, c);
        return;
    }
    for (int y = r->y; y < r->y + r->h; y++) {
        for (int x = r->x; x < r->x + r->w; x++) {
            if (x < 0 || y < 0 || x >= scr_w || y >= scr_h) continue;
            uint32_t d = bb[(size_t)y * (size_t)stride + x];
            uint32_t r0 = ((d >> 16) & 0xFF) + ((((c >> 16) & 0xFF) - ((d >> 16) & 0xFF)) * alpha) / 255;
            uint32_t g0 = ((d >> 8) & 0xFF) + ((((c >> 8) & 0xFF) - ((d >> 8) & 0xFF)) * alpha) / 255;
            uint32_t b0 = (d & 0xFF) + (((c & 0xFF) - (d & 0xFF)) * alpha) / 255;
            bb[(size_t)y * (size_t)stride + x] = (r0 << 16) | (g0 << 8) | b0;
        }
    }
}

static void draw_round_rect(uint32_t *bb, int stride, const rect_t *r, int radius,
                            color_t c, int alpha) {
    if (r->w <= 0 || r->h <= 0) return;
    if (radius * 2 > r->w) radius = r->w / 2;
    if (radius * 2 > r->h) radius = r->h / 2;
    rect_t body = { r->x, r->y + radius, r->w, r->h - radius * 2 };
    draw_rect_aa(bb, stride, &body, c, alpha);
    rect_t top = { r->x + radius, r->y, r->w - radius * 2, radius };
    draw_rect_aa(bb, stride, &top, c, alpha);
    rect_t bot = { r->x + radius, r->y + r->h - radius, r->w - radius * 2, radius };
    draw_rect_aa(bb, stride, &bot, c, alpha);
    int r4 = radius * 4;
    int r4_sq = r4 * r4;
    int corners[4][2] = {
        { r->x + radius, r->y + radius },
        { r->x + r->w - radius - 1, r->y + radius },
        { r->x + radius, r->y + r->h - radius - 1 },
        { r->x + r->w - radius - 1, r->y + r->h - radius - 1 },
    };
    for (int k = 0; k < 4; k++) {
        int cx = corners[k][0], cy = corners[k][1];
        for (int dy = 0; dy < radius; dy++) {
            for (int dx = 0; dx < radius; dx++) {
                int x = (k & 1) ? (cx + dx) : (cx - radius + 1 + dx);
                int y = (k & 2) ? (cy + dy) : (cy - radius + 1 + dy);
                if (x < 0 || y < 0 || x >= scr_w || y >= scr_h) continue;

                int sx = (x - cx) * 4;
                int sy = (y - cy) * 4;
                int cov = 0;
                if ((sx + 1) * (sx + 1) + (sy + 1) * (sy + 1) <= r4_sq) cov++;
                if ((sx + 3) * (sx + 3) + (sy + 1) * (sy + 1) <= r4_sq) cov++;
                if ((sx + 1) * (sx + 1) + (sy + 3) * (sy + 3) <= r4_sq) cov++;
                if ((sx + 3) * (sx + 3) + (sy + 3) * (sy + 3) <= r4_sq) cov++;
                if (cov == 0) continue;

                int eff_alpha = (alpha * cov) / 4;
                if (eff_alpha >= 255) {
                    px(bb, stride, x, y, c);
                } else {
                    uint32_t d = bb[(size_t)y * (size_t)stride + x];
                    uint32_t r0 = ((d >> 16) & 0xFF) + ((((c >> 16) & 0xFF) - ((d >> 16) & 0xFF)) * eff_alpha) / 255;
                    uint32_t g0 = ((d >> 8) & 0xFF) + ((((c >> 8) & 0xFF) - ((d >> 8) & 0xFF)) * eff_alpha) / 255;
                    uint32_t b0 = (d & 0xFF) + (((c & 0xFF) - (d & 0xFF)) * eff_alpha) / 255;
                    bb[(size_t)y * (size_t)stride + x] = (r0 << 16) | (g0 << 8) | b0;
                }
            }
        }
    }
}

static void draw_round_outline(uint32_t *bb, int stride, const rect_t *r, int radius,
                               color_t c, int thickness, int alpha) {
    if (r->w <= 0 || r->h <= 0 || thickness <= 0) return;
    if (radius * 2 > r->w) radius = r->w / 2;
    if (radius * 2 > r->h) radius = r->h / 2;
    rect_t top = { r->x + radius, r->y, r->w - radius * 2, thickness };
    draw_rect_aa(bb, stride, &top, c, alpha);
    rect_t bot = { r->x + radius, r->y + r->h - thickness, r->w - radius * 2, thickness };
    draw_rect_aa(bb, stride, &bot, c, alpha);
    rect_t lft = { r->x, r->y + radius, thickness, r->h - radius * 2 };
    draw_rect_aa(bb, stride, &lft, c, alpha);
    rect_t rgt = { r->x + r->w - thickness, r->y + radius, thickness, r->h - radius * 2 };
    draw_rect_aa(bb, stride, &rgt, c, alpha);
    int ro = radius * radius;
    int inner = radius - thickness;
    int ri = inner > 0 ? inner * inner : 0;
    for (int q = 0; q < 4; q++) {
        int sx = (q & 1) ? 1 : -1, sy = (q & 2) ? 1 : -1;
        int cx = (q & 1) ? (r->x + r->w - radius - 1) : (r->x + radius);
        int cy = (q & 2) ? (r->y + r->h - radius - 1) : (r->y + radius);
        for (int dy = 0; dy <= radius; dy++) {
            for (int dx = 0; dx <= radius; dx++) {
                int d2 = dx * dx + dy * dy;
                if (d2 > ro || d2 < ri) continue;
                for (int t = 0; t < thickness; t++) {
                    int px_x = cx + sx * (dx - t);
                    int px_y = cy + sy * (dy - t);
                    if (px_x < 0 || px_y < 0 || px_x >= scr_w || px_y >= scr_h) continue;
                    px(bb, stride, px_x, px_y, c);
                }
            }
        }
    }
}

static void draw_text_bb(uint32_t *bb, int stride, const baked_font_t *f,
                         int x, int y, const char *str, color_t c) {
    text_draw_bb(bb, stride, f, x, y, str, c);
}

/* ---- clock & date -------------------------------------------------------- */

static const char *month_names[12] = {
    "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
};

void desktop_format_clock(char *buf, int len, bool with_seconds) {
    datetime_t t;
    rtc_get_time(&t);
    /* Add IST offset (UTC+5:30 = 330 minutes) */
    int total_minutes = t.hour * 60 + t.minute + 330;
    t.hour = (total_minutes / 60) % 24;
    t.minute = total_minutes % 60;
    const char *mname = (t.month >= 1 && t.month <= 12) ? month_names[t.month - 1] : "Oct";
    uint32_t day_val = (t.day >= 1 && t.day <= 31) ? t.day : 11;
    if (with_seconds) {
        snprintf(buf, len, "%02u:%02u:%02u  •  %s %u", t.hour, t.minute, t.second, mname, day_val);
    } else {
        snprintf(buf, len, "%02u:%02u  •  %s %u", t.hour, t.minute, mname, day_val);
    }
}

/* ---- App tiles for menus and launchers ----------------------------------- */

/* Tile gradients behind each baked icon, matching apps[] order. The artwork
 * covers most of the card; these only show through transparent corners. */
static const struct { uint32_t top, bot, border; } tile_grad[BAKED_ICON_COUNT] = {
    { RGB(0x1E,0x24,0x2F), RGB(0x10,0x14,0x1C), RGB(0x38,0x44,0x56) }, /* Terminal   */
    { RGB(0x1A,0x8A,0xCC), RGB(0x0E,0x4B,0x80), RGB(0x40,0xB5,0xF5) }, /* Browser    */
    { RGB(0x2B,0x7E,0xF5), RGB(0x18,0x54,0xBA), RGB(0x5E,0x9D,0xF8) }, /* Files      */
    { RGB(0x0E,0x7C,0x86), RGB(0x06,0x4A,0x52), RGB(0x2F,0xB8,0xC6) }, /* Editor     */
    { RGB(0xF0,0xAC,0x2E), RGB(0xB8,0x74,0x12), RGB(0xFA,0xC4,0x5A) }, /* Calculator */
    { RGB(0xE0,0x55,0x9D), RGB(0x8A,0x2A,0x66), RGB(0xF5,0x82,0xBE) }, /* Music      */
    { RGB(0x35,0x45,0x5E), RGB(0x1C,0x26,0x37), RGB(0x5A,0x73,0x9C) }, /* Settings   */
    { RGB(0x2E,0xB0,0x55), RGB(0x1A,0x72,0x33), RGB(0x4C,0xD2,0x76) }, /* System     */
    { RGB(0x5E,0x6F,0xE0), RGB(0x33,0x3F,0x9A), RGB(0x8C,0x97,0xF2) }, /* Help       */
    { RGB(0x94,0x5E,0xFA), RGB(0x64,0x31,0xC4), RGB(0xAF,0x83,0xFB) }, /* About      */
    { RGB(0x22,0xA7,0xC4), RGB(0x0E,0x63,0x76), RGB(0x4F,0xD2,0xEA) }, /* Screenshot */
    { RGB(0xE8,0xB9,0x3A), RGB(0xA9,0x7C,0x14), RGB(0xF7,0xD5,0x76) }, /* Notes      */
    { RGB(0x4A,0x6F,0xA5), RGB(0x2A,0x45,0x68), RGB(0x7F,0xA3,0xD8) }, /* Disk       */
    { RGB(0xE0,0x7A,0x2E), RGB(0x8F,0x4A,0x12), RGB(0xF2,0xA2,0x5E) }, /* Packages   */
    { RGB(0x3A,0xA6,0xDD), RGB(0x1F,0x6E,0x9A), RGB(0x6F,0xC8,0xF0) }, /* Images     */
    { RGB(0x39,0xA8,0x3C), RGB(0x1E,0x63,0x20), RGB(0x66,0xD2,0x69) }, /* Snake      */
    { RGB(0xD8,0x54,0x3E), RGB(0x8C,0x2E,0x1E), RGB(0xF0,0x80,0x60) }, /* Tetris     */
    { RGB(0xE8,0xB3,0x3A), RGB(0x9C,0x74,0x14), RGB(0xF7,0xD0,0x76) }, /* 2048       */
    { RGB(0x5A,0x64,0x72), RGB(0x2E,0x34,0x3C), RGB(0x9A,0xA6,0xB4) }, /* Pong       */
    { RGB(0x8A,0x4F,0xD8), RGB(0x54,0x2A,0x8C), RGB(0xB2,0x7F,0xF2) }, /* Breakout   */
    { RGB(0x60,0x70,0x84), RGB(0x36,0x40,0x4C), RGB(0x94,0xA4,0xB8) }, /* Minesweeper*/
    { RGB(0x2E,0x9E,0xA0), RGB(0x17,0x5D,0x5E), RGB(0x54,0xC8,0xCA) }, /* Tic-Tac-Toe*/
    { RGB(0xD8,0x60,0x7A), RGB(0x8C,0x30,0x46), RGB(0xF2,0x94,0xA8) }, /* Memory     */
    { RGB(0x3A,0x5A,0xA8), RGB(0x1E,0x32,0x60), RGB(0x6C,0x8C,0xD8) }, /* Sudoku     */
    { RGB(0x2E,0x8C,0x4A), RGB(0x1A,0x54,0x2C), RGB(0x58,0xCC,0x7E) }, /* Solitaire  */
    { RGB(0x39,0xB8,0xD8), RGB(0x1E,0x7A,0x8C), RGB(0x76,0xE0,0xF2) }, /* Flappy     */
};

/* Blit a region of a baked RGBA app icon over the back buffer with a
 * per-pixel straight-alpha blend and a rounded-corner mask so square
 * artwork reads as an app card and circular artwork keeps its corners. */
static void blit_icon_region(uint32_t *bb, int stride, const uint32_t *src,
                             int src_size, int sx, int sy, int w, int h,
                             int dx, int dy) {
    int radius = w * 22 / 100;
    long r2 = (long)radius * radius;
    for (int iy = 0; iy < h; iy++) {
        int dyy = dy + iy;
        if (dyy < 0 || dyy >= scr_h) continue;
        uint32_t *row = bb + (size_t)dyy * (uint32_t)stride;
        const uint32_t *srow = src + (size_t)(sy + iy) * (size_t)src_size + (size_t)sx;
        for (int ix = 0; ix < w; ix++) {
            int dxx = dx + ix;
            if (dxx < 0 || dxx >= scr_w) continue;
            if (radius > 0) {
                int cx = ix, cy = iy;
                if (ix < radius) cx = radius;
                else if (ix >= w - radius) cx = w - 1 - radius;
                if (iy < radius) cy = radius;
                else if (iy >= h - radius) cy = h - 1 - radius;
                if (cx != ix || cy != iy) {
                    int ex = ix - cx, ey = iy - cy;
                    if ((long)ex * ex + (long)ey * ey > r2) continue;
                }
            }
            uint32_t s = srow[ix];
            uint32_t a = (s >> 24) & 0xFF;
            if (a == 0) continue;
            if (a >= 255) { row[dxx] = s & 0xFFFFFF; continue; }
            uint32_t d = row[dxx];
            uint32_t inv = 256 - a;
            uint32_t r = ((((d >> 16) & 0xFF) * inv) + (((s >> 16) & 0xFF) * a)) >> 8;
            uint32_t g = ((((d >> 8) & 0xFF) * inv) + (((s >> 8) & 0xFF) * a)) >> 8;
            uint32_t b = ((((d) & 0xFF) * inv) + (((s) & 0xFF) * a)) >> 8;
            row[dxx] = (r << 16) | (g << 8) | b;
        }
    }
}

static void draw_app_tile(uint32_t *bb, int stride, int x, int y, int size, int app_idx) {
    if (app_idx >= 0 && app_idx < APP_COUNT) {
        int bid = myos_icon_for_name(apps[app_idx].name);
        if (bid >= 0) {
            myos_icon_draw_scaled(bb, stride, scr_w, scr_h, x, y, size, bid);
            return;
        }
    }
    if (app_idx < 0 || app_idx >= BAKED_ICON_COUNT) return;
    rect_t r = { x, y, size, size };
    rect_t sh = { x + 1, y + 2, size, size };
    draw_round_rect(bb, stride, &sh, 6, RGB(0, 0, 0), 100);

    uint32_t bg_top   = tile_grad[app_idx].top;
    uint32_t bg_bot   = tile_grad[app_idx].bot;
    uint32_t border_c = tile_grad[app_idx].border;

    draw_round_rect(bb, stride, &r, 6, bg_top, 255);
    rect_t bot_half = { x, y + size / 2, size, size - size / 2 };
    draw_round_rect(bb, stride, &bot_half, 6, bg_bot, 160);

    const uint32_t *art;
    int art_size;
    if (size == ICON30_SIZE)      { art = icon30[app_idx]; art_size = ICON30_SIZE; }
    else if (size == ICON36_SIZE) { art = icon36[app_idx]; art_size = ICON36_SIZE; }
    else                          { art = icon40[app_idx]; art_size = ICON40_SIZE; }
    if (art_size == size) {
        blit_icon_region(bb, stride, art, art_size, 0, 0, size, size, x, y);
    } else if (art_size > size) {
        int crop = (art_size - size) / 2;
        blit_icon_region(bb, stride, art, art_size, crop, crop, size, size, x, y);
    } else {
        blit_icon_region(bb, stride, art, art_size, 0, 0, art_size, art_size,
                         x + (size - art_size) / 2, y + (size - art_size) / 2);
    }

    draw_round_outline(bb, stride, &r, 6, border_c, 1, 180);
}

/* ---- Notification Toasts & Top Status Bar ------------------------------ */

void desktop_show_notification(const char *title, const char *msg, color_t accent) {
    if (!title || !msg) return;
    desktop_toast_t t;
    ui_strcpy(t.title, sizeof(t.title), title);
    ui_strcpy(t.msg, sizeof(t.msg), msg);
    t.accent = accent;
    t.expire_ms = timer_get_ms() + TOAST_MS;
    t.remain_ms = TOAST_MS;
    t.paused = false;
    t.active = true;
    if (toast_count >= TOAST_MAX) toast_drop(0);   /* stack full: oldest goes */
    toasts[toast_count++] = t;
    speaker_play_chime();
    notif_append(title, msg, accent);
    rect_t r = toast_rect(toast_count - 1);
    fb_add_damage(r.x - 2, r.y - 2, r.w + 6, r.h + 6);
}

static void draw_notifications(uint32_t *bb, int stride) {
    /* The notification center lists the same entries, so the live toasts step
     * aside while it is open. */
    if (notif_center_open) return;
    for (int i = 0; i < toast_count; i++) {
        rect_t r = toast_rect(i);
        ui_render_notification(bb, stride, r.x, r.y, r.w, r.h,
                               toasts[i].title, toasts[i].msg, toasts[i].accent);
        bool hov = (ptr_x >= 0 && rect_contains_point(&r, ptr_x, ptr_y));
        if (hov)
            draw_round_outline(bb, stride, &r, RADIUS_CARD, TH_ACCENT_PRIMARY, 1, 255);
        /* toasts shift as older ones expire, so repaint the whole stack. */
        fb_add_damage(r.x - 2, r.y - 2, r.w + 6, r.h + 6);
    }
}

/* Hit-test the floating top panel: which control is under the pointer. */
static int topbar_hit(int x, int y) {
    if (y < 0 || y >= topbar_h + 10) return -1;
    if (x >= hit_launcher_x0 && x < hit_launcher_x1) return TB_LAUNCHER;
    if (x >= hit_clock_x0 && x < hit_clock_x1) return TB_CLOCK;
    if (x >= hit_lock_x0 && x < hit_lock_x1) return TB_LOCK;
    if (x >= hit_bell_x0 && x < hit_bell_x1) return TB_BELL;
    if (x >= scr_w - 110 && x < hit_lock_x0) return TB_USER;
    if (x >= hit_vol_x0 && x < hit_vol_x1) return TB_VOL;
    if (x >= hit_batt_x0 && x < hit_batt_x1) return TB_BATT;
    if (x >= hit_net_x0 && x < hit_net_x1) return TB_NET;
    return -1;
}

/* Hover/pressed feedback plate for one top-bar control: flat opaque fill and
 * a 1px accent outline, matching the dock pill and the flat design system. */
static void topbar_chip(uint32_t *bb, int stride, const rect_t *r, int id) {
    bool hot = (topbar_hot == id);
    bool press = (topbar_pressed == id);
    if (!hot && !press) return;
    draw_round_rect(bb, stride, r, RADIUS_BUTTON,
                    press ? TH_SELECTION : TH_BTN_HOVER, 255);
    draw_round_outline(bb, stride, r, RADIUS_BUTTON, TH_ACCENT_PRIMARY, 1, 255);
}

/* Top System Panel (dynamic height & floating vs full-width) */
static void draw_top_bar(uint32_t *bb, int stride) {
    int bar_margin = g_shell_cfg.topbar_floating ? 8 : 0;
    int bar_x = bar_margin;
    int bar_y = g_shell_cfg.topbar_floating ? 4 : 0;
    int bar_w = scr_w - (bar_margin * 2);
    int bar_h = topbar_h - (g_shell_cfg.topbar_floating ? 8 : 0);
    if (bar_h < 28) bar_h = 28;
    int text_y = bar_y + (bar_h - 15) / 2;
    int mid_y  = bar_y + bar_h / 2;
    rect_t bar = { bar_x, bar_y, bar_w, bar_h };

    if (g_shell_cfg.topbar_floating) {
        rect_t sh1 = { bar_x + 1, bar_y + 3, bar_w, bar_h };
        draw_round_rect(bb, stride, &sh1, 8, RGB(0, 0, 0), 90);
        ui_render_panel(bb, stride, &bar);
    } else {
        draw_rect_aa(bb, stride, &bar, ui_theme.surface, 255);
        rect_t sep = { 0, bar_h - 1, scr_w, 1 };
        draw_rect_aa(bb, stride, &sep, ui_theme.border, 255);
    }

    /* --- Left Section: MyOS Launcher Button (28x28 baked logo) + Breadcrumb --- */
    rect_t btn_launch = { bar_x + 8, bar_y + 4, 96, bar_h - 8 };
    hit_launcher_x0 = btn_launch.x;
    hit_launcher_x1 = btn_launch.x + btn_launch.w;
    draw_round_rect(bb, stride, &btn_launch, RADIUS_BUTTON,
                    (menu_open || topbar_pressed == TB_LAUNCHER) ? TH_SELECTION :
                    (topbar_hot == TB_LAUNCHER) ? TH_BTN_HOVER : TH_SURFACE_ALT, 255);
    draw_round_outline(bb, stride, &btn_launch, RADIUS_BUTTON,
                       (menu_open || topbar_hot == TB_LAUNCHER) ? TH_ACCENT_PRIMARY : TH_BORDER,
                       1, 255);
    gfx_draw_app_icon(bb, stride, scr_w, scr_h,
                      btn_launch.x + 6, bar_y + (bar_h - 28) / 2,
                      28, GFX_ICON_MYOS);
    draw_text_bb(bb, stride, font_bold(), btn_launch.x + 40, text_y,
                 "MyOS", ui_theme.text);

    /* Active Window Title Breadcrumb */
    wm_window_t *fw = wm_focused();
    const char *status_str = (fw && fw->title[0]) ? fw->title : "Desktop";
    if (fw && fw->title[0]) {
        rect_t adot = { bar_x + 112, mid_y - 2, 4, 4 };
        draw_round_rect(bb, stride, &adot, 2, TH_ACCENT_PRIMARY, 255);
    }
    draw_text_bb(bb, stride, font_ui(), bar_x + 120, text_y, "/", ui_theme.text_dim);
    draw_text_bb(bb, stride, font_ui(), bar_x + 130, text_y, status_str, ui_theme.text_muted);

    /* --- Center Section: Clock & Date Capsule --- */
    if (last_clock_s == 0) desktop_format_clock(clock_buf, sizeof(clock_buf), true);
    int cw = text_width(font_mono(), clock_buf);
    int center_x = bar_x + (bar_w - cw - 24) / 2;
    rect_t clock_pill = { center_x, bar_y + 5, cw + 24, bar_h - 10 };
    hit_clock_x0 = clock_pill.x;
    hit_clock_x1 = clock_pill.x + clock_pill.w;

    {
        bool clk_hot = (topbar_hot == TB_CLOCK);
        bool clk_press = (topbar_pressed == TB_CLOCK);
        draw_round_rect(bb, stride, &clock_pill, RADIUS_PILL,
                        clk_press ? TH_SELECTION
                                  : (clk_hot ? TH_BTN_HOVER : TH_SURFACE_ALT), 255);
        draw_round_outline(bb, stride, &clock_pill, RADIUS_PILL,
                           (clk_hot || clk_press) ? TH_ACCENT_PRIMARY : TH_BORDER,
                           1, 255);
        draw_text_bb(bb, stride, font_mono(), center_x + 12, text_y,
                     clock_buf, TH_TEXT_PRIMARY);
    }

    /* --- Right Section: Status Tray Controls --- */
    int cur_rx = bar_x + bar_w - 12;

    /* 1. Power / Screen Lock Button */
    rect_t lock_btn = { cur_rx - 26, bar_y + 3, 26, bar_h - 6 };
    hit_lock_x0 = lock_btn.x;
    hit_lock_x1 = lock_btn.x + lock_btn.w;
    draw_round_rect(bb, stride, &lock_btn, RADIUS_BUTTON, TH_SURFACE_ALT, 255);
    draw_round_outline(bb, stride, &lock_btn, RADIUS_BUTTON, TH_BORDER, 1, 255);
    topbar_chip(bb, stride, &lock_btn, TB_LOCK);
    /* Power icon symbol */
    px(bb, stride, lock_btn.x + 13, lock_btn.y + 6, RGB(255, 100, 100));
    px(bb, stride, lock_btn.x + 13, lock_btn.y + 7, RGB(255, 100, 100));
    px(bb, stride, lock_btn.x + 13, lock_btn.y + 8, RGB(255, 100, 100));
    for (int a = -4; a <= 4; a++) {
        px(bb, stride, lock_btn.x + 13 + a, lock_btn.y + 14, RGB(255, 130, 130));
    }
    px(bb, stride, lock_btn.x + 8, lock_btn.y + 11, RGB(255, 130, 130));
    px(bb, stride, lock_btn.x + 18, lock_btn.y + 11, RGB(255, 130, 130));
    cur_rx -= 34;

    /* 2. User Profile Capsule (@myos) */
    const char *cur_u = auth_get_current_user();
    char ubadge[AUTH_NAME_MAX + 2];
    ubadge[0] = '@';
    ui_strcpy(ubadge + 1, sizeof(ubadge) - 1, (cur_u && cur_u[0]) ? cur_u : "myos");
    int ubw = text_width(font_bold(), ubadge);
    cur_rx -= (ubw + 14);
    rect_t ucard = { cur_rx, bar_y + 3, ubw + 12, bar_h - 6 };
    draw_round_rect(bb, stride, &ucard, RADIUS_BUTTON, TH_SURFACE_ALT, 255);
    draw_round_outline(bb, stride, &ucard, RADIUS_BUTTON, TH_BORDER, 1, 255);
    topbar_chip(bb, stride, &ucard, TB_USER);
    draw_text_bb(bb, stride, font_bold(), cur_rx + 6, bar_y + 8, ubadge,
                 TH_ACCENT_PRIMARY);

    /* Volume icon (speaker) */
    cur_rx -= 26;
    hit_vol_x0 = cur_rx;
    hit_vol_x1 = cur_rx + 22;
    {
        rect_t vol_chip = { cur_rx - 2, bar_y + 3, 26, bar_h - 6 };
        topbar_chip(bb, stride, &vol_chip, TB_VOL);
    }
    {
        int vx = cur_rx + 6, vy = bar_y + 10;
        color_t vc = RGB(180, 200, 230);
        rect_t spk = { vx, vy, 5, 9 };
        draw_round_rect(bb, stride, &spk, 1, vc, 255);
        for (int d = 0; d < 3; d++) {
            px(bb, stride, vx + 6 + d * 2, vy + 1 + d * 2, vc);
            px(bb, stride, vx + 6 + d * 2, vy + 7 - d * 2, vc);
        }
        px(bb, stride, vx + 12, vy + 2, vc);
        px(bb, stride, vx + 12, vy + 6, vc);
        px(bb, stride, vx + 13, vy + 3, vc);
        px(bb, stride, vx + 13, vy + 5, vc);
        if (sound_get_volume() == 0) {
            /* muted: small x */
            color_t mc = RGB(255, 110, 120);
            px(bb, stride, vx + 3, vy + 3, mc);
            px(bb, stride, vx + 4, vy + 4, mc);
            px(bb, stride, vx + 5, vy + 5, mc);
            px(bb, stride, vx + 5, vy + 3, mc);
            px(bb, stride, vx + 4, vy + 5, mc);
            px(bb, stride, vx + 3, vy + 5, mc);
            px(bb, stride, vx + 5, vy + 3, mc);
        }
    }

    /* 3. Notification Bell Icon */
    cur_rx -= 22;
    hit_bell_x0 = cur_rx;
    hit_bell_x1 = cur_rx + 20;
    {
        rect_t bell_chip = { cur_rx - 2, bar_y + 3, 24, bar_h - 6 };
        topbar_chip(bb, stride, &bell_chip, TB_BELL);
    }
    int bell_cx = cur_rx + 8, bell_cy = bar_y + 11;
    bool bell_badge = toast_count > 0 || notif_count > 0;
    color_t bell_col = bell_badge ? RGB(255, 200, 60) : RGB(180, 200, 230);
    px(bb, stride, bell_cx, bell_cy - 4, bell_col);
    for (int dx = -2; dx <= 2; dx++) px(bb, stride, bell_cx + dx, bell_cy - 2, bell_col);
    for (int dx = -3; dx <= 3; dx++) px(bb, stride, bell_cx + dx, bell_cy, bell_col);
    for (int dx = -4; dx <= 4; dx++) px(bb, stride, bell_cx + dx, bell_cy + 2, bell_col);
    px(bb, stride, bell_cx, bell_cy + 4, bell_col);
    /* Badge dot while any notification history (or a live toast) exists */
    if (bell_badge) {
        rect_t bdot = { bell_cx + 3, bell_cy - 4, 4, 4 };
        draw_round_rect(bb, stride, &bdot, 2, RGB(255, 75, 95), 255);
    }

    power_state_t pwr;
    power_get_state(&pwr);
    net_state_t net;
    net_get_state(&net);

    /* 4. Battery Icon & Percentage (No ACPI Battery Driver) */
    char btext[16];
    snprintf(btext, sizeof(btext), "No Batt");
    int btw = text_width(font_ui(), btext);
    cur_rx -= (btw + 8);
    hit_batt_x1 = cur_rx + btw + 8;
    hit_batt_x0 = cur_rx - 4;
    {
        rect_t batt_chip = { hit_batt_x0 - 2, bar_y + 3,
                            (hit_batt_x1 - hit_batt_x0) + 4, bar_h - 6 };
        topbar_chip(bb, stride, &batt_chip, TB_BATT);
    }

    draw_text_bb(bb, stride, font_ui(), cur_rx, bar_y + 8, btext, RGB(235, 100, 100));  /* Red = no battery */
    /* No battery icon drawn - driver not implemented */

    /* 5. Volume Speaker Icon */
    cur_rx -= 20;
    int spk_x = cur_rx, spk_y = bar_y + 9;
    rect_t spk_box = { spk_x, spk_y + 2, 4, 6 };
    draw_rect_aa(bb, stride, &spk_box, RGB(210, 225, 245), 255);
    for (int i = 0; i < 4; i++) {
        px(bb, stride, spk_x + 4 + i, spk_y + 2 - i, RGB(210, 225, 245));
        px(bb, stride, spk_x + 4 + i, spk_y + 7 + i, RGB(210, 225, 245));
    }
    px(bb, stride, spk_x + 10, spk_y + 3, RGB(210, 225, 245));
    px(bb, stride, spk_x + 11, spk_y + 4, RGB(210, 225, 245));
    px(bb, stride, spk_x + 11, spk_y + 5, RGB(210, 225, 245));
    px(bb, stride, spk_x + 10, spk_y + 6, RGB(210, 225, 245));

    /* 6. Bluetooth Icon (disabled - no driver) */
    cur_rx -= 18;
    int bt_x = cur_rx + 4, bt_y = bar_y + 9;
    color_t bt_col = RGB(85, 100, 125);  /* Always disabled color */
    for (int y = 0; y < 10; y++) px(bb, stride, bt_x + 4, bt_y + y, bt_col);
    px(bb, stride, bt_x + 5, bt_y + 1, bt_col);
    px(bb, stride, bt_x + 6, bt_y + 2, bt_col);
    px(bb, stride, bt_x + 5, bt_y + 3, bt_col);
    px(bb, stride, bt_x + 5, bt_y + 6, bt_col);
    px(bb, stride, bt_x + 6, bt_y + 7, bt_col);
    px(bb, stride, bt_x + 5, bt_y + 8, bt_col);
    /* Draw small X over Bluetooth icon to indicate no driver */
    px(bb, stride, bt_x + 3, bt_y + 1, RGB(200, 60, 60));
    px(bb, stride, bt_x + 7, bt_y + 9, RGB(200, 60, 60));
    px(bb, stride, bt_x + 3, bt_y + 9, RGB(200, 60, 60));
    px(bb, stride, bt_x + 7, bt_y + 1, RGB(200, 60, 60));

    /* 7. Wi-Fi Signal Arcs (disabled - no driver) */
    cur_rx -= 20;
    int w_cx = cur_rx + 8, w_cy = bar_y + 18;
    color_t wifi_col = RGB(85, 100, 125);  /* Always disabled color */
    px(bb, stride, w_cx, w_cy, wifi_col);
    for (int dx = -3; dx <= 3; dx++) {
        if (dx == -3 || dx == 3) px(bb, stride, w_cx + dx, w_cy - 3, wifi_col);
        else if (dx >= -2 && dx <= 2) px(bb, stride, w_cx + dx, w_cy - 4, wifi_col);
    }
    for (int dx = -6; dx <= 6; dx++) {
        if (dx == -6 || dx == 6) px(bb, stride, w_cx + dx, w_cy - 6, wifi_col);
        else if (dx >= -4 && dx <= 4) px(bb, stride, w_cx + dx, w_cy - 8, wifi_col);
    }
    /* Draw small X over Wi-Fi icon to indicate no driver */
    px(bb, stride, w_cx - 2, w_cy - 2, RGB(200, 60, 60));
    px(bb, stride, w_cx + 2, w_cy + 2, RGB(200, 60, 60));
    px(bb, stride, w_cx - 2, w_cy + 2, RGB(200, 60, 60));
    px(bb, stride, w_cx + 2, w_cy - 2, RGB(200, 60, 60));

    /* 8. Network Link Status (crisp 4-bar signal indicator) */
    cur_rx -= 20;
    hit_net_x1 = bt_x + 12;
    hit_net_x0 = cur_rx - 4;
    {
        rect_t net_chip = { hit_net_x0 - 2, bar_y + 3,
                           (hit_net_x1 - hit_net_x0) + 4, bar_h - 6 };
        topbar_chip(bb, stride, &net_chip, TB_NET);
    }
    int sig_x = cur_rx + 1, sig_base = bar_y + 19;
    bool link_up = net.eth_connected || (dhcp_get_ip() != 0);
    color_t sig_col = link_up ? ui_theme.success : ui_theme.text_dim;
    for (int b = 0; b < 4; b++) {
        int bh = 3 + b * 2;
        rect_t bar_r = { sig_x + b * 3, sig_base - bh, 2, bh };
        draw_round_rect(bb, stride, &bar_r, 0, sig_col, 255);
    }
}

/* ---- Left Vertical Navigation Strip ------------------------------------- */

/* ---- Bottom dock ---------------------------------------------------- */

static wm_window_t *dock_window_for(int slot);

static void draw_dock(uint32_t *bb, int stride) {
    rect_t dock = { dock_x, dock_y, dock_w, dock_h };

    /* Soft drop shadow */
    rect_t sh1 = { dock_x + 1, dock_y + 4, dock_w, dock_h };
    draw_round_rect(bb, stride, &sh1, 24, RGB(0, 0, 0), 115);
    rect_t sh2 = { dock_x + 3, dock_y + 7, dock_w - 4, dock_h - 2 };
    draw_round_rect(bb, stride, &sh2, 22, RGB(0, 0, 0), 75);

    /* Opaque body */
    draw_round_rect(bb, stride, &dock, 24, RGB(20, 28, 48), 160);
    draw_round_outline(bb, stride, &dock, 24, RGB(180, 215, 255), 1, 105);

    /* 1px top highlight */
    rect_t shine = { dock_x + 18, dock_y + 2, dock_w - 36, 1 };
    draw_rect_aa(bb, stride, &shine, RGB(255, 255, 255), 140);
    rect_t sub_shine = { dock_x + 22, dock_y + 3, dock_w - 44, 1 };
    draw_rect_aa(bb, stride, &sub_shine, RGB(180, 220, 255), 80);

    int slot_w = dock_w / 7;
    for (int i = 0; i < 7; i++) {
        int cx = dock_x + slot_w / 2 + i * slot_w;
        int cy = dock_y + dock_h / 2;

        /* Hover highlight; pressed is one step stronger so a click feels owned. */
        if (dock_hot == i || dock_pressed == i) {
            bool press = (dock_pressed == i);
            rect_t pill = { cx - 22, dock_y + 5, 44, dock_h - 10 };
            draw_round_rect(bb, stride, &pill, 12,
                            press ? TH_SELECTION : TH_BTN_HOVER, 255);
            draw_round_outline(bb, stride, &pill, 12, TH_ACCENT_PRIMARY, 1, 255);
            /* Highlight on pill */
            rect_t p_shine = { cx - 14, dock_y + 7, 28, 1 };
            draw_rect_aa(bb, stride, &p_shine, RGB(255, 255, 255), 130);
        }

        switch (i) {
            case 0: { /* Start Button — baked MyOS logo (34x34 px) */
                gfx_draw_app_icon(bb, stride, scr_w, scr_h,
                                  cx - 17, cy - 17, 34, GFX_ICON_MYOS);
                break;
            }
            case 1: /* Files */
                myos_icon_draw_scaled(bb, stride, scr_w, scr_h, cx - 18, cy - 18, 36, MYOS_ICON_FILES);
                break;
            case 2: /* Terminal */
                myos_icon_draw_scaled(bb, stride, scr_w, scr_h, cx - 18, cy - 18, 36, MYOS_ICON_TERMINAL);
                break;
            case 3: /* NetSurf Browser */
                myos_icon_draw_scaled(bb, stride, scr_w, scr_h, cx - 18, cy - 18, 36, MYOS_ICON_BROWSER);
                break;
            case 4: /* Settings */
                myos_icon_draw_scaled(bb, stride, scr_w, scr_h, cx - 18, cy - 18, 36, MYOS_ICON_SETTINGS);
                break;
            case 5: /* Gallery / Photos */
                myos_icon_draw_scaled(bb, stride, scr_w, scr_h, cx - 18, cy - 18, 36, MYOS_ICON_IMAGES);
                break;
            case 6: { /* Trash */
                myos_icon_draw_scaled(bb, stride, scr_w, scr_h, cx - 18, cy - 18, 36, MYOS_ICON_TRASH);
                break;
            }
        }

        /* Running-app indicator dot. The focused window's entry takes the accent
         * color and a wider bar, so the taskbar state reads at a glance. */
        bool is_running = false;
        bool is_focused = false;
        if (i == 0) {
            is_running = menu_open;
            is_focused = menu_open;
        } else {
            wm_window_t *rw = dock_window_for(i);
            is_running = (rw != NULL);   /* running, even when minimized */
            is_focused = (rw != NULL && rw == wm_focused());
        }

        if (is_running && g_shell_cfg.dock_dots) {
            if (is_focused) {
                rect_t dot = { cx - 6, dock_y + dock_h - 6, 12, 3 };
                draw_round_rect(bb, stride, &dot, 1, TH_ACCENT_PRIMARY, 255);
            } else {
                rect_t dot = { cx - 3, dock_y + dock_h - 6, 6, 3 };
                draw_round_rect(bb, stride, &dot, 1, RGB(101, 217, 255), 240);
                /* Subtle neon glow */
                px(bb, stride, cx - 4, dock_y + dock_h - 5, RGB(139, 157, 255));
                px(bb, stride, cx + 3, dock_y + dock_h - 5, RGB(139, 157, 255));
            }
        }
    }
}

/* ---- Start menu (toolkit: search + filtered rows + lock) ---------------- */

#define MENU_W 380
#define MENU_H 580
#define MENU_PAD 8
#define MENU_ROW_H 36
#define MENU_LIST_Y 52
#define MENU_LIST_BOTTOM (MENU_H - 44)      /* the Lock button strip below */
#define MENU_VIS_ROWS ((MENU_LIST_BOTTOM - MENU_LIST_Y) / MENU_ROW_H)

static surface_t *menu_surf;
static wg_widget_t   menu_root;
static wg_textfield_t menu_search;
static wg_row_t      menu_rows[APP_COUNT];
static wg_button_t   menu_lock_btn;
static wg_button_t   menu_restart_btn;
static wg_button_t   menu_shutdown_btn;
static int           menu_visible[APP_COUNT];
static int           menu_visible_count;
static int           menu_scroll;        /* first visible row index */
static bool          menu_widgets_ready;

/* Open/close animation: the card slides MENU_SLIDE px with a smoothstep
 * ease, driven by timer_get_ms() like the rest of the shell's motion. The
 * frame gate keeps building while the animation runs. */
#define MENU_ANIM_MS 140
#define MENU_SLIDE   22
static uint32_t      menu_anim_ms;
static bool          menu_anim_closing;

/* Keyboard selection (menu_hot) is an index into menu_visible. Mirror it
 * into the row hover state so arrow keys show the same highlight as the
 * pointer - the keyboard navigation cue for the Start menu. */
static void menu_sync_row_hot(void) {
    for (int i = 0; i < menu_visible_count; i++) {
        int app = menu_visible[i];
        if (app >= 0 && app < APP_COUNT)
            menu_rows[app].w.hovered = (i == menu_hot);
    }
}

static void menu_card_rect(rect_t *out) {
    out->x = (scr_w - MENU_W) / 2;
    out->y = dock_y - MENU_H - 12;
    out->w = MENU_W;
    out->h = MENU_H;
}

/* Icon delegate for a row: draw the app tile into the row surface. */
static void menu_row_icon(surface_t *s, int x, int y, int size, int idx, void *user) {
    (void)user;
    if (idx < 0 || idx >= APP_COUNT) return;
    draw_app_tile(s->pixels, s->pitch / 4, x, y, size, idx);
}

static bool str_ci_contains(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return true;
    for (const char *p = hay; *p; p++) {
        size_t k = 0;
        while (needle[k] && p[k] &&
               (p[k] == needle[k] || (p[k] | 0x20) == (needle[k] | 0x20))) k++;
        if (!needle[k]) return true;
    }
    return false;
}

static void menu_filter_rebuild(void) {
    const char *q = wg_textfield_text(&menu_search);
    menu_visible_count = 0;
    for (int i = 0; i < APP_COUNT; i++) {
        bool match = !q[0] ||
                     str_ci_contains(apps[i].name, q) ||
                     str_ci_contains(apps[i].desc, q);
        menu_rows[i].w.visible = match;
        if (match) {
            menu_visible[menu_visible_count] = i;
            menu_visible_count++;
        }
    }
    int y = MENU_LIST_Y;
    int shown = 0;
    for (int i = 0; i < APP_COUNT; i++) {
        if (!menu_rows[i].w.visible) continue;
        /* Only the rows inside the scroll window get real positions; the rest
         * park far below so hit-testing never sees them. */
        if (shown >= menu_scroll && shown < menu_scroll + MENU_VIS_ROWS) {
            menu_rows[i].w.r.y = y;
            menu_rows[i].w.r.h = MENU_ROW_H;
            y += MENU_ROW_H;
        } else {
            menu_rows[i].w.r.y = 100000;
        }
        shown++;
    }
    int scroll_max = menu_visible_count > MENU_VIS_ROWS
                       ? menu_visible_count - MENU_VIS_ROWS : 0;
    if (menu_scroll > scroll_max) menu_scroll = scroll_max;
    /* Keep the hot row inside the visible window. */
    if (menu_hot >= 0 && menu_visible_count > 0) {
        if (menu_hot < menu_scroll) menu_scroll = menu_hot;
        if (menu_hot >= menu_scroll + MENU_VIS_ROWS)
            menu_scroll = menu_hot - MENU_VIS_ROWS + 1;
    }
    if (menu_hot >= menu_visible_count) menu_hot = menu_visible_count - 1;
    if (menu_hot < 0 && menu_visible_count > 0) menu_hot = 0;
    menu_sync_row_hot();
}

static void menu_search_changed(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    menu_filter_rebuild();
}

/* Opening the Start menu must always hand the keyboard to the search field:
 * the widget tree is built once, so a re-open that only clears the text
 * leaves the field unfocused and every keystroke is dropped (the menu opens
 * but typing does nothing). */
static void menu_focus_search(void) {
    if (menu_widgets_ready) {
        wg_textfield_set(&menu_search, "");
        menu_filter_rebuild();
        menu_search.w.focused = true;
    }
    menu_scroll = 0;
    menu_hot = 0;
}

static void menu_toggle(void) {
    menu_open = !menu_open;
    if (menu_open) menu_focus_search();
}

static void menu_launch_app(wg_widget_t *w, void *user) {
    (void)w;
    int idx = (int)(intptr_t)user;
    if (idx < 0 || idx >= APP_COUNT) return;
    menu_open = false;
    desktop_launch(apps[idx].name);
}

static void menu_lock_click(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    menu_open = false;
    login_lock();
}

static void menu_power_click(wg_widget_t *w, void *user) {
    (void)w;
    int action = (int)(intptr_t)user;
    menu_open = false;
    if (action == 0) acpi_reboot();
    else acpi_shutdown();
}

static void menu_build_widgets(void) {
    if (menu_surf) { surface_destroy(menu_surf); menu_surf = NULL; }
    menu_surf = surface_create(MENU_W, MENU_H);
    if (!menu_surf) return;

    wg_init(&menu_root, rect_make(0, 0, MENU_W, MENU_H));

    wg_textfield_init(&menu_search,
                      rect_make(MENU_PAD, MENU_PAD, MENU_W - 2 * MENU_PAD, 32),
                      "Search apps...", menu_search_changed, NULL);
    wg_add(&menu_root, &menu_search.w);
    menu_search.w.focused = true;

    for (int i = 0; i < APP_COUNT; i++) {
        wg_row_init(&menu_rows[i], rect_make(MENU_PAD, 52 + i * MENU_ROW_H,
                                             MENU_W - 2 * MENU_PAD, MENU_ROW_H),
                    apps[i].name, apps[i].desc, i,
                    menu_row_icon, NULL, menu_launch_app, (void *)(intptr_t)i);
        wg_add(&menu_root, &menu_rows[i].w);
    }

    wg_button_init(&menu_lock_btn,
                   rect_make(MENU_W - MENU_PAD - 64, MENU_H - MENU_PAD - 32, 64, 28),
                   "Lock", menu_lock_click, NULL);
    wg_add(&menu_root, &menu_lock_btn.w);
    wg_button_init(&menu_restart_btn,
                   rect_make(MENU_W - MENU_PAD - 72 - 64, MENU_H - MENU_PAD - 32, 64, 28),
                   "Restart", menu_power_click, (void *)(intptr_t)0);
    wg_add(&menu_root, &menu_restart_btn.w);
    wg_button_init(&menu_shutdown_btn,
                   rect_make(MENU_W - MENU_PAD - 144 - 64, MENU_H - MENU_PAD - 32, 64, 28),
                   "Shut Down", menu_power_click, (void *)(intptr_t)1);
    wg_add(&menu_root, &menu_shutdown_btn.w);

    menu_widgets_ready = true;
    menu_filter_rebuild();
}

static void menu_damage_area(const rect_t *card) {
    int dmx = card->x - 6; if (dmx < 0) dmx = 0;
    int dmy = card->y - 6 - MENU_SLIDE; if (dmy < 0) dmy = 0;
    fb_add_damage(dmx, dmy, MENU_W + 12, MENU_H + 12 + MENU_SLIDE * 2);
}

static void draw_menu(uint32_t *bb, int stride) {
    rect_t card;
    menu_card_rect(&card);

    if (!menu_open) {
        if (!menu_anim_closing) return;
        /* Close animation: slide down out of place. The frame gate keeps
         * building while menu_anim_closing is set, and the frame that ends
         * the animation simply skips drawing - the wallpaper blit that frame
         * leaves no ghost card behind. */
        uint32_t el = timer_get_ms() - menu_anim_ms;
        if (el >= MENU_ANIM_MS) {
            menu_anim_closing = false;
            menu_damage_area(&card);
            return;
        }
        int t = (int)((el * 256) / MENU_ANIM_MS);
        int e = (t * t * (768 - 2 * t)) / (256 * 256);   /* smoothstep 0..256 */
        card.y += (MENU_SLIDE * e) / 256;
        menu_damage_area(&card);
    } else {
        uint32_t el = timer_get_ms() - menu_anim_ms;
        if (el < MENU_ANIM_MS) {
            int t = (int)((el * 256) / MENU_ANIM_MS);
            int e = (t * t * (768 - 2 * t)) / (256 * 256);
            card.y += (MENU_SLIDE * (256 - e)) / 256;     /* settles upward */
            menu_damage_area(&card);
        }
    }

    if (!menu_widgets_ready || !menu_surf) menu_build_widgets();
    if (!menu_surf) return;

    /* Opaque flat card */
    ui_render_panel(bb, stride, &card);

    /* Clear to the panel color first: widget visibility changes (search
     * filtering) must not leave ghost pixels from the previous frame. */
    rect_t full = { 0, 0, MENU_W, MENU_H };
    surface_fill_rect(menu_surf, &full, ui_theme.surface);

    wg_paint(&menu_root, menu_surf);

    /* Card interior blit (inside the panel's 1px border) */
    blit_copy_offset(bb, stride * 4, card.x + 1, card.y + 1,
                     menu_surf->pixels, menu_surf->pitch,
                     0, 0, MENU_W, MENU_H);

    /* Scrollbar thumb when the list overflows the card. */
    if (menu_visible_count > MENU_VIS_ROWS) {
        int track_y = card.y + MENU_LIST_Y;
        int track_h = MENU_LIST_BOTTOM - MENU_LIST_Y;
        rect_t track = { card.x + MENU_W - 8, track_y, 3, track_h };
        draw_round_rect(bb, stride, &track, 2, TH_SURFACE_ALT, 255);
        int thumb_h = track_h * MENU_VIS_ROWS / menu_visible_count;
        if (thumb_h < 12) thumb_h = 12;
        int thumb_y = track_y + (track_h - thumb_h) * menu_scroll /
                      (menu_visible_count - MENU_VIS_ROWS);
        rect_t thumb = { card.x + MENU_W - 8, thumb_y, 3, thumb_h };
        draw_round_rect(bb, stride, &thumb, 2, TH_ACCENT_PRIMARY, 255);
    }

    /* user badge on the footer's left */
    const char *cur_u = auth_get_current_user();
    char ubadge[AUTH_NAME_MAX + 2];
    ubadge[0] = '@';
    ui_strcpy(ubadge + 1, sizeof(ubadge) - 1, (cur_u && cur_u[0]) ? cur_u : "myos");
    draw_text_bb(bb, stride, font_bold(), card.x + MENU_PAD + 4,
                 card.y + MENU_H - MENU_PAD - 22, ubadge, TH_ACCENT_PRIMARY);

    /* Keyboard navigation cue in the free band between the list and the
     * footer buttons (skipped if the footer buttons leave no room). */
    {
        const char *hint = "Arrows + Enter, Esc";
        int hw = text_width(font_ui(), hint);
        int hx = card.x + MENU_PAD + 4;
        int btn_left = card.x + MENU_W - MENU_PAD - 144 - 64;
        if (hx + hw < btn_left - 6)
            draw_text_bb(bb, stride, font_ui(), hx,
                         card.y + MENU_LIST_BOTTOM - 11, hint, TH_TEXT_MUTED);
    }

    fb_add_damage(card.x - 4, card.y - 4, MENU_W + 8, MENU_H + 8 + MENU_SLIDE);
}

/* ---- Desktop shortcuts ---------------------------------------------- */

#define ICON_W 88
#define ICON_H 86

static int icon_at(int x, int y) {
    for (int i = 0; i < icon_count; i++) {
        rect_t r = { icons[i].x, icons[i].y, ICON_W, ICON_H };
        if (rect_contains_point(&r, x, y)) return i;
    }
    return -1;
}

static bool dnd_over_files_window(int x, int y) {
    wm_window_t *w = wm_find_prefix("Files");
    if (!w || !w->visible || (w->flags & WF_MINIMIZED)) return false;
    rect_t r;
    wm_client_screen_rect(w, &r);
    return rect_contains_point(&r, x, y);
}

/* Ghost of the dragged icon plus the drop-target highlight. */
static void dnd_draw(uint32_t *bb, int stride) {
    if (!dnd_dragging || dnd_icon < 0 || dnd_icon >= icon_count) return;
    const app_entry_t *app = icons[dnd_icon].app;

    if (dnd_over_files) {
        wm_window_t *fw = wm_find_prefix("Files");
        if (fw) {
            rect_t r;
            wm_client_screen_rect(fw, &r);
            rect_t hl = { r.x - 3, r.y - 3, r.w + 6, r.h + 6 };
            draw_round_outline(bb, stride, &hl, 6, TH_ACCENT_PRIMARY, 3, 235);
            fb_add_damage(hl.x, hl.y, hl.w, hl.h);
        }
    }

    rect_t plate = { dnd_x, dnd_y, ICON_W, ICON_H };
    draw_round_rect(bb, stride, &plate, RADIUS_CARD, TH_SURFACE, 255);
    draw_round_outline(bb, stride, &plate, RADIUS_CARD, TH_ACCENT_PRIMARY, 2, 255);
    draw_app_tile(bb, stride, dnd_x + 24, dnd_y + 4, 40, dnd_icon);
    const char *nm = app->name;
    int tw = text_width(font_bold(), nm);
    draw_text_bb(bb, stride, font_bold(), dnd_x + (ICON_W - tw) / 2, dnd_y + 50,
                 nm, TH_TEXT_PRIMARY);
    const char *p = app->path;
    if (p && p[0]) {
        int pw = text_width(font_ui(), p);
        int px = dnd_x + 4;
        if (px + pw > scr_w - 4) px = scr_w - 4 - pw;
        if (px < 4) px = 4;
        draw_text_bb(bb, stride, font_ui(), px, dnd_y + 64, p, TH_ACCENT_PRIMARY);
    }
    fb_add_damage(dnd_x - 6, dnd_y - 6, ICON_W + 12, ICON_H + 12);
}

static void dnd_cancel(void) {
    if (dnd_dragging || dnd_over_files) app_files_set_drop_highlight(false);
    dnd_dragging = false;
    dnd_over_files = false;
    dnd_icon = -1;
}

/* Desktop icon label with a 1px dark shadow: labels sit directly on the
 * wallpaper, and the shadow keeps them legible over bright pixels. */
static void draw_label_bb(uint32_t *bb, int stride, const baked_font_t *f,
                          int x, int y, const char *str, color_t c) {
    draw_text_bb(bb, stride, f, x + 1, y + 1, str, TH_SHADOW);
    draw_text_bb(bb, stride, f, x, y, str, c);
}

static void draw_desktop_icons(uint32_t *bb, int stride) {
    for (int i = 0; i < icon_count; i++) {
        icon_slot_t *s = &icons[i];
        if (dnd_dragging && i == dnd_icon) continue;   /* the ghost shows it */
        rect_t plate = { s->x, s->y, ICON_W, ICON_H };
        /* Hover: a raised plate with a muted outline — deliberately quiet, so
         * it never reads as a selection rectangle while the pointer sweeps
         * across the desktop (selection below is the loud state). */
        if (s->hot && (int)i != icon_selected) {
            draw_round_rect(bb, stride, &plate, RADIUS_CARD, TH_SURFACE_ALT, 255);
            draw_round_outline(bb, stride, &plate, RADIUS_CARD,
                               TH_TEXT_MUTED, 1, 255);
        }
        /* Selected (single tap): selection fill + accent outline, clearly
         * distinct from hover and from the opened state. */
        if ((int)i == icon_selected) {
            draw_round_rect(bb, stride, &plate, RADIUS_CARD, TH_SELECTION, 255);
            draw_round_outline(bb, stride, &plate, RADIUS_CARD,
                               TH_ACCENT_PRIMARY, 2, 255);
        }
        draw_app_tile(bb, stride, s->x + 24, s->y + 6, 40, i);
        const char *nm = s->app->name;
        int tw = text_width(font_bold(), nm);
        draw_label_bb(bb, stride, font_bold(), s->x + (ICON_W - tw) / 2,
                      s->y + 50, nm, TH_TEXT_PRIMARY);
        int dw = text_width(font_ui(), s->app->desc);
        if (dw < ICON_W)
            draw_label_bb(bb, stride, font_ui(), s->x + (ICON_W - dw) / 2,
                          s->y + 66, s->app->desc, TH_TEXT_DIM);
    }
}

/* ---- active window menu bar --------------------------------------------- */

static wm_window_t *g_menu_bar_win;
static wg_menubar_t *g_menu_bar;

void desktop_set_menu_bar(void *win, void *bar) {
    g_menu_bar_win = (wm_window_t *)win;
    g_menu_bar = (wg_menubar_t *)bar;
    if (bar) wg_menubar_activate((wg_menubar_t *)bar);
}

/* Called by wm_destroy: a window that hosts the desktop menu bar takes the bar
 * with it, so the shell never paints or routes events through a freed window. */
void desktop_clear_menu_bar_for(wm_window_t *w) {
    if (g_menu_bar_win == w) {
        g_menu_bar_win = NULL;
        g_menu_bar = NULL;
    }
}

static void draw_menu_bar_bb(uint32_t *bb, int stride, surface_t *s) {
    (void)bb; (void)stride;
    if (!g_menu_bar_win || !g_menu_bar) return;
    wm_window_t *w = g_menu_bar_win;
    if (!w->visible || (w->flags & WF_MINIMIZED)) return;
    /* menu bar sits at the top of the client area, screen coordinates */
    rect_t r = { w->client.x, w->client.y, w->client.w, WM_MENUBAR_H };
    if (r.w <= 0 || r.h <= 0) return;
    g_menu_bar->w.r = r;
    wg_menubar_paint(g_menu_bar, s);
    fb_add_damage(r.x, r.y, r.w, r.h);
}


/* ---- Tray popups (volume / network / battery / calendar) ---------------- */

static wg_popup_t tray_vol, tray_net, tray_batt, tray_cal;
static bool tray_popups_built;

static void tray_telemetry_tick(void);

static void popup_done(wg_popup_t *p, void *user) { (void)user; wg_popup_close(p); }

static void vol_changed(wg_popup_t *p, void *user) {
    (void)user;
    sound_set_volume(p->slider_val);
}
static void vol_open_settings(wg_popup_t *p, void *user) {
    (void)p; (void)user;
    wg_popup_close(&tray_vol);
    launch_settings();
}

static void net_eth_toggle(wg_popup_t *p, void *user) {
    (void)p; (void)user;
    net_toggle_eth();
    wg_popup_close(&tray_net);
}
static void net_open_settings(wg_popup_t *p, void *user) {
    (void)p; (void)user;
    wg_popup_close(&tray_net);
    app_open_network();
}

static void batt_lock(wg_popup_t *p, void *user) {
    (void)p; (void)user;
    wg_popup_close(&tray_batt);
    login_lock();
}
static void batt_restart(wg_popup_t *p, void *user) {
    (void)p; (void)user;
    wg_popup_close(&tray_batt);
    acpi_reboot();
}
static void batt_shutdown(wg_popup_t *p, void *user) {
    (void)p; (void)user;
    wg_popup_close(&tray_batt);
    acpi_shutdown();
}
static void batt_logout(wg_popup_t *p, void *user) {
    (void)p; (void)user;
    wg_popup_close(&tray_batt);
    login_lock();
}

static int cal_year = 2026, cal_month = 11;   /* November 2026 */

/* Month grid inside the calendar popup (Zeller day-of-week, proleptic). */
static void tray_paint_calendar(surface_t *s, wg_popup_t *p) {
    if (!wg_popup_is_open(p)) return;
    datetime_t now;
    rtc_get_time(&now);
    int gr_x = p->x + 12, gr_y = p->y + 54;
    int gr_w = p->w - 24;
    const char dow = "SMTWTFS"[0];
    (void)dow;
    /* month + year header row */
    static const char *mnames[12] = { "January","February","March","April",
        "May","June","July","August","September","October","November","December" };
    text_draw(s, font_bold(), p->x + 44, p->y + 28, mnames[cal_month - 1],
              TH_TEXT_PRIMARY);
    {
        char yr[5]; int vi = 0;
        char tmp[5]; int ni = 0;
        int v = cal_year;
        if (v == 0) tmp[ni++] = '0';
        while (v > 0) { tmp[ni++] = (char)('0' + v % 10); v /= 10; }
        for (int q = 0; q < ni; q++) yr[q] = tmp[ni - 1 - q];
        yr[ni] = '\0';
        (void)vi;
        text_draw(s, font_ui(),
                  p->x + 44 + text_width(font_bold(), mnames[cal_month - 1]) + 8,
                  p->y + 30, yr, TH_TEXT_MUTED);
    }
    const char *names[7] = { "Su","Mo","Tu","We","Th","Fr","Sa" };
    int cw = gr_w / 7;
    for (int d = 0; d < 7; d++)
        text_draw(s, font_bold(), gr_x + d * cw, gr_y, names[d], TH_TEXT_MUTED);
    int m = cal_month, y = cal_year;
    if (m < 3) { m += 12; y--; }
    int k = y % 100, j = y / 100;
    int h = (1 + (13 * (m + 1)) / 5 + k + k / 4 + j / 4 + 5 * j) % 7;
    int wd = (h + 6) % 7;
    int days[12] = { 31,28,31,30,31,30,31,31,30,31,30,31 };
    int dim = days[cal_month - 1];
    if (cal_month == 2 && ((cal_year % 4 == 0 && cal_year % 100 != 0) || cal_year % 400 == 0)) dim = 29;
    for (int d = 1; d <= dim; d++) {
        int cell = wd + d - 1;
        int cx = gr_x + (cell % 7) * cw + 2;
        int cy = gr_y + 18 + (cell / 7) * 16;
        char num[4]; int ni = 0;
        int v = d;
        if (v == 0) num[ni++] = '0';
        while (v > 0) { num[ni++] = (char)('0' + v % 10); v /= 10; }
        for (int q = 0; q < ni / 2; q++) { char t = num[q]; num[q] = num[ni-1-q]; num[ni-1-q] = t; }
        num[ni] = 0;
        bool today = (d == (int)now.day && cal_month == (int)now.month &&
                      cal_year == (int)now.year);
        text_draw(s, font_ui(), cx, cy, num,
                  today ? TH_ACCENT_PRIMARY : TH_TEXT_PRIMARY);
    }
}
static void cal_prev(wg_popup_t *p, void *user) {
    (void)p; (void)user;
    if (--cal_month < 1) { cal_month = 12; cal_year--; }
}
static void cal_next(wg_popup_t *p, void *user) {
    (void)p; (void)user;
    if (++cal_month > 12) { cal_month = 1; cal_year++; }
}

static void tray_build_popups(void) {
    wg_popup_init(&tray_vol, "Volume");
    wg_popup_set_slider(&tray_vol, true, sound_get_volume(), vol_changed, NULL);
    wg_popup_add_row(&tray_vol, "Sound settings", vol_open_settings, NULL);
    wg_popup_add_row(&tray_vol, "Close", popup_done, NULL);

    wg_popup_init(&tray_net, "Network");
    wg_popup_set_line(&tray_net, 0, "Wi-Fi: no driver installed");
    wg_popup_set_line(&tray_net, 1, "Bluetooth: no driver installed");
    wg_popup_set_line(&tray_net, 2, "Ethernet: virtio-net / e1000");
    wg_popup_add_row(&tray_net, "Toggle Ethernet", net_eth_toggle, NULL);
    wg_popup_add_row(&tray_net, "Network settings", net_open_settings, NULL);
    wg_popup_add_row(&tray_net, "Close", popup_done, NULL);

    wg_popup_init(&tray_batt, "Power (simulated)");
    wg_popup_set_line(&tray_batt, 0, "Battery: simulated (no ACPI driver)");
    wg_popup_set_line(&tray_batt, 1, "AC status: simulated");
    wg_popup_add_row(&tray_batt, "Lock", batt_lock, NULL);
    wg_popup_add_row(&tray_batt, "Log out", batt_logout, NULL);
    wg_popup_add_row(&tray_batt, "Restart", batt_restart, NULL);
    wg_popup_add_row(&tray_batt, "Shut down", batt_shutdown, NULL);
    wg_popup_add_row(&tray_batt, "Close", popup_done, NULL);

    wg_popup_init(&tray_cal, "Calendar");
    wg_popup_set_arrows(&tray_cal, true, true, cal_prev, cal_next, NULL);
    wg_popup_set_extra_height(&tray_cal, 128);   /* month title + 6 week rows */
    wg_popup_add_row(&tray_cal, "Open calendar", popup_done, NULL);

    tray_popups_built = true;
}

static void tray_close_all(void) {
    wg_popup_close(&tray_vol);
    wg_popup_close(&tray_net);
    wg_popup_close(&tray_batt);
    wg_popup_close(&tray_cal);
}

static wg_popup_t *tray_open(int which, int x, int y) {
    if (!tray_popups_built) tray_build_popups();
    tray_close_all();
    wg_popup_t *p = NULL;
    if (which == 0) p = &tray_vol;
    else if (which == 1) p = &tray_net;
    else if (which == 2) p = &tray_batt;
    else p = &tray_cal;
    if (p == &tray_batt) {
        power_state_t ps;
        power_get_state(&ps);
        static char b1[48], b2[48];
        /* build status lines without libc sprintf: use ui_strcpy + numbers */
        b1[0] = 'B'; b1[1] = 'a'; b1[2] = 't'; b1[3] = 't'; b1[4] = 'e'; b1[5] = 'r';
        b1[6] = 'y'; b1[7] = ':'; b1[8] = ' ';
        b1[9] = '\0';
        int pc = (int)ps.battery_percent;
        char n[4]; int ni = 0;
        if (pc == 0) n[ni++] = '0';
        while (pc > 0) { n[ni++] = (char)('0' + pc % 10); pc /= 10; }
        for (int k = 0; k < ni; k++) b1[9 + k] = n[ni - 1 - k];
        b1[9 + ni] = '%'; b1[9 + ni + 1] = '\0';
        if (ps.is_charging) {
            const char *ac = "AC power";
            for (int i = 0; ac[i]; i++) b2[i] = ac[i];
            b2[8] = '\0';
        } else {
            const char *bt = "On battery";
            for (int i = 0; bt[i]; i++) b2[i] = bt[i];
            b2[10] = '\0';
        }
        wg_popup_set_line(&tray_batt, 0, b1);
        wg_popup_set_line(&tray_batt, 1, b2);
    }
    wg_popup_open(p, x, y);
    return p;
}

/* ---- init & lifecycle ---------------------------------------------------- */

void desktop_set_screen(int w, int h) {
    if (w <= 0 || h <= 0) return;
    scr_w = w;
    scr_h = h;
    workarea_bottom = h - 64;
    dock_x = (scr_w - dock_w) / 2;
    dock_y = scr_h - 58;
    wm_resize(w, h);
    wallpaper_done = false;
    /* Force the wallpaper surface to be re-wrapped at the new size; a
     * PMM-backed run is reused when it still fits, grown otherwise. */
    if (wallpaper_surf && wallpaper_surf != &wallpaper_storage)
        surface_destroy(wallpaper_surf);
    wallpaper_surf = NULL;
    fb_add_damage(0, 0, scr_w, scr_h);
}

void desktop_init(int w, int h) {
    scr_w = w;
    scr_h = h;
    workarea_bottom = h - 64;

    (void)storage_load_shell_config(&g_shell_cfg.topbar_h,
                                    &g_shell_cfg.topbar_floating,
                                    &g_shell_cfg.clock_24h,
                                    &g_shell_cfg.clock_seconds,
                                    &g_shell_cfg.tray_mask,
                                    &g_shell_cfg.dock_size,
                                    &g_shell_cfg.dock_autohide,
                                    &g_shell_cfg.dock_dots,
                                    &g_shell_cfg.show_desktop_icons);
    desktop_apply_shell_cfg_local();


    menu_open = false;
    menu_hot = -1;
    dock_hot = -1;
    wallpaper_done = false;
    icon_count = 0;
    notif_count = 0;
    notif_head = 0;
    notif_scroll = 0;
    notif_center_open = false;
    notif_center_hot = -1;
    for (int i = 0; i < NOTIF_HISTORY_MAX; i++) notif_history[i].used = false;

    /* Desktop shortcuts: two columns on the right, five rows each. */
    for (int i = 0; i < APP_COUNT && icon_count < DESKTOP_MAX_ICONS; i++) {
        int col = icon_count / 5;
        int row = icon_count % 5;
        icons[icon_count].app = &apps[i];
        icons[icon_count].x = scr_w - 100 - col * 100;
        icons[icon_count].y = 44 + row * 92;
        icons[icon_count].hot = false;
        icon_count++;
    }

    dnd_dragging = false;
    dnd_icon = -1;
    dnd_over_files = false;
    clipboard_init();

    auth_init();
    term_register_service();
    games_register_service();
    desktop_format_clock(clock_buf, sizeof(clock_buf), false);
    last_clock_s = 1;
}

void desktop_shutdown(void) { wm_shutdown(); }

void desktop_invalidate(void) { wallpaper_done = false; }

void desktop_invalidate_rect(const rect_t *r) {
    if (r) fb_add_damage(r->x, r->y, r->w, r->h);
}

/* ---- hit testing & interactions ------------------------------------------ */

static bool in_dock(int x, int y, int *slot) {
    if (x >= dock_x && x < dock_x + dock_w && y >= dock_y && y < dock_y + dock_h) {
        if (slot) *slot = (x - dock_x) * 7 / dock_w;
        return true;
    }
    return false;
}

/* ---- Dock: running apps, focus/minimize/restore, right-click menu -------- */

static const char *dock_apps[7] = {
    NULL,                    /* 0: Start */
    "Files",                 /* 1 */
    "Terminal",              /* 2: must match an apps[] name exactly */
    "Browser",               /* 3 */
    "Settings",              /* 4 */
    "Images",                /* 5: matches icon36[14] Gallery/Photos */
    NULL                     /* 6: Trash */
};

static wg_menu_t dock_ctx_menu;
static int dock_ctx_slot = -1;

static wm_window_t *dock_window_for(int slot) {
    const char *app = dock_apps[slot];
    if (!app) return NULL;
    wm_window_t *w = wm_find_prefix(app);
    if (!w && slot == 3) w = wm_find_prefix("MyOS Browser");
    return w;
}

/* Dock icon center a window's minimize/restore animation should target.
 * Called by the WM (gui/wm.c); falls back to dock center for windows that
 * don't belong to a slotted app. */
void desktop_dock_target(const wm_window_t *w, int *x, int *y) {
    int slot_w = dock_w / 7;
    for (int i = 1; i < 7; i++) {
        if (dock_window_for(i) == w) {
            *x = dock_x + slot_w / 2 + i * slot_w;
            *y = dock_y + dock_h / 2;
            return;
        }
    }
    *x = dock_x + dock_w / 2;
    *y = dock_y + dock_h / 2;
}

static void dock_close_action(wg_widget_t *w, void *user) {
    (void)w;
    int slot = (int)(intptr_t)user;
    wm_window_t *win = dock_window_for(slot);
    /* Route through wm_close so the window's on_close hook runs (terminal
     * windows release their VTTY slot there); wm_destroy alone leaked them. */
    if (win) wm_close(win);
    wg_menu_close_all();
}

static void dock_pin_action(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    /* all seven slots are pinned launchers in this build */
    wg_menu_close_all();
}

static void dock_open_ctx(int slot, int x, int y) {
    dock_ctx_slot = slot;
    wg_menu_t *m = &dock_ctx_menu;
    m->title = "App"; m->item_count = 0;
    static char close_label[48];
    const char *app = dock_apps[slot] ? dock_apps[slot] : "App";
    int i = 0;
    close_label[i++] = 'C'; close_label[i++] = 'l'; close_label[i++] = 'o';
    close_label[i++] = 's'; close_label[i++] = 'e'; close_label[i++] = ' ';
    for (int k = 0; app[k] && i < 40; k++) close_label[i++] = app[k];
    close_label[i] = '\0';
    m->items[m->item_count++] = (wg_menu_item_t){ close_label, NULL, false, false, true, NULL, dock_close_action, (void *)(intptr_t)slot };
    m->items[m->item_count++] = (wg_menu_item_t){ "", NULL, true, false, true, NULL, NULL, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){ "Pin", NULL, false, true, true, NULL, dock_pin_action, NULL };
    wg_menubar_activate(NULL);
    wg_menu_open(m, x, y);
}

/* Click / shortcut behaviour for one dock slot: launch, focus, minimize,
 * restore - the standard taskbar cycle. */
static void dock_activate(int slot) {
    if (slot < 0 || slot >= 7) return;
    if (slot == 0) {
        menu_toggle();
        return;
    }
    if (slot == 6) {
        desktop_launch("Files");
        return;
    }
    wm_window_t *win = dock_window_for(slot);
    if (!win) {
        desktop_launch(dock_apps[slot]);
        return;
    }
    if (win->flags & WF_MINIMIZED) {
        wm_restore(win);
        wm_focus(win);
        wm_invalidate_all();
        return;
    }
    wm_window_t *foc = wm_focused();
    if (foc == win) {
        wm_minimize(win);
        wm_invalidate_all();
        return;
    }
    wm_focus(win);
}

/* Visible-index hit test against the real card geometry (the old 310x380
 * grid here no longer matched draw_menu and could launch the wrong app). */
static int menu_index_at(int x, int y) {
    if (!menu_open) return -1;
    rect_t card;
    menu_card_rect(&card);
    if (!rect_contains_point(&card, x, y)) return -1;
    for (int i = 0; i < menu_visible_count; i++) {
        if (i < menu_scroll || i >= menu_scroll + MENU_VIS_ROWS) continue;
        rect_t row = { card.x + MENU_PAD,
                       card.y + MENU_LIST_Y + (i - menu_scroll) * MENU_ROW_H,
                       MENU_W - 2 * MENU_PAD, MENU_ROW_H };
        if (rect_contains_point(&row, x, y)) return i;
    }
    return -1;
}

static bool desktop_click(int x, int y) {
    /* A click on a toast dismisses it (hover already pauses its timer). */
    for (int i = 0; i < toast_count; i++) {
        rect_t r = toast_rect(i);
        if (rect_contains_point(&r, x, y)) {
            toast_drop(i);
            return true;
        }
    }

    if (menu_open) {
        rect_t card;
        menu_card_rect(&card);
        int mi = menu_index_at(x, y);
        if (mi >= 0 && mi < menu_visible_count) {
            int idx = menu_visible[mi];
            menu_open = false;
            desktop_launch(apps[idx].name);
            return true;
        }
        /* Lock button in the start-menu footer (widgets handle their own
         * clicks first; this is the geometry fallback path). */
        rect_t lock_btn = { card.x + MENU_W - MENU_PAD - 64,
                            card.y + MENU_H - MENU_PAD - 32, 64, 28 };
        if (rect_contains_point(&lock_btn, x, y)) {
            menu_open = false;
            login_lock();
            return true;
        }
        /* Clicking outside the menu dismisses it */
        if (!rect_contains_point(&card, x, y)) {
            menu_open = false;
            return true;
        }
        return true;
    }

    /* Floating Top panel clicks */
    if (y < topbar_h + 10) {
        /* Launcher button click toggles start menu flyout */
        if (x >= hit_launcher_x0 && x < hit_launcher_x1) {
            menu_toggle();
            return true;
        }
        /* Lock / Power button click locks screen */
        if (x >= hit_lock_x0 && x < hit_lock_x1) {
            login_lock();
            return true;
        }
        /* Notification bell click toggles the notification center */
        if (x >= hit_bell_x0 && x < hit_bell_x1) {
            notif_center_toggle();
            return true;
        }
        /* User profile click locks screen */
        if (x >= scr_w - 110 && x < hit_lock_x0) {
            login_lock();
            return true;
        }
        /* Clock click opens Calendar */
        if (x >= hit_clock_x0 && x < hit_clock_x1) {
            app_open_calendar();
            return true;
        }
        /* Battery click opens Power & Battery Manager */
        if (x >= hit_batt_x0 && x < hit_batt_x1) {
            app_open_power();
            return true;
        }
        /* Volume icon click toggles volume popup */
        if (x >= hit_vol_x0 && x < hit_vol_x1) {
            tray_open(0, hit_vol_x0, topbar_h + 6);
            return true;
        }
        /* Network click (WiFi, BT, Ethernet) opens Network Connections */
        if (x >= hit_net_x0 && x < hit_net_x1) {
            app_open_network();
            return true;
        }
        /* Click on top bar but not on any special element: let WM handle it */
        return false;
    }

    /* Bottom dock clicks */
    int dslot;
    if (in_dock(x, y, &dslot)) {
        dock_activate(dslot);
        return true;
    }
    (void)0;

    /* Desktop icons: a single tap selects (visually distinct from opening);
     * a second tap on the same icon within 400 ms opens the app. */
    int ic = icon_at(x, y);
    if (ic >= 0) {
        uint32_t now_ms = timer_get_ms();
        if (ic == tap_icon && (uint32_t)(now_ms - tap_ms) <= DESKTOP_DOUBLE_TAP_MS) {
            icon_selected = -1;
            tap_icon = -1;
            desktop_launch(icons[ic].app->name);
        } else {
            icon_selected = ic;
            tap_icon = ic;
            tap_ms = now_ms;
        }
        return true;
    }
    if (icon_selected >= 0) { icon_selected = -1; tap_icon = -1; }
    return false;
}

static bool desktop_hover(int x, int y) {
    bool changed = false;
    int ds;
    int ndock = in_dock(x, y, &ds) ? ds : -1;
    if (ndock != dock_hot) { dock_hot = ndock; changed = true; }
    int ntb = topbar_hit(x, y);
    if (ntb != topbar_hot) { topbar_hot = ntb; changed = true; }
    int nmenu = menu_index_at(x, y);
    if (nmenu != menu_hot) {
        menu_hot = nmenu;
        menu_sync_row_hot();
        changed = true;
    }
    for (int i = 0; i < icon_count; i++) {
        rect_t r = { icons[i].x, icons[i].y, ICON_W, ICON_H };
        bool hot = rect_contains_point(&r, x, y);
        if (hot != icons[i].hot) { icons[i].hot = hot; changed = true; }
    }
    return changed;
}

/* ---- frame rendering ---------------------------------------------------- */

/* ---- Live tray telemetry --------------------------------------------------
 * The battery %, power source, Wi-Fi signal/state, Bluetooth and the LAN
 * link change without any input event, so compare the kernel state every
 * tick and repaint the top-bar tray the moment a value moves. Without this
 * the indicators only refreshed when something else happened to damage the
 * bar, so they looked static. */
static void tray_telemetry_tick(void) {
    power_state_t pwr;
    net_state_t net;
    power_get_state(&pwr);
    net_get_state(&net);

    static bool     have_prev;
    static uint32_t prev_batt;
    static bool     prev_chg, prev_wifi, prev_wconn, prev_bt, prev_eth;
    static int      prev_sig;

    bool changed = !have_prev;
    if (pwr.battery_percent   != prev_batt) changed = true;
    if (pwr.is_charging       != prev_chg)  changed = true;
    if (net.wifi_enabled      != prev_wifi) changed = true;
    if (net.wifi_connected    != prev_wconn) changed = true;
    if (net.wifi_signal_pct   != prev_sig)  changed = true;
    if (net.bt_enabled        != prev_bt)   changed = true;
    if (net.eth_connected     != prev_eth)  changed = true;

    if (changed) {
        prev_batt  = pwr.battery_percent;
        prev_chg   = pwr.is_charging;
        prev_wifi  = net.wifi_enabled;
        prev_wconn = net.wifi_connected;
        prev_sig   = net.wifi_signal_pct;
        prev_bt    = net.bt_enabled;
        prev_eth   = net.eth_connected;
        have_prev  = true;
        fb_add_damage(0, 0, scr_w, topbar_h + 20);
    }
}

void desktop_tick(void) {
    input_pump();
    dbgcmd_poll();            /* debug console stays live even while locked */
    /* If system is locked, route all interaction to the login screen */
    if (login_is_locked()) {
        notif_center_open = false;   /* desktop overlay does not survive a lock */
        bool need = !wallpaper_done;
        gui_event_t ev;
        while (input_poll(&ev)) {
            login_handle_event(&ev);
            need = true;
        }

        /* If event unlocked the screen, force a full refresh on next tick */
        if (!login_is_locked()) {
            kprintf("[DBG] unlocked\n");
            /* The lock screen's 5.76 MB background cache has no purpose once
             * the desktop is live; release it and rebuild it on next lock. */
            login_release_cache();
            wallpaper_done = false;
            lock_force_full = true;
            fb_flush_all();
            return;
        }

        /* The login caret blinks at 2 Hz, so an otherwise idle lock screen only
         * needs a handful of repaints per second, not one every frame. */
        static uint32_t last_login_ms;
        uint32_t now_ms = timer_get_ms();
        if (now_ms - last_login_ms >= 250) { last_login_ms = now_ms; need = true; }
        if (!need) return;

        uint32_t *bb = fb_get_backbuffer();
        if (!bb) return;
        int stride = fb_get_stride();

        /* Restore the pixels under the old cursor spot before repainting:
         * without this the cursor bitmap baked into the back buffer was
         * captured by the login cache and ghosted wherever the pointer
         * moved. The wallpaper itself only needs repainting when it was
         * regenerated — login_render's cache blit restores every pixel. */
        cursor_erase();
        if (!wallpaper_done) {
            draw_wallpaper();
            blit_wallpaper(bb, stride);
            fb_add_damage(0, 0, scr_w, scr_h);
            if (!wallpaper_surf) {
                static bool warned_no_wp;
                if (!warned_no_wp) {
                    warned_no_wp = true;
                    kprintf("[LOGIN] wallpaper surface unavailable; drawing on blank buffer\n");
                }
            }
        }
        login_render(bb, stride, scr_w, scr_h);
        cursor_draw();

        /* login_render records its own damage: the whole screen only when the
         * cached background is rebuilt, otherwise just the card interior and the
         * cursor's own region. On (re)entering the lock screen we must push a
         * full frame, otherwise the previous desktop chrome stays visible
         * around the login card. */
        if (lock_force_full) {
            fb_flush_all();
            lock_force_full = false;
        } else {
            /* Present the whole frame while locked: the login screen is a
             * small, self-contained surface, and the damage-only flush left
             * the wallpaper stale on some boots (the cached back buffer was
             * correct but the LFB never received it). */
            fb_flush_all();
        }
        return;
    }

    bool hover_changed = false;   /* a pointer move changed a hover highlight */
    bool scene_event = false;     /* any key/button/wheel event */
    gui_event_t ev;
    while (input_poll(&ev)) {
        if (ev.type != EV_MOUSE_MOVE) scene_event = true;
        /* Wheel over the open Start menu pages the app list. */
        if (menu_open && ev.type == EV_MOUSE_SCROLL) {
            rect_t card;
            menu_card_rect(&card);
            if (ev.x >= card.x && ev.x < card.x + card.w &&
                ev.y >= card.y && ev.y < card.y + card.h) {
                int maxs = menu_visible_count > MENU_VIS_ROWS
                             ? menu_visible_count - MENU_VIS_ROWS : 0;
                menu_scroll -= ev.scroll * 3;
                if (menu_scroll < 0) menu_scroll = 0;
                if (menu_scroll > maxs) menu_scroll = maxs;
                menu_filter_rebuild();
                fb_add_damage(card.x, card.y, card.w, card.h);
                continue;
            }
        }
        if (ev.type == EV_MOUSE_UP && ev.button == 0) {
            /* Drop on Files window happens here; highlight already set on hover.
             * If not over Files, the ghost just disappears. */
            if (dnd_dragging && dnd_icon >= 0 && dnd_over_files) {
                const app_entry_t *app = icons[dnd_icon].app;
                app_files_drop_path(app->path);
            }
            dnd_cancel();
            dock_pressed = -1;
            topbar_pressed = -1;
        }
        if (ev.type == EV_MOUSE_DOWN && ev.button == 0) {
            dnd_px = ev.x;
            dnd_py = ev.y;
            dnd_x = ev.x;
            dnd_y = ev.y;
            dnd_icon = icon_at(ev.x, ev.y);
            dnd_dragging = false;
            if (dnd_icon >= 0 && icons[dnd_icon].app->path)
                clipboard_set_text(icons[dnd_icon].app->path);
            /* Pressed feedback on dock / top-bar controls (hover already set). */
            int dslot;
            if (in_dock(ev.x, ev.y, &dslot)) dock_pressed = dslot;
            if (topbar_hit(ev.x, ev.y) >= 0) topbar_pressed = topbar_hit(ev.x, ev.y);
        }
        if (ev.type == EV_MOUSE_MOVE) {
            ptr_x = ev.x;
            ptr_y = ev.y;
            if (dnd_icon >= 0 && icons[dnd_icon].app->path) {
                int dx = ev.x - dnd_px;
                int dy = ev.y - dnd_py;
                dnd_x = ev.x;
                dnd_y = ev.y;
                if (!dnd_dragging && dx * dx + dy * dy >= 25)
                    dnd_dragging = true;
                if (dnd_dragging) {
                    desktop_hover(ev.x, ev.y);
                    bool over = dnd_over_files_window(ev.x, ev.y);
                    if (over != dnd_over_files) {
                        dnd_over_files = over;
                        app_files_set_drop_highlight(over);
                        fb_add_damage(0, 0, scr_w, scr_h);
                    }
                    fb_add_damage(dnd_x - 8, dnd_y - 8, ICON_W + 16, ICON_H + 16);
                    continue;
                }
            }
            if (menu_open && menu_widgets_ready) {
                rect_t card;
                menu_card_rect(&card);
                gui_event_t mev = ev;
                mev.x = ev.x - card.x;
                mev.y = ev.y - card.y;
                wg_event(&menu_root, &mev);
            }
            if (desktop_hover(ev.x, ev.y)) hover_changed = true;
            wm_handle_event(&ev);
            continue;
        }
        if (tray_popups_built) {
            wg_popup_t *pops[4] = { &tray_vol, &tray_net, &tray_batt, &tray_cal };
            for (int i = 3; i >= 0; i--) {
                if (!wg_popup_is_open(pops[i])) continue;
                if (wg_popup_event(pops[i], &ev)) continue;
            }
        }
        if (notif_center_event(&ev)) continue;
        if (dctx_handle_event(&ev)) continue;
        if (qs_handle_event(&ev)) continue;
        if (ev.type == EV_KEY_DOWN || ev.type == EV_MOUSE_MOVE ||
            ev.type == EV_MOUSE_DOWN) {
            if (g_menu_bar && g_menu_bar_win && g_menu_bar_win->visible &&
                wg_menubar_event(g_menu_bar, &ev)) continue;
        }
        if (ev.type == EV_MOUSE_DOWN && ev.button == 1) {
            int rslot;
            if (in_dock(ev.x, ev.y, &rslot) && rslot != 0 && rslot != 6) {
                int slot_w = dock_w / 7;
                int sx = dock_x + rslot * slot_w;
                dock_open_ctx(rslot, sx, dock_y - 140);
                continue;
            }
            if (ev.y >= topbar_h && !wm_window_at_point(ev.x, ev.y)) {
                dctx_open_at(ev.x, ev.y);
                continue;
            }
        }
        if (ev.type == EV_MOUSE_DOWN && ev.button == 0) {
            int tb = topbar_hit(ev.x, ev.y);
            if (tb == TB_NET || tb == TB_VOL || tb == TB_BATT) {
                qs_toggle();
                continue;
            }
        }
        if (ev.type == EV_MOUSE_DOWN) {
            if (menu_open && menu_widgets_ready) {
                rect_t card;
                menu_card_rect(&card);
                if (ev.x < card.x || ev.x >= card.x + card.w ||
                    ev.y < card.y || ev.y >= card.y + card.h) {
                    menu_open = false;   /* outside click dismisses */
                } else {
                    gui_event_t mev = ev;
                    mev.x = ev.x - card.x;
                    mev.y = ev.y - card.y;
                    if (wg_event(&menu_root, &mev)) continue;
                }
            }
            if (desktop_click(ev.x, ev.y)) continue;
        }
        if (ev.type == EV_KEY_DOWN) {
            /* Super/Win: toggle the Start menu on release, unless another key
             * was pressed while it was held (i.e. it was a shortcut). */
            if (ev.keycode == KEY_LEFT_META || ev.keycode == KEY_RIGHT_META) {
                meta_held = true;
                meta_consumed = false;
                continue;
            }
            if (meta_held) meta_consumed = true;
            if (((ev.modifiers & KMOD_META) && ev.keycode == KEY_SPACE) ||
                ev.keycode == KEY_F1) {
                menu_toggle();
                continue;
            }
            if (menu_open) {
                /* The widgets build lazily on first paint; keys can arrive
                 * before that first frame, so make sure they exist. */
                if (!menu_widgets_ready) menu_build_widgets();
                if (ev.keycode == KEY_DOWN) {
                    if (menu_visible_count > 0)
                        menu_hot = (menu_hot + 1) % menu_visible_count;
                    continue;
                }
                if (ev.keycode == KEY_UP) {
                    if (menu_visible_count > 0)
                        menu_hot = (menu_hot - 1 + menu_visible_count) % menu_visible_count;
                    continue;
                }
                if (ev.keycode == KEY_ENTER) {
                    if (menu_hot >= 0 && menu_hot < menu_visible_count) {
                        int idx = menu_visible[menu_hot];
                        menu_open = false;
                        desktop_launch(apps[idx].name);
                    }
                    continue;
                }
                if (ev.keycode == KEY_ESCAPE) {
                    if (wg_textfield_text(&menu_search)[0]) {
                        wg_textfield_set(&menu_search, "");
                        menu_filter_rebuild();
                    } else {
                        menu_open = false;
                    }
                    continue;
                }
                /* Everything else (printable, backspace) goes to the search
                 * field through the widget. */
                if (ev.ascii == '\b' || (ev.ascii >= 32 && ev.ascii < 127)) {
                    gui_event_t kev = ev;
                    kev.x = 0; kev.y = 0;
                    wg_event(&menu_root, &kev);
                    continue;
                }
            }
            /* Global app/window shortcuts. Ctrl+Alt combos stay inside the
             * desktop so they work from any window. */
            if ((ev.modifiers & KMOD_CTRL) && (ev.modifiers & KMOD_ALT)) {
                if (ev.keycode == KEY_T) { launch_terminal(); continue; }
                if (ev.keycode == KEY_B) { launch_browser(); continue; }
                if (ev.keycode == KEY_F) { app_open_files(); continue; }
                if (ev.keycode == KEY_E) { app_open_editor(); continue; }
            }
            if ((ev.modifiers & KMOD_CTRL) && ev.keycode == KEY_TAB) {
                wm_cycle_next();
                continue;
            }
            if ((ev.modifiers & KMOD_CTRL) && ev.keycode == KEY_W) {
                wm_window_t *fw = wm_focused();
                /* Offer the key to the window first: the browser closes its
                 * active tab on Ctrl+W, and only windows that don't consume
                 * the event should be closed outright. wm_handle_event is
                 * skipped by `continue`, so this is the single delivery. */
                if (fw && fw->event && fw->event(fw, &ev)) continue;
                if (fw) wm_close(fw);
                continue;
            }
            if ((ev.modifiers & KMOD_CTRL) && ev.keycode == KEY_M) {
                wm_window_t *fw = wm_focused();
                if (fw) {
                    if (fw->flags & WF_MINIMIZED) wm_restore(fw);
                    else wm_minimize(fw);
                    wm_raise(fw);
                    wm_invalidate_all();
                }
                continue;
            }
            if (((ev.modifiers & KMOD_CTRL) && (ev.modifiers & KMOD_SHIFT) &&
                 ev.keycode == KEY_S) || ev.keycode == KEY_PRINT_SCREEN) {
                app_open_screenshot();
                continue;
            }
            if ((ev.modifiers & KMOD_META) && ev.keycode == KEY_D) {
                wm_minimize_all();
                continue;
            }
            if ((ev.modifiers & KMOD_CTRL) && ev.keycode == KEY_ESCAPE) {
                menu_open = !menu_open;
                fb_add_damage(0, 0, scr_w, scr_h);
                continue;
            }
            if ((ev.modifiers & KMOD_ALT) && ev.keycode == KEY_F4) {
                wm_window_t *fw = wm_focused();
                if (fw) wm_close(fw);
                continue;
            }
            /* Snap: Win+Left/Right half, Win+Up maximize, Win+Down minimize */
            if ((ev.modifiers & KMOD_META) && wm_focused() &&
                (ev.keycode == KEY_LEFT || ev.keycode == KEY_RIGHT ||
                 ev.keycode == KEY_UP || ev.keycode == KEY_DOWN)) {
                wm_window_t *fw = wm_focused();
                if (ev.keycode == KEY_LEFT) { wm_snap_window(fw, EDGE_W); continue; }
                if (ev.keycode == KEY_RIGHT) { wm_snap_window(fw, EDGE_E); continue; }
                if (ev.keycode == KEY_UP) { wm_toggle_maximize(fw); continue; }
                if (ev.keycode == KEY_DOWN) {
                    if (fw->flags & WF_MAXIMIZED) { wm_toggle_maximize(fw); }
                    else wm_minimize(fw);
                    wm_invalidate_all();
                    continue;
                }
            }
            /* Dock slots: Super+1..7 (activate/focus/minimize/restore) */
            if ((ev.modifiers & KMOD_META) &&
                ev.keycode >= KEY_1 && ev.keycode <= KEY_7) {
                dock_activate(ev.keycode - KEY_1);
                continue;
            }
            /* Tray popups: Super+V/N/B/C, notification center: Super+H */
            if ((ev.modifiers & KMOD_META) &&
                (ev.keycode == KEY_V || ev.keycode == KEY_N ||
                 ev.keycode == KEY_B || ev.keycode == KEY_C)) {
                int which = ev.keycode == KEY_V ? 0 :
                            ev.keycode == KEY_N ? 1 :
                            ev.keycode == KEY_B ? 2 : 3;
                /* One tray popup at a time: opening another closes the rest,
                 * otherwise the popups stack and later toggles land on the
                 * wrong panel. */
                tray_close_all();
                tray_open(which, fb_get_info()->width - WG_POPUP_W - 10,
                          topbar_h + 8);
                continue;
            }
            if ((ev.modifiers & KMOD_META) && ev.keycode == KEY_H) {
                tray_close_all();
                notif_center_toggle();
                continue;
            }
            /* Super+L: lock the session (same path as the tray Lock button). */
            if ((ev.modifiers & KMOD_META) && ev.keycode == KEY_L) {
                tray_close_all();
                notif_center_open = false;
                login_lock();
                continue;
            }
            if ((ev.modifiers & KMOD_ALT) && ev.keycode == KEY_TAB) {
                if (ev.modifiers & KMOD_SHIFT) wm_cycle_prev();
                else wm_cycle_next();
                continue;
            }
            if ((ev.modifiers & KMOD_ALT) && ev.keycode == KEY_F4) {
                wm_window_t *f = wm_focused();
                if (f) wm_close(f);
                continue;
            }
        }
        if (ev.type == EV_KEY_UP) {
            if (ev.keycode == KEY_LEFT_META || ev.keycode == KEY_RIGHT_META) {
                if (!meta_consumed) {
                    menu_toggle();
                }
                meta_held = false;
                meta_consumed = false;
            }
            if (ev.keycode == KEY_LEFT_ALT || ev.keycode == KEY_RIGHT_ALT) {
                wm_alt_tab_end();
            }
        }
        power_state_t pwr_check;
        power_get_state(&pwr_check);
        if (pwr_check.is_standby) {
            power_set_standby(false);
            fb_add_damage(0, 0, scr_w, scr_h);
        }
        wm_handle_event(&ev);
    }

    /* Start-menu open/close transitions drive the slide animation. */
    static bool menu_open_prev;
    if (menu_open != menu_open_prev) {
        menu_open_prev = menu_open;
        menu_anim_ms = timer_get_ms();
        menu_anim_closing = !menu_open;
    }

    toast_update();
    tray_telemetry_tick();

    speaker_poll();
    server_poll();

    if (term_service_ptr) term_service_ptr();
    if (games_service_ptr) games_service_ptr();

    /* The clock only needs redrawing once a second */
    uint32_t secs = timer_get_seconds();
    bool clock_tick = false;
    if (secs != last_clock_s) {
        last_clock_s = secs;
        desktop_format_clock(clock_buf, sizeof(clock_buf), true);
        fb_add_damage(0, 0, scr_w, topbar_h + 20);
        clock_tick = true;

        /* Live real-time refresh for Power & Battery Manager, Network & Connectivity, and Browser about: pages */
        wm_window_t *pw = wm_find("Power & Battery Manager");
        if (pw) wm_invalidate(pw);
        wm_window_t *nw = wm_find("Network & Connectivity");
        if (nw) wm_invalidate(nw);
        app_browser_tick();

        /* Live real-time refresh for Power tray popup when open */
        if (tray_popups_built && wg_popup_is_open(&tray_batt)) {
            power_state_t ps;
            power_get_state(&ps);
            char b1[48], b2[48];
            bool has_battery = (ps.battery_percent > 0 || ps.voltage_mv > 0);
            if (has_battery) {
                snprintf(b1, sizeof(b1), "Battery: %u%%", ps.battery_percent);
                if (ps.is_charging) {
                    snprintf(b2, sizeof(b2), (ps.battery_percent >= 100) ? "AC power (Full)" : "AC power (Charging)");
                } else {
                    uint32_t mins = (ps.battery_percent * 40) / 60;
                    snprintf(b2, sizeof(b2), "On battery (~%uh %02um)", mins / 60, mins % 60);
                }
            } else {
                snprintf(b1, sizeof(b1), "AC Power: Online");
                snprintf(b2, sizeof(b2), "No ACPI battery (VM / Desktop)");
            }
            wg_popup_set_line(&tray_batt, 0, b1);
            wg_popup_set_line(&tray_batt, 1, b2);
        }

        /* Live real-time refresh for the Network tray popup when open:
         * SSID + signal strength follow the kernel's Wi-Fi state, and the
         * Bluetooth/ethernet lines follow their toggles. */
        if (tray_popups_built && wg_popup_is_open(&tray_net)) {
            net_state_t ns;
            net_get_state(&ns);
            char n0[48], n1[48];
            if (ns.wifi_enabled && ns.wifi_connected) {
                snprintf(n0, sizeof(n0), "Wi-Fi: %s", ns.wifi_ssid);
                snprintf(n1, sizeof(n1), "Signal %d%% (%d dBm)", ns.wifi_signal_pct, ns.wifi_dbm);
            } else {
                snprintf(n0, sizeof(n0), "Wi-Fi: off");
                snprintf(n1, sizeof(n1), "Bluetooth: %s", ns.bt_enabled ? "on" : "off");
            }
            wg_popup_set_line(&tray_net, 0, n0);
            wg_popup_set_line(&tray_net, 1, n1);
        }
    }

    /* ---- Frame gate: composite only when the scene changed ----------------
     * Input is always dispatched above, so click/key latency is unaffected;
     * idle frames skip the whole paint pass instead of rebuilding the
     * wallpaper + every window + chrome 60x a second. Anything without an
     * explicit trigger is swept up by a 250 ms heartbeat. A pure pointer
     * move is NOT a scene change: it takes the cursor fast path below. */
    static uint32_t last_build_ms;
    uint32_t now_ms = timer_get_ms();
    bool build = scene_event || hover_changed || clock_tick ||
                 (uint32_t)(now_ms - last_build_ms) >= 250;
    if (wm_any_dirty()) build = true;
    /* Window drags/resizes are pure mouse moves: without this they'd only
     * repaint on the 250 ms heartbeat and drag at ~4 fps. */
    if (wm_capture_active()) build = true;
    if (menu_open || menu_anim_closing) build = true;
    if (notif_center_open) build = true;
    if (toast_count > 0) build = true;
    if (dnd_dragging) build = true;
    if (tray_popups_built &&
        (wg_popup_is_open(&tray_vol) || wg_popup_is_open(&tray_net) ||
         wg_popup_is_open(&tray_batt) || wg_popup_is_open(&tray_cal)))
        build = true;
    {
        power_state_t pwr_gate;
        power_get_state(&pwr_gate);
        if (pwr_gate.is_standby) build = true;
    }
    if (!build) {
        /* Cursor-only fast path: the scene is unchanged but the pointer may
         * have moved. cursor_draw() restores the pixels under the old spot
         * and repaints the cursor at the new one, damaging just two small
         * rects — a mouse sweep costs a couple of 30x30 blits instead of a
         * full wallpaper + windows + chrome rebuild. */
        cursor_draw();
        fb_flush();
        return;
    }
    last_build_ms = now_ms;

    uint32_t *bb = fb_get_backbuffer();
    if (!bb) return;
    int stride = fb_get_stride();

    cursor_erase();

    bool wp_redraw = !wallpaper_done;
    if (wp_redraw) draw_wallpaper();
    blit_wallpaper(bb, stride);
    if (wp_redraw) fb_add_damage(0, 0, scr_w, scr_h);

    if (show_desktop_widget) {
        rect_t wid = { 18, topbar_h + 18, 224, 96 };
        ui_render_panel(bb, stride, &wid);
        draw_text_bb(bb, stride, font_bold(), wid.x + 14, wid.y + 12,
                     clock_buf, ui_theme.text);
        uint32_t up = timer_get_seconds();
        uint64_t tp = pmm_get_total_pages();
        uint64_t fp = pmm_get_free_pages();
        int ram_pct = (tp > 0) ? (int)(((tp - fp) * 100ULL) / tp) : 0;
        uint32_t ip = dhcp_get_ip();
        if (ip == 0) ip = ip_get_my_ip();
        char l1[48], l2[48];
        snprintf(l1, sizeof(l1), "Uptime: %um %us   RAM: %d%%", up / 60, up % 60, ram_pct);
        snprintf(l2, sizeof(l2), "IP: %u.%u.%u.%u  %s",
                 (unsigned)((ip >> 24) & 0xFFu), (unsigned)((ip >> 16) & 0xFFu),
                 (unsigned)((ip >> 8) & 0xFFu), (unsigned)(ip & 0xFFu),
                 server_is_mode() ? "[SERVER]" : "");
        draw_text_bb(bb, stride, font_ui(), wid.x + 14, wid.y + 42, l1, ui_theme.text_muted);
        draw_text_bb(bb, stride, font_ui(), wid.x + 14, wid.y + 64, l2, ui_theme.text_dim);
    }
    if (show_desktop_icons) draw_desktop_icons(bb, stride);
    dbgcmd_frame_tick();
    wm_compose();
    if (dnd_dragging) dnd_draw(bb, stride);
    draw_top_bar(bb, stride);
    draw_dock(bb, stride);
    draw_menu(bb, stride);
    draw_notifications(bb, stride);
    if (notif_center_open) draw_notif_center(bb, stride);
    if (dctx_open) dctx_draw(bb, stride);
    if (qs_open) qs_draw(bb, stride);

    /* Screen-space overlays (tray popups, menu bar) draw through one surface
     * that wraps the back buffer so menu-bar/popup internals never clip. */
    surface_t full_surf;
    memset(&full_surf, 0, sizeof(full_surf));
    full_surf.pixels = bb;
    full_surf.w = scr_w;
    full_surf.h = scr_h;
    full_surf.pitch = fb_get_stride() * 4;
    /* damage/damage_count/full_damage must start zeroed: popup painting
     * calls surface_damage() which reads and writes those fields. */

    draw_menu_bar_bb(bb, stride, &full_surf);
    if (tray_popups_built) {
        wg_popup_t *pops[4] = { &tray_vol, &tray_net, &tray_batt, &tray_cal };
        for (int i = 0; i < 4; i++) {
            if (!wg_popup_is_open(pops[i])) continue;
            wg_popup_paint(pops[i], &full_surf);
            fb_add_damage(pops[i]->x - 2, pops[i]->y - 2,
                          pops[i]->w + 4, pops[i]->h + 4);
        }
        tray_paint_calendar(&full_surf, &tray_cal);
    }

    /* Track component hover damages */
    static int prev_dock_hot = -1;
    static int prev_dock_pressed = -1;
    static int prev_menu_hot = -1;
    static bool prev_menu_open = false;
    static int prev_topbar_hot = -1;
    static int prev_topbar_pressed = -1;

    if (dock_hot != prev_dock_hot || dock_pressed != prev_dock_pressed) {
        int dx = dock_x - 10; if (dx < 0) dx = 0;
        int dy = dock_y - 10; if (dy < 0) dy = 0;
        fb_add_damage(dx, dy, dock_w + 20, dock_h + 20);
        prev_dock_hot = dock_hot;
        prev_dock_pressed = dock_pressed;
    }
    if (topbar_hot != prev_topbar_hot || topbar_pressed != prev_topbar_pressed) {
        fb_add_damage(0, 0, scr_w, topbar_h + 20);
        prev_topbar_hot = topbar_hot;
        prev_topbar_pressed = topbar_pressed;
    }

    /* Track the dock running-app dots (launch/exit/minimize of any slotted
     * app). Without this the dot only reached the screen when unrelated
     * damage happened to cover the dock. */
    {
        static bool prev_running[7] = {false};
        bool running[7] = {false};
        for (int i = 0; i < 7; i++)
            running[i] = (i == 0) ? menu_open : (dock_window_for(i) != NULL);
        int slot_w = dock_w / 7;
        for (int i = 0; i < 7; i++) {
            if (running[i] != prev_running[i]) {
                int cx = dock_x + slot_w / 2 + i * slot_w;
                fb_add_damage(cx - 24, dock_y + dock_h - 12, 48, 12);
                prev_running[i] = running[i];
            }
        }
    }

    if (menu_hot != prev_menu_hot || menu_open != prev_menu_open) {
        rect_t mcard;
        menu_card_rect(&mcard);
        int dmx = mcard.x - 6; if (dmx < 0) dmx = 0;
        int dmy = mcard.y - 6 - MENU_SLIDE; if (dmy < 0) dmy = 0;
        fb_add_damage(dmx, dmy, MENU_W + 12, MENU_H + 12 + MENU_SLIDE);
        fb_add_damage(0, 0, scr_w, topbar_h + 20);
        prev_menu_hot = menu_hot;
        prev_menu_open = menu_open;
    }
    static bool prev_icon_hot[APP_COUNT] = {false};
    for (int i = 0; i < icon_count && i < APP_COUNT; i++) {
        if (icons[i].hot != prev_icon_hot[i]) {
            fb_add_damage(icons[i].x, icons[i].y, 88, 86);
            prev_icon_hot[i] = icons[i].hot;
        }
    }

    /* Standby Mode display veil */
    power_state_t pwr_draw;
    power_get_state(&pwr_draw);
    if (pwr_draw.is_standby) {
        rect_t full = { 0, 0, scr_w, scr_h };
        draw_rect_aa(bb, stride, &full, RGB(0, 0, 0), 220);
        rect_t card = { (scr_w - 380) / 2, (scr_h - 160) / 2, 380, 160 };
        draw_round_rect(bb, stride, &card, 16, RGB(16, 22, 34), 245);
        draw_round_outline(bb, stride, &card, 16, RGB(70, 110, 175), 2, 255);
        draw_text_bb(bb, stride, font_bold(), card.x + 40, card.y + 26, "STANDBY MODE (LOW POWER)", RGB(120, 190, 255));
        draw_text_bb(bb, stride, font_ui(), card.x + 36, card.y + 60, "System suspended in energy-saving sleep state.", RGB(200, 220, 245));
        draw_text_bb(bb, stride, font_bold(), card.x + 42, card.y + 96, "Press any key or move mouse to resume", RGB(80, 225, 150));
        fb_add_damage(card.x - 4, card.y - 4, card.w + 8, card.h + 8);
    }

    cursor_draw();

    /* Present exactly once per frame: a mid-frame flush (after wm_compose)
     * pushed a half-painted frame — missing icons, chrome and cursor — then
     * pushed the rest, so the scanout caught partial frames and the desktop
     * flickered. c_gui_render_frame() pushes only the accumulated damage. */
    static int frame_no = 0;
    if (frame_no++ < 5) {
        fb_flush_all();
    } else {
        c_gui_render_frame();
    }

    /* Heartbeat breadcrumb: a stall or a dead desktop process is otherwise
     * invisible on the serial log during the black-screen investigations. */
    static uint32_t build_count;
    if ((++build_count & 1023) == 0)
        kprintf("[DESKTOP] build #%u\n", build_count);
}

void desktop_run(void) {
    uint32_t last_frame_ticks = timer_get_ticks();
    for (;;) {
        input_pump();
        uint32_t now = timer_get_ticks();
        uint32_t elapsed = now - last_frame_ticks;
        uint32_t target_ms = input_pending() ? 4 : 8;
        if (elapsed >= target_ms) {
            last_frame_ticks = now;
            desktop_tick();
        } else {
            /* Sleep in short slices until the next frame boundary so cursor
             * moves render at ~125-250 Hz without starving other tasks. */
            process_sleep(target_ms - elapsed);
        }
    }
}
