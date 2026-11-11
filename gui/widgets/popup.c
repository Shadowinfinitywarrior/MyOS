#include "popup.h"
#include "theme.h"
#include "../drivers/framebuffer.h"
#include "../lib/string.h"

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
    p->hot_row = -1;
    place(p, x, y);
}

void wg_popup_close(wg_popup_t *p) { if (p) p->open = false; }
bool wg_popup_is_open(const wg_popup_t *p) { return p && p->open; }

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
    rect_t body = { p->x, p->y, p->w, p->h };
    bool inside = e->x >= body.x && e->x < body.x + body.w &&
                  e->y >= body.y && e->y < body.y + body.h;

    if (e->type == EV_KEY_DOWN) {
        if (e->keycode == GUIKEY_ESCAPE) { wg_popup_close(p); return true; }
        if (e->keycode == GUIKEY_UP) {
            if (p->hot_row > 0) p->hot_row--;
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

    if (e->type == EV_MOUSE_MOVE && p->hot_row >= 0) {
        rect_t r = row_rect(p, p->hot_row);
        if (e->x < r.x || e->x >= r.x + r.w || e->y < r.y || e->y >= r.y + r.h)
            p->hot_row = -1;
    }

    if (e->type == EV_MOUSE_DOWN) {
        if (!inside) { wg_popup_close(p); return false; }
        if (p->has_slider) {
            rect_t sr = slider_rect(p);
            if (e->y >= sr.y - 4 && e->y < sr.y + sr.h + 4 &&
                e->x >= sr.x && e->x < sr.x + sr.w) {
                int v = (e->x - sr.x) * 100 / (sr.w > 0 ? sr.w : 1);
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
    rect_t body = { p->x, p->y, p->w, p->h };
    ui_drop_shadow(s->pixels, s->pitch, &body, 6);
    surface_rounded_fill(s, &body, 6, TH_SURFACE);
    surface_rounded_outline(s, &body, 6, TH_BORDER, 1);

    text_draw(s, font_bold(), p->x + 12, p->y + 8, p->title ? p->title : "",
              TH_TEXT_PRIMARY);
    if (p->has_prev)
        text_draw(s, font_bold(), p->x + 12, p->y + 6, "<", TH_TEXT_MUTED);
    if (p->has_next)
        text_draw(s, font_bold(), p->x + p->w - 30, p->y + 6, ">", TH_TEXT_MUTED);

    int y = p->y + 30;
    for (int i = 0; i < p->line_count; i++) {
        if (p->lines[i])
            text_draw(s, font_ui(), p->x + 12, y, p->lines[i], TH_TEXT_MUTED);
        y += WG_POPUP_LINE_H;
    }
    if (p->has_slider) {
        rect_t sr = slider_rect(p);
        surface_rounded_fill(s, &sr, 7, TH_SURFACE_ALT);
        rect_t fill = { sr.x, sr.y, sr.w * p->slider_val / 100, sr.h };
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
        text_draw(s, font_ui(), sr.x + sr.w + 6, sr.y - 3, pct, TH_TEXT_MUTED);
        y += 28;
    }
    for (int i = 0; i < p->row_count; i++) {
        rect_t r = row_rect(p, i);
        if (i == p->hot_row)
            surface_rounded_fill(s, &r, 4, TH_SELECTION);
        text_draw(s, font_ui(), r.x + 8, r.y + 4, p->rows[i].label,
                  TH_TEXT_PRIMARY);
    }
}
