#include "popup.h"
#include "theme.h"
#include "../drivers/framebuffer.h"
#include "../lib/string.h"
#include "../kernel/timer.h"

/* Open/close animation: durations in ms, open slide in pixels. Close slides
 * the panel up until it clears the top edge of the screen (tray popups are
 * always anchored at the top), all opaque and driven by timer_get_ms(). */
#define WG_POPUP_OPEN_MS  140
#define WG_POPUP_CLOSE_MS 160
#define WG_POPUP_SLIDE      6
#define WG_POPUP_PCT_W     34   /* space reserved for the slider's value label */

void wg_popup_init(wg_popup_t *p, const char *title) {
    if (!p) return;
    memset(p, 0, sizeof(*p));
    p->title = title;
    p->hot_row = -1;
    p->w = WG_POPUP_W;
    p->h = 40;
}

void wg_popup_set_line(wg_popup_t *p, int i, const char *s) {
    if (!p || i < 0 || i >= WG_POPUP_MAX_LINES) return;
    p->lines[i] = s;
    if (i >= p->line_count) p->line_count = i + 1;
}

void wg_popup_set_slider(wg_popup_t *p, bool enabled, int val,
                         wg_popup_action_fn on_change, void *user) {
    if (!p) return;
    p->has_slider = enabled;
    p->slider_val = val < 0 ? 0 : (val > 100 ? 100 : val);
    p->slider_on_change = on_change;
    p->slider_user = user;
}

void wg_popup_add_row(wg_popup_t *p, const char *label,
                      wg_popup_action_fn on_click, void *user) {
    if (!p || p->row_count >= WG_POPUP_MAX_ROWS || !label) return;
    p->rows[p->row_count].label = label;
    p->rows[p->row_count].on_click = on_click;
    p->rows[p->row_count].user = user;
    p->row_count++;
}

void wg_popup_set_extra_height(wg_popup_t *p, int h) {
    if (p) p->extra_h = h < 0 ? 0 : h;
}

void wg_popup_set_arrows(wg_popup_t *p, bool prev, bool next,
                         wg_popup_action_fn on_prev, wg_popup_action_fn on_next,
                         void *user) {
    if (!p) return;
    p->has_prev = prev;
    p->has_next = next;
    p->on_prev = on_prev;
    p->on_next = on_next;
    p->arrow_user = user;
}

static void place(wg_popup_t *p, int x, int y) {
    fb_info_t *fb = fb_get_info();
    int sw = fb ? (int)fb->width : 1024;
    int sh = fb ? (int)fb->height : 768;
    if (x + p->w > sw) x = sw - p->w;
    if (x < 0) x = 0;
    if (y + p->h > sh) y = y - p->h - 26;
    if (y < 0) y = 0;
    p->x = x;
    p->y = y;
}

void wg_popup_open(wg_popup_t *p, int x, int y) {
    if (!p) return;
    /* height: title + lines + slider + rows + padding */
    p->h = 30 + p->line_count * WG_POPUP_LINE_H + p->extra_h +
           (p->has_slider ? 26 : 0) + p->row_count * WG_POPUP_ROW_H + 10;
    p->open = true;
    p->closing = false;
    p->hot_row = -1;
    p->anim_ms = timer_get_ms();
    place(p, x, y);
}

void wg_popup_close(wg_popup_t *p) {
    if (!p || !p->open || p->closing) return;
    /* Kept open (and painting) while the slide-out runs; events are ignored
     * from here on, and wg_popup_paint clears `open` when it finishes. */
    p->closing = true;
    p->hot_row = -1;
    p->anim_ms = timer_get_ms();
}

bool wg_popup_is_open(const wg_popup_t *p) { return p && p->open; }

/* Vertical slide in pixels for the open/close animation. */
static int popup_slide(const wg_popup_t *p) {
    /* Popups with extra height host foreign overlay content (the calendar
     * grid) that desktop code draws at fixed offsets, so they stay put. */
    if (p->extra_h > 0) return 0;
    uint32_t now = timer_get_ms();
    uint32_t dt = now >= p->anim_ms ? now - p->anim_ms : 0;
    uint32_t dur = p->closing ? WG_POPUP_CLOSE_MS : WG_POPUP_OPEN_MS;
    uint32_t prog = dt >= dur ? 256 : (dt * 256) / dur;
    uint32_t e = 256 - ((256 - prog) * (256 - prog)) / 256;   /* ease-out */
    if (p->closing)
        return -(int)((uint32_t)(p->y + p->h) * e / 256);
    return -(int)(WG_POPUP_SLIDE * (256 - e) / 256);
}

/* True once the close slide-out has run to completion. */
static bool popup_finished(const wg_popup_t *p) {
    uint32_t now = timer_get_ms();
    uint32_t dt = now >= p->anim_ms ? now - p->anim_ms : 0;
    return dt >= WG_POPUP_CLOSE_MS;
}

static rect_t slider_rect(const wg_popup_t *p) {
    rect_t r = { p->x + 16, p->y + 30 + p->line_count * WG_POPUP_LINE_H + 4,
                 p->w - 32, 14 };
    return r;
}

static rect_t row_rect(const wg_popup_t *p, int i) {
    rect_t r = { p->x + 8,
                 p->y + 30 + p->line_count * WG_POPUP_LINE_H +
                 (p->has_slider ? 28 : 0) + i * WG_POPUP_ROW_H + 4,
                 p->w - 16, WG_POPUP_ROW_H - 4 };
    return r;
}

bool wg_popup_event(wg_popup_t *p, const gui_event_t *e) {
    if (!p || !p->open || !e) return false;
    /* A popup sliding out is inert: clicks fall through to the desktop. */
    if (p->closing) return false;
    rect_t body = { p->x, p->y, p->w, p->h };
    bool inside = e->x >= body.x && e->x < body.x + body.w &&
                  e->y >= body.y && e->y < body.y + body.h;

    /* Hover highlight tracks the pointer across the action rows. */
    if (e->type == EV_MOUSE_MOVE) {
        int hot = -1;
        for (int i = 0; i < p->row_count; i++) {
            rect_t r = row_rect(p, i);
            if (e->x >= r.x && e->x < r.x + r.w && e->y >= r.y && e->y < r.y + r.h) {
                hot = i;
                break;
            }
        }
        p->hot_row = hot;
        return inside;
    }

    if (e->type == EV_KEY_DOWN) {
        if (e->keycode == GUIKEY_ESCAPE) { wg_popup_close(p); return true; }
        if (e->keycode == GUIKEY_UP) {
            if (p->hot_row < 0) p->hot_row = p->row_count - 1;
            else if (p->hot_row > 0) p->hot_row--;
            return true;
        }
        if (e->keycode == GUIKEY_DOWN) {
            if (p->hot_row + 1 < p->row_count) p->hot_row++;
            return true;
        }
        if (e->keycode == GUIKEY_LEFT || e->keycode == GUIKEY_RIGHT) {
            if (e->keycode == GUIKEY_LEFT && p->has_prev && p->on_prev)
                p->on_prev(p, p->arrow_user);
            if (e->keycode == GUIKEY_RIGHT && p->has_next && p->on_next)
                p->on_next(p, p->arrow_user);
            return true;
        }
        if (e->keycode == GUIKEY_ENTER || e->ascii == '\r') {
            if (p->hot_row >= 0 && p->hot_row < p->row_count &&
                p->rows[p->hot_row].on_click)
                p->rows[p->hot_row].on_click(p, p->rows[p->hot_row].user);
            return true;
        }
    }

    if (e->type == EV_MOUSE_DOWN) {
        if (!inside) { wg_popup_close(p); return false; }
        if (p->has_slider) {
            rect_t sr = slider_rect(p);
            int tw = sr.w - WG_POPUP_PCT_W;   /* the painted track width */
            if (e->y >= sr.y - 4 && e->y < sr.y + sr.h + 4 &&
                e->x >= sr.x && e->x < sr.x + tw) {
                int v = (e->x - sr.x) * 100 / (tw > 0 ? tw : 1);
                if (v < 0) v = 0;
                if (v > 100) v = 100;
                p->slider_val = v;
                if (p->slider_on_change)
                    p->slider_on_change(p, p->slider_user);
                return true;
            }
        }
        for (int i = 0; i < p->row_count; i++) {
            rect_t r = row_rect(p, i);
            if (e->x >= r.x && e->x < r.x + r.w && e->y >= r.y && e->y < r.y + r.h) {
                if (p->rows[i].on_click) p->rows[i].on_click(p, p->rows[i].user);
                return true;
            }
        }
        if (p->has_prev) {
            rect_t pr = { p->x + 12, p->y + 6, 18, 16 };
            if (e->x >= pr.x && e->x < pr.x + pr.w && e->y >= pr.y && e->y < pr.y + pr.h) {
                if (p->on_prev) p->on_prev(p, p->arrow_user);
                return true;
            }
        }
        if (p->has_next) {
            rect_t nr = { p->x + p->w - 30, p->y + 6, 18, 16 };
            if (e->x >= nr.x && e->x < nr.x + nr.w && e->y >= nr.y && e->y < nr.y + nr.h) {
                if (p->on_next) p->on_next(p, p->arrow_user);
                return true;
            }
        }
        return true;
    }
    return inside;
}

void wg_popup_paint(wg_popup_t *p, surface_t *s) {
    if (!p || !p->open) return;
    if (p->closing && popup_finished(p)) {
        p->closing = false;
        p->open = false;
        return;
    }
    int dy = popup_slide(p);
    int px = p->x, py = p->y + dy;
    rect_t body = { px, py, p->w, p->h };
    ui_drop_shadow(s->pixels, s->pitch / 4, &body, 6);
    surface_rounded_fill(s, &body, RADIUS_CARD, TH_SURFACE);
    surface_rounded_outline(s, &body, RADIUS_CARD, TH_BORDER, 1);

    text_draw(s, font_bold(), px + 12, py + 8, p->title ? p->title : "",
              TH_TEXT_PRIMARY);
    if (p->has_prev)
        text_draw(s, font_bold(), px + 12, py + 6, "<", TH_TEXT_MUTED);
    if (p->has_next)
        text_draw(s, font_bold(), px + p->w - 30, py + 6, ">", TH_TEXT_MUTED);
    /* 1px rule under the header, matching menu separators */
    surface_fill_rect(s, &(rect_t){ px + 8, py + 27, p->w - 16, 1 }, TH_BORDER);

    int y = py + 30;
    for (int i = 0; i < p->line_count; i++) {
        if (p->lines[i])
            text_draw(s, font_ui(), px + 12, y, p->lines[i], TH_TEXT_MUTED);
        y += WG_POPUP_LINE_H;
    }
    if (p->has_slider) {
        rect_t sr = slider_rect(p);
        sr.y += dy;
        /* Track stops short of the value label so it stays inside the panel. */
        rect_t track = { sr.x, sr.y, sr.w - WG_POPUP_PCT_W, sr.h };
        surface_rounded_fill(s, &track, 7, TH_SURFACE_ALT);
        rect_t fill = { track.x, track.y,
                        track.w * p->slider_val / 100, track.h };
        surface_rounded_fill(s, &fill, 7, TH_ACCENT_PRIMARY);
        char pct[16];
        pct[0] = '\0';
        /* small percent label right of the track */
        int v = p->slider_val;
        char tmp[8];
        int n = 0;
        if (v == 0) tmp[n++] = '0';
        while (v > 0) { tmp[n++] = (char)('0' + v % 10); v /= 10; }
        for (int k = 0; k < n; k++) pct[k] = tmp[n - 1 - k];
        pct[n] = '%';
        pct[n + 1] = '\0';
        text_draw(s, font_ui(), track.x + track.w + 6, sr.y - 3, pct,
                  TH_TEXT_MUTED);
        y += 28;
    }
    for (int i = 0; i < p->row_count; i++) {
        rect_t r = row_rect(p, i);
        r.y += dy;
        if (i == p->hot_row)
            surface_rounded_fill(s, &r, 4, TH_SELECTION);
        text_draw(s, font_ui(), r.x + 8, r.y + 4, p->rows[i].label,
                  TH_TEXT_PRIMARY);
    }
}
