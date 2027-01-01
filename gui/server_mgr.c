#include "server_mgr.h"
#include "wm.h"
#include "theme.h"
#include "text.h"
#include "surface.h"
#include "rect.h"
#include "input.h"
#include "../graphics/graphics.h"
#include "../kernel/server.h"
#include "../kernel/timer.h"
#include "../net/httpd.h"
#include "../net/dhcp.h"
#include "../net/ip.h"
#include "../net/dns.h"
#include "../net/firewall.h"
#include "../lib/string.h"
#include "../lib/printf.h"

/* =========================================================================
 * MyOS Server Manager GUI
 * Properly draws inside `client` rect (below titlebar), translates screen
 * pointer coords to client-local coords in sm_event(), adapts to resize /
 * maximize, includes reusable 4-method scrollbar, and logs [SERVER_UI]
 * events on real clicks.
 * ========================================================================= */

#define SM_WIN_W     720
#define SM_WIN_H     480
#define SM_TAB_COUNT 4
#define SM_HDR_H     52
#define SM_TAB_H     34
#define SM_FOOT_H    26
#define SM_SB_W      14

static wm_window_t    *g_sm_win;
static int             g_sm_tab;
static char            g_sm_msg[80];
static ui_scrollbar_t  g_sm_sb;

static const char *const g_sm_tabs[SM_TAB_COUNT] = {
    "Overview", "Services", "HTTP Server", "Firewall"
};

static void sm_fmt_ip(uint32_t ip, char *buf, size_t cap) {
    snprintf(buf, cap, "%u.%u.%u.%u",
             (unsigned)((ip >> 24) & 0xFFu),
             (unsigned)((ip >> 16) & 0xFFu),
             (unsigned)((ip >> 8) & 0xFFu),
             (unsigned)(ip & 0xFFu));
}

static rect_t sm_sb_track(int ox, int oy, int cw, int ch) {
    int y0 = oy + SM_HDR_H + SM_TAB_H + 2;
    int vh = ch - SM_HDR_H - SM_TAB_H - SM_FOOT_H - 4;
    if (vh < 20) vh = 20;
    rect_t t = { ox + cw - SM_SB_W - 2, y0, SM_SB_W, vh };
    return t;
}

static int sm_content_height(int tab) {
    if (tab == 0) return 350;
    if (tab == 1) {
        int n = server_service_count();
        return 96 + n * 34;
    }
    if (tab == 2) return 380;
    return 240;
}

static void sm_draw_header(surface_t *s, int ox, int oy, int cw) {
    rect_t hdr = { ox, oy, cw, SM_HDR_H };
    surface_fill_rect(s, &hdr, ui_theme.surface_alt);
    rect_t sep = { ox, oy + SM_HDR_H - 1, cw, 1 };
    surface_fill_rect(s, &sep, ui_theme.border);

    int stride_px = s->pitch / 4;
    if (stride_px > 0) {
        gfx_draw_app_icon(s->pixels, stride_px, s->w, s->h, ox + 14, oy + 12, 28, GFX_ICON_MYOS);
    }

    text_draw(s, font_bold(), ox + 52, oy + 10, "Server Manager", ui_theme.text);
    text_draw(s, font_ui(), ox + 52, oy + 29,
              server_is_mode() ? "Mode: Server (headless defaults)" : "Mode: Desktop",
              server_is_mode() ? ui_theme.success : ui_theme.text_muted);

    bool http_on = httpd_is_running();
    rect_t badge = { ox + cw - 134, oy + 14, 120, 24 };
    surface_rounded_fill(s, &badge, ui_theme.radius_pill, ui_theme.surface);
    surface_rounded_outline(s, &badge, ui_theme.radius_pill,
                            http_on ? ui_theme.success : ui_theme.border, 1);
    const char *btxt = http_on ? "HTTPD ONLINE" : "HTTPD STOPPED";
    int bw = text_width(font_ui(), btxt);
    text_draw(s, font_ui(), badge.x + (badge.w - bw) / 2, badge.y + 5,
              btxt, http_on ? ui_theme.success : ui_theme.text_muted);
}

static void sm_draw_tabs(surface_t *s, int ox, int oy, int cw) {
    rect_t bar = { ox, oy + SM_HDR_H, cw, SM_TAB_H };
    surface_fill_rect(s, &bar, ui_theme.bg);
    rect_t sep = { ox, oy + SM_HDR_H + SM_TAB_H - 1, cw, 1 };
    surface_fill_rect(s, &sep, ui_theme.border);

    int tx = ox + 14;
    for (int i = 0; i < SM_TAB_COUNT; i++) {
        rect_t r = { tx, oy + SM_HDR_H + 5, 108, 24 };
        bool active = (i == g_sm_tab);
        ui_surface_button(s, &r, g_sm_tabs[i], active ? font_bold() : font_ui(),
                          false, active, ui_theme.text);
        tx += 116;
    }
}

static void sm_draw_overview(surface_t *s, int ox, int oy, int cw, int y0) {
    server_config_t cfg;
    server_get_config(&cfg);
    httpd_status_t hs;
    httpd_get_status(&hs);

    int uw = cw - SM_SB_W - 10;
    int col_w = (uw - 44) / 2;
    int sy = g_sm_sb.scroll_y;

    rect_t c1 = { ox + 16, oy + y0 + 14 - sy, col_w, 148 };
    ui_surface_card(s, &c1, "Server Profile");

    char line[96];
    text_draw(s, font_ui(), c1.x + 12, c1.y + 34,
              cfg.server_mode ? "Server Mode: Enabled" : "Server Mode: Disabled",
              cfg.server_mode ? ui_theme.success : ui_theme.text_muted);
    snprintf(line, sizeof(line), "Uptime: %u s", (unsigned)timer_get_seconds());
    text_draw(s, font_ui(), c1.x + 12, c1.y + 56, line, ui_theme.text);
    snprintf(line, sizeof(line), "Services: %d registered", server_service_count());
    text_draw(s, font_ui(), c1.x + 12, c1.y + 78, line, ui_theme.text_muted);

    rect_t btn_mode = { c1.x + 12, c1.y + 106, 160, 28 };
    ui_surface_button(s, &btn_mode,
                      cfg.server_mode ? "Disable Server Mode" : "Enable Server Mode",
                      font_ui(), false, cfg.server_mode != 0, ui_theme.text);

    rect_t c2 = { c1.x + c1.w + 12, oy + y0 + 14 - sy, col_w, 148 };
    ui_surface_card(s, &c2, "Network");

    uint32_t ip = dhcp_get_ip();
    if (ip == 0) ip = ip_get_my_ip();
    char ip_s[24], dns_s[24];
    sm_fmt_ip(ip, ip_s, sizeof(ip_s));
    sm_fmt_ip(dns_get_server(), dns_s, sizeof(dns_s));

    snprintf(line, sizeof(line), "IPv4: %s", ip_s);
    text_draw(s, font_ui(), c2.x + 12, c2.y + 34, line, ui_theme.text);
    snprintf(line, sizeof(line), "DNS:  %s", dns_s);
    text_draw(s, font_ui(), c2.x + 12, c2.y + 56, line, ui_theme.text_muted);
    snprintf(line, sizeof(line), "DHCP Retry: %s", cfg.auto_dhcp_retry ? "Auto" : "Manual");
    text_draw(s, font_ui(), c2.x + 12, c2.y + 78, line, ui_theme.text_muted);
    snprintf(line, sizeof(line), "HTTP Port: %u (%s)",
             (unsigned)(hs.port ? hs.port : cfg.httpd_port),
             hs.running ? "running" : "stopped");
    text_draw(s, font_ui(), c2.x + 12, c2.y + 100, line, ui_theme.text_muted);

    rect_t c3 = { ox + 16, oy + y0 + 174 - sy, uw - 32, 152 };
    ui_surface_card(s, &c3, "Active Listeners");

    text_draw(s, font_bold(), c3.x + 12, c3.y + 32, "PROTO", ui_theme.text_muted);
    text_draw(s, font_bold(), c3.x + 84, c3.y + 32, "PORT", ui_theme.text_muted);
    text_draw(s, font_bold(), c3.x + 152, c3.y + 32, "BIND", ui_theme.text_muted);
    text_draw(s, font_bold(), c3.x + 292, c3.y + 32, "STATE", ui_theme.text_muted);
    text_draw(s, font_bold(), c3.x + 412, c3.y + 32, "SERVICE", ui_theme.text_muted);

    server_listener_t list[8];
    int n = server_list_listeners(list, 8);
    if (n == 0) {
        text_draw(s, font_ui(), c3.x + 12, c3.y + 62,
                  "No active TCP/UDP listeners.", ui_theme.text_dim);
    }
    for (int i = 0; i < n && i < 4; i++) {
        int ry = c3.y + 56 + i * 22;
        char baddr[24];
        sm_fmt_ip(list[i].bind_ip, baddr, sizeof(baddr));
        text_draw(s, font_ui(), c3.x + 12, ry, list[i].proto == 6 ? "TCP" : "UDP", ui_theme.text);
        snprintf(line, sizeof(line), "%u", (unsigned)list[i].port);
        text_draw(s, font_ui(), c3.x + 84, ry, line, ui_theme.text);
        text_draw(s, font_ui(), c3.x + 152, ry, baddr, ui_theme.text_muted);
        text_draw(s, font_ui(), c3.x + 292, ry, list[i].state, ui_theme.success);
        text_draw(s, font_ui(), c3.x + 412, ry, list[i].service, ui_theme.text);
    }
}

static void sm_draw_services(surface_t *s, int ox, int oy, int cw, int y0) {
    int uw = cw - SM_SB_W - 10;
    int count = server_service_count();
    int sy = g_sm_sb.scroll_y;
    int card_h = 66 + count * 34;
    rect_t card = { ox + 16, oy + y0 + 14 - sy, uw - 32, card_h };
    ui_surface_card(s, &card, "Registered Services");

    text_draw(s, font_bold(), card.x + 12, card.y + 32, "SERVICE", ui_theme.text_muted);
    text_draw(s, font_bold(), card.x + 116, card.y + 32, "STATE", ui_theme.text_muted);
    text_draw(s, font_bold(), card.x + 206, card.y + 32, "PID/PORT", ui_theme.text_muted);
    text_draw(s, font_bold(), card.x + 296, card.y + 32, "DESCRIPTION", ui_theme.text_muted);

    for (int i = 0; i < count; i++) {
        server_service_info_t svc;
        if (server_service_get(i, &svc) != 0) continue;
        int ry = card.y + 56 + i * 34;
        if (i > 0) {
            rect_t sep = { card.x + 8, ry - 6, card.w - 16, 1 };
            surface_fill_rect(s, &sep, ui_theme.border);
        }

        const char *st = (svc.state == SERVER_SVC_RUNNING) ? "RUNNING" :
                         (svc.state == SERVER_SVC_ERROR)   ? "ERROR"   : "STOPPED";
        color_t st_col = (svc.state == SERVER_SVC_RUNNING) ? ui_theme.success :
                         (svc.state == SERVER_SVC_ERROR)   ? ui_theme.danger  : ui_theme.text_muted;

        text_draw(s, font_bold(), card.x + 12, ry + 3, svc.name, ui_theme.text);
        text_draw(s, font_ui(), card.x + 116, ry + 3, st, st_col);

        char pp[24];
        if (svc.port > 0) snprintf(pp, sizeof(pp), ":%u", (unsigned)svc.port);
        else if (svc.pid > 0) snprintf(pp, sizeof(pp), "pid %u", (unsigned)svc.pid);
        else snprintf(pp, sizeof(pp), "-");
        text_draw(s, font_ui(), card.x + 206, ry + 3, pp, ui_theme.text_muted);

        int desc_max_px = card.w - 490;
        if (desc_max_px > 60) {
            text_draw_n(s, font_ui(), card.x + 296, ry + 3, svc.desc, desc_max_px, ui_theme.text_dim);
        }

        rect_t b_start   = { card.x + card.w - 178, ry, 52, 22 };
        rect_t b_stop    = { card.x + card.w - 120, ry, 50, 22 };
        rect_t b_restart = { card.x + card.w - 64,  ry, 54, 22 };
        ui_surface_button(s, &b_start, "Start", font_ui(), false,
                          svc.state == SERVER_SVC_RUNNING, ui_theme.text);
        ui_surface_button(s, &b_stop, "Stop", font_ui(), false, false, ui_theme.text);
        ui_surface_button(s, &b_restart, "Rst", font_ui(), false, false, ui_theme.text);
    }
}

static void sm_draw_httpd(surface_t *s, int ox, int oy, int cw, int y0) {
    httpd_status_t hs;
    httpd_get_status(&hs);
    char line[96];
    int uw = cw - SM_SB_W - 10;
    int sy = g_sm_sb.scroll_y;

    rect_t c1 = { ox + 16, oy + y0 + 14 - sy, uw - 32, 118 };
    ui_surface_card(s, &c1, "HTTP Server Configuration");

    snprintf(line, sizeof(line), "Status: %s   Port: %u   Docroot: %s",
             hs.running ? "RUNNING" : "STOPPED",
             (unsigned)(hs.port ? hs.port : HTTPD_DEFAULT_PORT),
             hs.docroot[0] ? hs.docroot : "/var/www");
    text_draw(s, font_ui(), c1.x + 12, c1.y + 34, line, ui_theme.text);

    snprintf(line, sizeof(line), "Requests: %llu   Bytes: %llu   404s: %llu",
             (unsigned long long)hs.requests,
             (unsigned long long)hs.bytes_served,
             (unsigned long long)hs.errors_404);
    text_draw(s, font_ui(), c1.x + 12, c1.y + 56, line, ui_theme.text_muted);

    rect_t b_toggle = { c1.x + 12,  c1.y + 80, 108, 26 };
    rect_t b_p8080  = { c1.x + 128, c1.y + 80, 92,  26 };
    rect_t b_p80    = { c1.x + 228, c1.y + 80, 86,  26 };
    rect_t b_refr   = { c1.x + 322, c1.y + 80, 88,  26 };
    ui_surface_button(s, &b_toggle, hs.running ? "Stop HTTPD" : "Start HTTPD",
                      font_ui(), false, hs.running != 0, ui_theme.text);
    ui_surface_button(s, &b_p8080, "Port 8080", font_ui(), false,
                      hs.port == 8080, ui_theme.text);
    ui_surface_button(s, &b_p80, "Port 80", font_ui(), false,
                      hs.port == 80, ui_theme.text);
    ui_surface_button(s, &b_refr, "Refresh", font_ui(), false, false, ui_theme.text);

    rect_t c2 = { ox + 16, oy + y0 + 144 - sy, uw - 32, 210 };
    ui_surface_card(s, &c2, "Recent Request Log");

    if (hs.log_count == 0) {
        text_draw(s, font_ui(), c2.x + 12, c2.y + 38,
                  "No HTTP requests logged yet. Try http://127.0.0.1:8080",
                  ui_theme.text_dim);
    } else {
        uint32_t start = (hs.log_head + HTTPD_LOG_CAP - hs.log_count) % HTTPD_LOG_CAP;
        int show = (hs.log_count > 8) ? 8 : (int)hs.log_count;
        for (int i = 0; i < show; i++) {
            uint32_t idx = (start + hs.log_count - (uint32_t)show + (uint32_t)i) % HTTPD_LOG_CAP;
            text_draw_n(s, font_mono(), c2.x + 12, c2.y + 34 + i * 20,
                        hs.last_log[idx], c2.w - 24, ui_theme.text_muted);
        }
    }
}

static void sm_draw_firewall(surface_t *s, int ox, int oy, int cw, int y0) {
    server_config_t cfg;
    server_get_config(&cfg);
    int uw = cw - SM_SB_W - 10;
    int sy = g_sm_sb.scroll_y;

    rect_t card = { ox + 16, oy + y0 + 14 - sy, uw - 32, 200 };
    ui_surface_card(s, &card, "Firewall & Access Policy");

    text_draw(s, font_ui(), card.x + 12, card.y + 38,
              cfg.fw_default_in ? "Default Inbound Policy: ACCEPT" :
                                  "Default Inbound Policy: DROP",
              cfg.fw_default_in ? ui_theme.success : ui_theme.warning);
    text_draw(s, font_ui(), card.x + 12, card.y + 62,
              "Toggle inbound packet handling for TCP/UDP server ports.",
              ui_theme.text_muted);

    rect_t b_acc  = { card.x + 12,  card.y + 92, 134, 28 };
    rect_t b_drop = { card.x + 154, card.y + 92, 134, 28 };
    ui_surface_button(s, &b_acc, "Default: ACCEPT", font_ui(), false,
                      cfg.fw_default_in != 0, ui_theme.text);
    ui_surface_button(s, &b_drop, "Default: DROP", font_ui(), false,
                      cfg.fw_default_in == 0, ui_theme.text);

    text_draw(s, font_ui(), card.x + 12, card.y + 142,
              "Recommended Server Mode port: 8080/tcp (or 80/tcp).", ui_theme.text_dim);
    text_draw(s, font_ui(), card.x + 12, card.y + 164,
              "Config is persisted in storage.c across reboots.", ui_theme.text_dim);
}

static void sm_paint(wm_window_t *win, surface_t *s, const rect_t *client) {
    (void)win;
    int ox = client ? client->x : 0;
    int oy = client ? client->y : 0;
    int cw = client ? client->w : s->w;
    int ch = client ? client->h : s->h;

    rect_t full = { ox, oy, cw, ch };
    surface_fill_rect(s, &full, ui_theme.bg);

    int y0 = SM_HDR_H + SM_TAB_H;
    g_sm_sb.view_h = ch - y0 - SM_FOOT_H;
    if (g_sm_sb.view_h < 40) g_sm_sb.view_h = 40;
    g_sm_sb.content_h = sm_content_height(g_sm_tab);
    ui_scrollbar_clamp(&g_sm_sb);

    /* Body content clipped by painting header, tabs, and footer over it */
    if (g_sm_tab == 0) sm_draw_overview(s, ox, oy, cw, y0);
    else if (g_sm_tab == 1) sm_draw_services(s, ox, oy, cw, y0);
    else if (g_sm_tab == 2) sm_draw_httpd(s, ox, oy, cw, y0);
    else sm_draw_firewall(s, ox, oy, cw, y0);

    rect_t sb_tr = sm_sb_track(ox, oy, cw, ch);
    ui_scrollbar_draw(s, &sb_tr, &g_sm_sb);

    /* Fixed chrome painted on top so scrolled content never bleeds over header/footer */
    sm_draw_header(s, ox, oy, cw);
    sm_draw_tabs(s, ox, oy, cw);

    rect_t fsep = { ox, oy + ch - SM_FOOT_H, cw, 1 };
    surface_fill_rect(s, &fsep, ui_theme.border);
    rect_t foot = { ox, oy + ch - SM_FOOT_H + 1, cw, SM_FOOT_H - 1 };
    surface_fill_rect(s, &foot, ui_theme.surface);
    text_draw(s, font_ui(), ox + 14, oy + ch - SM_FOOT_H + 6,
              g_sm_msg[0] ? g_sm_msg : "Ready", ui_theme.text_muted);
}

static bool sm_event(wm_window_t *win, const gui_event_t *ev) {
    if (!win || !ev) return false;
    int cw = win->client.w > 0 ? win->client.w : SM_WIN_W;
    int ch = win->client.h > 0 ? win->client.h : SM_WIN_H;

    /* Keyboard scrolling */
    if (ev->type == EV_KEY_DOWN) {
        if (ui_scrollbar_handle_key(&g_sm_sb, (int)ev->keycode, 30)) {
            wm_invalidate(win);
            return true;
        }
        return false;
    }

    /* Translate screen coords -> client-local coords */
    int lx = ev->x - win->client.x;
    int ly = ev->y - win->client.y;

    rect_t sb_tr = sm_sb_track(0, 0, cw, ch);
    if (ui_scrollbar_handle_mouse(&g_sm_sb, &sb_tr, (int)ev->type, lx, ly, (int)ev->scroll)) {
        wm_invalidate(win);
        return true;
    }

    if (ev->type != EV_MOUSE_DOWN) return false;

    /* Tab strip hit test */
    if (ly >= SM_HDR_H + 5 && ly < SM_HDR_H + 29) {
        int tx = 14;
        for (int i = 0; i < SM_TAB_COUNT; i++) {
            if (lx >= tx && lx < tx + 108) {
                g_sm_tab = i;
                g_sm_sb.scroll_y = 0;
                kprintf("[SERVER_UI] tab -> %s\n", g_sm_tabs[i]);
                wm_invalidate(win);
                return true;
            }
            tx += 116;
        }
    }

    int y0 = SM_HDR_H + SM_TAB_H;
    int sy = g_sm_sb.scroll_y;
    int uw = cw - SM_SB_W - 10;

    if (g_sm_tab == 0) {
        rect_t btn_mode = { 28, y0 + 14 + 106 - sy, 160, 28 };
        if (rect_contains_point(&btn_mode, lx, ly)) {
            bool on = !server_is_mode();
            server_set_mode(on);
            snprintf(g_sm_msg, sizeof(g_sm_msg), "Server Mode %s", on ? "enabled" : "disabled");
            kprintf("[SERVER_UI] Server Mode %s\n", on ? "ON" : "OFF");
            wm_invalidate(win);
            return true;
        }
    } else if (g_sm_tab == 1) {
        int card_x = 16;
        int card_w = uw - 32;
        int count = server_service_count();
        for (int i = 0; i < count; i++) {
            server_service_info_t svc;
            if (server_service_get(i, &svc) != 0) continue;
            int ry = y0 + 14 + 56 + i * 34 - sy;
            rect_t b_start   = { card_x + card_w - 178, ry, 52, 22 };
            rect_t b_stop    = { card_x + card_w - 120, ry, 50, 22 };
            rect_t b_restart = { card_x + card_w - 64,  ry, 54, 22 };
            if (rect_contains_point(&b_start, lx, ly)) {
                int rc = server_service_start(svc.name);
                snprintf(g_sm_msg, sizeof(g_sm_msg), "%s start: %s",
                         svc.name, rc == 0 ? "ok" : "failed");
                kprintf("[SERVER_UI] start %s rc=%d\n", svc.name, rc);
                wm_invalidate(win);
                return true;
            }
            if (rect_contains_point(&b_stop, lx, ly)) {
                int rc = server_service_stop(svc.name);
                snprintf(g_sm_msg, sizeof(g_sm_msg), "%s stop: %s",
                         svc.name, rc == 0 ? "ok" : "failed");
                kprintf("[SERVER_UI] stop %s rc=%d\n", svc.name, rc);
                wm_invalidate(win);
                return true;
            }
            if (rect_contains_point(&b_restart, lx, ly)) {
                int rc = server_service_restart(svc.name);
                snprintf(g_sm_msg, sizeof(g_sm_msg), "%s restart: %s",
                         svc.name, rc == 0 ? "ok" : "failed");
                kprintf("[SERVER_UI] restart %s rc=%d\n", svc.name, rc);
                wm_invalidate(win);
                return true;
            }
        }
    } else if (g_sm_tab == 2) {
        rect_t b_toggle = { 28,  y0 + 14 + 80 - sy, 108, 26 };
        rect_t b_p8080  = { 144, y0 + 14 + 80 - sy, 92,  26 };
        rect_t b_p80    = { 244, y0 + 14 + 80 - sy, 86,  26 };
        rect_t b_refr   = { 338, y0 + 14 + 80 - sy, 88,  26 };
        server_config_t cfg;
        server_get_config(&cfg);
        if (rect_contains_point(&b_toggle, lx, ly)) {
            if (httpd_is_running()) {
                (void)server_service_stop("httpd");
                snprintf(g_sm_msg, sizeof(g_sm_msg), "HTTP server stopped");
                kprintf("[SERVER_UI] httpd stop\n");
            } else {
                int rc = server_service_start("httpd");
                snprintf(g_sm_msg, sizeof(g_sm_msg), "HTTP server start: %s",
                         rc == 0 ? "listening" : "failed");
                kprintf("[SERVER_UI] httpd start rc=%d\n", rc);
            }
            wm_invalidate(win);
            return true;
        }
        if (rect_contains_point(&b_p8080, lx, ly)) {
            cfg.httpd_port = 8080;
            (void)server_set_config(&cfg);
            snprintf(g_sm_msg, sizeof(g_sm_msg), "HTTP port set to 8080");
            kprintf("[SERVER_UI] httpd port -> 8080\n");
            wm_invalidate(win);
            return true;
        }
        if (rect_contains_point(&b_p80, lx, ly)) {
            cfg.httpd_port = 80;
            (void)server_set_config(&cfg);
            snprintf(g_sm_msg, sizeof(g_sm_msg), "HTTP port set to 80");
            kprintf("[SERVER_UI] httpd port -> 80\n");
            wm_invalidate(win);
            return true;
        }
        if (rect_contains_point(&b_refr, lx, ly)) {
            snprintf(g_sm_msg, sizeof(g_sm_msg), "Log refreshed");
            kprintf("[SERVER_UI] log refresh\n");
            wm_invalidate(win);
            return true;
        }
    } else if (g_sm_tab == 3) {
        rect_t b_acc  = { 28,  y0 + 14 + 92 - sy, 134, 28 };
        rect_t b_drop = { 170, y0 + 14 + 92 - sy, 134, 28 };
        server_config_t cfg;
        server_get_config(&cfg);
        if (rect_contains_point(&b_acc, lx, ly)) {
            cfg.fw_default_in = FW_ACCEPT;
            (void)server_set_config(&cfg);
            snprintf(g_sm_msg, sizeof(g_sm_msg), "Inbound policy set to ACCEPT");
            kprintf("[SERVER_UI] fw default -> ACCEPT\n");
            wm_invalidate(win);
            return true;
        }
        if (rect_contains_point(&b_drop, lx, ly)) {
            cfg.fw_default_in = FW_DROP;
            (void)server_set_config(&cfg);
            snprintf(g_sm_msg, sizeof(g_sm_msg), "Inbound policy set to DROP");
            kprintf("[SERVER_UI] fw default -> DROP\n");
            wm_invalidate(win);
            return true;
        }
    }
    return false;
}

static void sm_close(wm_window_t *win) {
    if (win == g_sm_win) g_sm_win = NULL;
}

void app_open_server_mgr(void) {
    if (g_sm_win) {
        wm_restore(g_sm_win);
        wm_raise(g_sm_win);
        wm_focus(g_sm_win);
        wm_invalidate(g_sm_win);
        return;
    }
    wm_window_t *w = wm_create("Server Manager", 180, 96, SM_WIN_W, SM_WIN_H);
    if (!w) return;
    w->paint = sm_paint;
    w->event = sm_event;
    w->on_close = sm_close;
    g_sm_win = w;
    g_sm_sb.scroll_y = 0;
    g_sm_sb.dragging = false;
    kprintf("[SERVER_UI] opened\n");
    wm_raise(w);
    wm_focus(w);
    wm_invalidate(w);
}
