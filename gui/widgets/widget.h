#ifndef GUI_WIDGETS_WIDGET_H
#define GUI_WIDGETS_WIDGET_H

#include "rect.h"
#include "surface.h"
#include "text.h"
#include "../input.h"   /* explicit: -Iinclude shadows gui/input.h */

/* =========================================================================
 * MyOS widget toolkit
 *
 * Every widget embeds wg_widget_t as its first member. Widgets own their
 * own rects (in the parent surface's coordinate space), paint into the
 * surface they are handed, and receive events after the parent routes them.
 * Containers hold children as a linked sibling list.
 * ========================================================================= */

typedef struct wg_widget {
    rect_t r;
    struct wg_widget *parent;
    struct wg_widget *first_child;
    struct wg_widget *next_sibling;
    bool visible;
    bool focusable;
    bool focused;
    bool hovered;
    void (*paint)(struct wg_widget *, surface_t *);
    bool (*event)(struct wg_widget *, const gui_event_t *);
    void *state;
} wg_widget_t;

typedef void (*wg_action_fn)(wg_widget_t *, void *user);

void wg_init(wg_widget_t *w, rect_t r);
void wg_add(wg_widget_t *parent, wg_widget_t *child);
void wg_paint(wg_widget_t *w, surface_t *s);
bool wg_event(wg_widget_t *w, const gui_event_t *e);
wg_widget_t *wg_widget_at(wg_widget_t *w, int x, int y);
void wg_focus_next(wg_widget_t *root);

/* ---- Label ---- */
typedef struct {
    wg_widget_t w;
    const char *text;
    color_t color;
} wg_label_t;
void wg_label_init(wg_label_t *l, rect_t r, const char *text, color_t color);

/* ---- Button ---- */
typedef struct {
    wg_widget_t w;
    const char *label;
    bool active;              /* toggled/accented state */
    wg_action_fn on_click;
    void *user;
} wg_button_t;
void wg_button_init(wg_button_t *b, rect_t r, const char *label,
                    wg_action_fn on_click, void *user);

/* ---- Text field (single line, IME-free UTF-8) ---- */
#define WG_TEXT_MAX 96
typedef struct {
    wg_widget_t w;
    char buf[WG_TEXT_MAX];
    int len;
    const char *placeholder;
    wg_action_fn on_change;
    void *user;
} wg_textfield_t;
void wg_textfield_init(wg_textfield_t *t, rect_t r, const char *placeholder,
                       wg_action_fn on_change, void *user);
const char *wg_textfield_text(const wg_textfield_t *t);
void wg_textfield_set(wg_textfield_t *t, const char *s);

/* ---- Row (list item: icon delegate + title/desc) ---- */
typedef void (*wg_icon_fn)(surface_t *s, int x, int y, int size, int idx, void *user);

typedef struct {
    wg_widget_t w;
    const char *title;
    const char *desc;
    int tag;                  /* opaque caller id (e.g. app index) */
    wg_icon_fn icon;
    void *icon_user;
    wg_action_fn on_click;
    void *user;
} wg_row_t;

void wg_row_init(wg_row_t *row, rect_t r, const char *title, const char *desc,
                 int tag, wg_icon_fn icon, void *icon_user,
                 wg_action_fn on_click, void *user);

#endif
