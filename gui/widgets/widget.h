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
    bool pressed;             /* pointer held down inside the widget  */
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
/* Move focus to the next focusable child of `root` (tab order). */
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

/* ---- Menu bar + dropdowns ----------------------------------------------
 *
 * A menu is a transient popup clamped to the screen, owned by a small static
 * stack: opening a submenu pushes, Esc/outside-click dismisses. Items may
 * carry a shortcut string, a checkmark, or a nested submenu. Menu bars anchor
 * the top-level menus; applications create them in their chrome.
 *
 * Open and close are animated: `closing` menus stay on the stack for the
 * length of the slide-out and are then swept (removed + `open` cleared), so
 * a menu is inert but still painted while it animates away. */

#define WG_MENU_MAX_ITEMS 12
#define WG_MENU_MAX_DEPTH 4

typedef struct wg_menu wg_menu_t;

typedef struct {
    const char *label;
    const char *shortcut;      /* right-aligned hint text, may be NULL  */
    bool        separator;     /* renders a 1px rule instead of a row   */
    bool        checkmark;     /* renders a leading check mark          */
    bool        enabled;
    wg_menu_t  *submenu;       /* NULL unless this item opens a submenu */
    wg_action_fn on_click;
    void       *user;
} wg_menu_item_t;

struct wg_menu {
    const char       *title;
    wg_menu_item_t    items[WG_MENU_MAX_ITEMS];
    int               item_count;
    bool              open;
    int               hot;         /* hover/selection index, -1 none    */
    int               x, y;        /* popup origin (screen coords)      */
    wg_menu_t        *parent;
    bool              closing;     /* slide-out pending; still painted  */
    uint32_t          anim_ms;     /* timer_get_ms() at open/close      */
};

/* Menu-bar tab: one title in a window's menu bar. */
typedef struct {
    const char *title;
    wg_menu_t  *menu;
} wg_menubar_item_t;

typedef struct {
    wg_widget_t w;
    wg_menubar_item_t tabs[8];
    int tab_count;
    int active_tab;             /* -1 when the bar is idle             */
    int hot_tab;                /* hovered tab, -1 none                */
} wg_menubar_t;

void wg_menubar_init(wg_menubar_t *bar, rect_t r);
void wg_menubar_activate(wg_menubar_t *bar);
bool wg_menubar_add(wg_menubar_t *bar, const char *title, wg_menu_t *menu);

/* Menu lifecycle. `x,y` is the popup origin (usually below the tab). */
void wg_menu_open(wg_menu_t *m, int x, int y);
void wg_menu_close(wg_menu_t *m);
void wg_menu_close_all(void);
bool wg_menu_any_open(void);

/* Route one event to the open menu stack + the menu bar. Returns true when
 * consumed. Menus paint and work in screen coordinates. */
bool wg_menubar_event(wg_menubar_t *bar, const gui_event_t *e);

/* Paint the bar and any open menu stack onto a back buffer (screen space). */
void wg_menubar_paint(wg_menubar_t *bar, surface_t *s);

#endif
