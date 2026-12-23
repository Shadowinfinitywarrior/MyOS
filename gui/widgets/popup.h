#ifndef GUI_WIDGETS_POPUP_H
#define GUI_WIDGETS_POPUP_H

#include "rect.h"
#include "surface.h"
#include "../input.h"   /* -Iinclude shadows gui/input.h */

/* =========================================================================
 * Tray popup: a small clamped panel with status lines, an optional slider,
 * and action rows. Screen-space, painted on top of windows.
 *
 * Open and close are animated: `closing` popups stay `open` (so they keep
 * painting and keep the frame loop rebuilding) until the slide-out ends,
 * then painting clears them. Events are ignored while closing.
 * ====================================================================== */

#define WG_POPUP_MAX_LINES 4
#define WG_POPUP_MAX_ROWS  5
#define WG_POPUP_W         260
#define WG_POPUP_LINE_H    18
#define WG_POPUP_ROW_H     26

typedef struct wg_popup wg_popup_t;

typedef void (*wg_popup_action_fn)(wg_popup_t *p, void *user);

struct wg_popup {
    const char *title;
    bool open;
    int  x, y, w, h;
    int  hot_row;
    bool closing;             /* slide-out pending; still painted    */
    uint32_t anim_ms;         /* timer_get_ms() at open/close        */
    /* status lines */
    const char *lines[WG_POPUP_MAX_LINES];
    int line_count;
    /* slider */
    bool has_slider;
    int  slider_val;                 /* 0..100 */
    wg_popup_action_fn slider_on_change;
    void *slider_user;
    /* action rows */
    struct {
        const char *label;
        wg_popup_action_fn on_click;
        void *user;
    } rows[WG_POPUP_MAX_ROWS];
    int row_count;
    int  extra_h;                    /* extra body height (e.g. month grid) */
    bool has_prev, has_next;         /* calendar-style arrows */
    wg_popup_action_fn on_prev, on_next;
    void *arrow_user;
};

void wg_popup_init(wg_popup_t *p, const char *title);
void wg_popup_set_line(wg_popup_t *p, int i, const char *s);
void wg_popup_set_slider(wg_popup_t *p, bool enabled, int val,
                         wg_popup_action_fn on_change, void *user);
void wg_popup_add_row(wg_popup_t *p, const char *label,
                      wg_popup_action_fn on_click, void *user);
void wg_popup_set_arrows(wg_popup_t *p, bool prev, bool next,
                         wg_popup_action_fn on_prev, wg_popup_action_fn on_next,
                         void *user);
void wg_popup_set_extra_height(wg_popup_t *p, int h);
void wg_popup_open(wg_popup_t *p, int x, int y);
void wg_popup_close(wg_popup_t *p);
bool wg_popup_is_open(const wg_popup_t *p);
bool wg_popup_event(wg_popup_t *p, const gui_event_t *e);
void wg_popup_paint(wg_popup_t *p, surface_t *s);

#endif
