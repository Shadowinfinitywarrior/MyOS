#include "widget.h"
#include "../kernel/timer.h"
#include "../drivers/keyboard.h"
#include "theme.h"
#include "../lib/string.h"

void wg_init(wg_widget_t *w, rect_t r) {
    if (!w) return;
    w->r = r;
    w->parent = NULL;
    w->first_child = NULL;
    w->next_sibling = NULL;
    w->visible = true;
    w->focusable = false;
    w->focused = false;
    w->hovered = false;
    w->pressed = false;
    w->paint = NULL;
    w->event = NULL;
    w->state = NULL;
}

void wg_add(wg_widget_t *parent, wg_widget_t *child) {
    if (!parent || !child) return;
    child->parent = parent;
    child->next_sibling = NULL;
    if (!parent->first_child) {
        parent->first_child = child;
        return;
    }
    wg_widget_t *s = parent->first_child;
    while (s->next_sibling) s = s->next_sibling;
    s->next_sibling = child;
}

void wg_paint(wg_widget_t *w, surface_t *s) {
    if (!w || !w->visible) return;
    if (w->paint) w->paint(w, s);
    for (wg_widget_t *c = w->first_child; c; c = c->next_sibling) {
        if (c->visible && c->paint) c->paint(c, s);
    }
}

/* Point inside a widget's own rect. */
static bool wg_hit(const wg_widget_t *w, int x, int y) {
    return x >= w->r.x && x < w->r.x + w->r.w &&
           y >= w->r.y && y < w->r.y + w->r.h;
}

/* Give focus to one widget and take it away from its siblings. */
static void focus_grab(wg_widget_t *w) {
    if (!w) return;
    if (w->parent) {
        for (wg_widget_t *c = w->parent->first_child; c; c = c->next_sibling)
            c->focused = (c == w);
    }
    w->focused = true;
}

/* Cycle focus among a container's focusable children. Returns false when
 * there is nothing to focus, so callers can fall through to unhandled. */
static bool focus_cycle(wg_widget_t *root, bool forward) {
    if (!root) return false;
    wg_widget_t *list[64];
    int n = 0;
    for (wg_widget_t *c = root->first_child; c && n < 64; c = c->next_sibling)
        if (c->focusable && c->visible) list[n++] = c;
    if (n == 0) return false;
    int cur = -1;
    for (int i = 0; i < n; i++) if (list[i]->focused) cur = i;
    int nxt = forward ? (cur + 1) % n : (cur <= 0 ? n - 1 : cur - 1);
    for (int i = 0; i < n; i++) list[i]->focused = (i == nxt);
    return true;
}

void wg_focus_next(wg_widget_t *root) { focus_cycle(root, true); }

bool wg_event(wg_widget_t *w, const gui_event_t *e) {
    if (!w || !e) return false;

    /* Tab focus traversal at this level; Shift+Tab walks it backwards. */
    if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_TAB) {
        if (focus_cycle(w, (e->modifiers & KMOD_SHIFT) == 0)) return true;
    }

    /* Hover belongs to exactly one widget: clear the group before dispatch
     * so a pointer sweep across siblings never leaves two highlights lit. */
    if (e->type == EV_MOUSE_MOVE) {
        for (wg_widget_t *c = w->first_child; c; c = c->next_sibling) {
            if (!c->visible) continue;
            if (c->hovered) c->hovered = false;
            if (c->pressed) c->pressed = false;
        }
    }

    /* Children only consume events aimed at their rect; the text field is the
     * one widget that needs keys while focused. */
    for (wg_widget_t *c = w->first_child; c; c = c->next_sibling) {
        if (!c->visible) continue;
        if (e->type == EV_KEY_DOWN || e->type == EV_KEY_UP) {
            if (!c->focused) continue;
            if (c->event && c->event(c, e)) return true;
        } else if (e->x >= c->r.x && e->x < c->r.x + c->r.w &&
                   e->y >= c->r.y && e->y < c->r.y + c->r.h) {
            if (c->event && c->event(c, e)) return true;
        }
    }
    if (w->event) return w->event(w, e);
    return false;
}

wg_widget_t *wg_widget_at(wg_widget_t *w, int x, int y) {
    if (!w || !w->visible) return NULL;
    for (wg_widget_t *c = w->first_child; c; c = c->next_sibling) {
        if (x >= c->r.x && x < c->r.x + c->r.w &&
            y >= c->r.y && y < c->r.y + c->r.h)
            return c;
    }
    return NULL;
}

/* ============================ Label ==================================== */

static void label_paint(wg_widget_t *w, surface_t *s) {
    wg_label_t *l = (wg_label_t *)w;
    if (l->text) text_draw(s, font_ui(), w->r.x, w->r.y, l->text, l->color);
}

void wg_label_init(wg_label_t *l, rect_t r, const char *text, color_t color) {
    if (!l) return;
    wg_init(&l->w, r);
    l->w.paint = label_paint;
    l->text = text;
    l->color = color;
}

/* ============================ Button =================================== */

static void button_paint(wg_widget_t *w, surface_t *s) {
    wg_button_t *b = (wg_button_t *)w;
    bool active = b->active || b->w.pressed;
    ui_surface_button(s, &w->r, b->label, font_ui(), b->w.hovered, active,
                      TH_TEXT_PRIMARY);
    /* Focus ring: accent 1px border, the same indicator the text field
     * uses, so keyboard focus reads identically across widgets. */
    if (b->w.focused)
        surface_rounded_outline(s, &w->r, RADIUS_BUTTON, TH_ACCENT_PRIMARY, 1);
}

static bool button_event(wg_widget_t *w, const gui_event_t *e) {
    wg_button_t *b = (wg_button_t *)w;
    if (e->type == EV_MOUSE_MOVE) {
        bool inside = wg_hit(w, e->x, e->y);
        b->w.hovered = inside;
        if (!inside) b->w.pressed = false;
        return inside;
    }
    if (e->type == EV_MOUSE_DOWN) {
        bool inside = wg_hit(w, e->x, e->y);
        if (inside) {
            b->w.pressed = true;
            focus_grab(w);
            if (b->on_click) b->on_click(w, b->user);
        }
        return inside;
    }
    if (e->type == EV_MOUSE_UP) {
        b->w.pressed = false;
        return wg_hit(w, e->x, e->y);
    }
    if (e->type == EV_KEY_DOWN &&
        (e->ascii == '\r' || e->keycode == GUIKEY_ENTER ||
         e->keycode == GUIKEY_SPACE)) {
        if (b->on_click) b->on_click(w, b->user);
        return true;
    }
    return false;
}

void wg_button_init(wg_button_t *b, rect_t r, const char *label,
                    wg_action_fn on_click, void *user) {
    if (!b) return;
    wg_init(&b->w, r);
    b->w.paint = button_paint;
    b->w.event = button_event;
    b->w.focusable = true;
    b->label = label;
    b->active = false;
    b->on_click = on_click;
    b->user = user;
}

/* ============================ Text field =============================== */

static void field_paint(wg_widget_t *w, surface_t *s) {
    wg_textfield_t *t = (wg_textfield_t *)w;
    ui_surface_textfield(s, &w->r, t->len ? t->buf : NULL, t->placeholder,
                         t->w.focused);
    /* Hover (focus already gets the accent border from the theme helper). */
    if (!t->w.focused && t->w.hovered)
        surface_rounded_outline(s, &w->r, RADIUS_INPUT, TH_BTN_HOVER, 1);
    if (t->w.focused && (timer_get_ms() / 500) % 2 == 0) {
        int cx = w->r.x + 8 + text_width(font_ui(), t->buf);
        rect_t cur = { cx, w->r.y + 5, 2, w->r.h - 10 };
        surface_rounded_fill(s, &cur, 1, TH_ACCENT_PRIMARY);
    }
}

static bool field_event(wg_widget_t *w, const gui_event_t *e) {
    wg_textfield_t *t = (wg_textfield_t *)w;
    if (e->type == EV_MOUSE_MOVE) {
        t->w.hovered = wg_hit(w, e->x, e->y);
        return t->w.hovered;
    }
    if (e->type == EV_MOUSE_DOWN) {
        t->w.focused = true;
        focus_grab(w);
        return true;
    }
    if (e->type == EV_KEY_DOWN) {
        if (e->ascii == '\b' || e->keycode == GUIKEY_BACKSPACE) {
            if (t->len > 0) t->buf[--t->len] = '\0';
            if (t->on_change) t->on_change(w, t->user);
            return true;
        }
        if (e->ascii >= 32 && e->ascii < 127) {
            if (t->len < WG_TEXT_MAX - 1) {
                t->buf[t->len++] = (char)e->ascii;
                t->buf[t->len] = '\0';
            }
            if (t->on_change) t->on_change(w, t->user);
            return true;
        }
    }
    return false;
}

void wg_textfield_init(wg_textfield_t *t, rect_t r, const char *placeholder,
                       wg_action_fn on_change, void *user) {
    if (!t) return;
    wg_init(&t->w, r);
    t->w.paint = field_paint;
    t->w.event = field_event;
    t->w.focusable = true;
    t->len = 0;
    t->buf[0] = '\0';
    t->placeholder = placeholder;
    t->on_change = on_change;
    t->user = user;
}

const char *wg_textfield_text(const wg_textfield_t *t) {
    return t ? t->buf : "";
}

void wg_textfield_set(wg_textfield_t *t, const char *s) {
    if (!t || !s) return;
    int i = 0;
    for (; s[i] && i < WG_TEXT_MAX - 1; i++) t->buf[i] = s[i];
    t->buf[i] = '\0';
    t->len = i;
}

/* ============================ Row ======================================= */

static void row_paint(wg_widget_t *w, surface_t *s) {
    wg_row_t *row = (wg_row_t *)w;
    if (w->pressed) {
        surface_rounded_fill(s, &w->r, RADIUS_CARD, TH_ACCENT_PRIMARY);
    } else if (w->hovered) {
        surface_rounded_fill(s, &w->r, RADIUS_CARD, TH_SELECTION);
    }
    if (w->focused)
        surface_rounded_outline(s, &w->r, RADIUS_CARD, TH_ACCENT_PRIMARY, 1);
    if (row->icon) row->icon(s, w->r.x + 8, w->r.y + (w->r.h - 30) / 2, 30,
                             row->tag, row->icon_user);
    int tx = w->r.x + 48;
    if (row->title)
        text_draw(s, font_bold(), tx, w->r.y + 5, row->title, TH_TEXT_PRIMARY);
    if (row->desc)
        text_draw(s, font_ui(), tx, w->r.y + 22, row->desc, TH_TEXT_MUTED);
}

static bool row_event(wg_widget_t *w, const gui_event_t *e) {
    wg_row_t *row = (wg_row_t *)w;
    if (e->type == EV_MOUSE_MOVE) {
        bool inside = wg_hit(w, e->x, e->y);
        w->hovered = inside;
        if (!inside) w->pressed = false;
        return inside;
    }
    if (e->type == EV_MOUSE_DOWN) {
        bool inside = wg_hit(w, e->x, e->y);
        if (inside) {
            w->pressed = true;
            focus_grab(w);
            if (row->on_click) row->on_click(w, row->user);
        }
        return inside;
    }
    if (e->type == EV_MOUSE_UP) {
        w->pressed = false;
        return wg_hit(w, e->x, e->y);
    }
    if (e->type == EV_KEY_DOWN &&
        (e->ascii == '\r' || e->keycode == GUIKEY_ENTER ||
         e->keycode == GUIKEY_SPACE)) {
        if (row->on_click) row->on_click(w, row->user);
        return true;
    }
    return false;
}

void wg_row_init(wg_row_t *row, rect_t r, const char *title, const char *desc,
                 int tag, wg_icon_fn icon, void *icon_user,
                 wg_action_fn on_click, void *user) {
    if (!row) return;
    wg_init(&row->w, r);
    row->w.paint = row_paint;
    row->w.event = row_event;
    row->w.focusable = true;
    row->title = title;
    row->desc = desc;
    row->tag = tag;
    row->icon = icon;
    row->icon_user = icon_user;
    row->on_click = on_click;
    row->user = user;
}
