#include "widget.h"
#include "theme.h"
#include "../drivers/framebuffer.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../drivers/keyboard.h"
#include "../kernel/timer.h"

/* =========================================================================
 * Menu bar + dropdown menus
 *
 * Screen-space model: the menu bar sits in the window chrome; popups are
 * transient surfaces kept on a small static stack so submenus, Esc and
 * outside-click behaviour compose. All geometry is clamped to the screen.
 * Open/close are animated with a short geometric slide driven by
 * timer_get_ms(); closing menus stay on the stack (inert but painted)
 * until the slide-out finishes and the stack sweep reclaims them.
 * ====================================================================== */

#define WG_MENU_ROW_H  24
#define WG_MENU_PAD    6
#define WG_MENU_MIN_W 150

/* Open/close animation: durations in ms, slide in pixels. */
#define WG_MENU_OPEN_MS  150
#define WG_MENU_CLOSE_MS 110
#define WG_MENU_SLIDE     8

static void menu_place(wg_menu_t *m);

static wg_menubar_t *g_active_bar;
static wg_menu_t    *g_stack[WG_MENU_MAX_DEPTH];
static int           g_depth;

static uint32_t anim_now(void) { return timer_get_ms(); }

static uint32_t anim_elapsed(uint32_t start) {
    uint32_t now = anim_now();
    return now >= start ? now - start : 0;
}

void wg_menubar_init(wg_menubar_t *bar, rect_t r) {
    if (!bar) return;
    wg_init(&bar->w, r);
    bar->tab_count = 0;
    bar->active_tab = -1;
    bar->hot_tab = -1;
}

void wg_menubar_activate(wg_menubar_t *bar) { g_active_bar = bar; }

bool wg_menubar_add(wg_menubar_t *bar, const char *title, wg_menu_t *menu) {
    if (!bar || !menu || bar->tab_count >= 8 || !title) return false;
    bar->tabs[bar->tab_count].title = title;
    bar->tabs[bar->tab_count].menu = menu;
    bar->tab_count++;
    return true;
}

/* ---- stack ------------------------------------------------------------- */

/* Reclaim closing menus whose slide-out has finished. */
static void stack_sweep(void) {
    while (g_depth > 0) {
        wg_menu_t *t = g_stack[g_depth - 1];
        if (!t->closing) break;
        if (anim_elapsed(t->anim_ms) < WG_MENU_CLOSE_MS) break;
        t->closing = false;
        t->open = false;
        g_depth--;
    }
}

/* Mark every open menu as sliding out; they stay on the stack so the paint
 * pass still draws them, and stack_sweep reclaims them afterwards. */
static void stack_close_all(void) {
    uint32_t now = anim_now();
    for (int i = 0; i < g_depth; i++) {
        wg_menu_t *m = g_stack[i];
        m->hot = -1;
        if (!m->closing) {
            m->closing = true;
            m->anim_ms = now;
        }
    }
    if (g_active_bar) g_active_bar->active_tab = -1;
}

static void stack_push(wg_menu_t *m) {
    if (!m) return;
    if (g_depth >= WG_MENU_MAX_DEPTH) {
        /* Only stale ghosts can fill the stack this fast; drop the oldest. */
        g_stack[0]->closing = false;
        g_stack[0]->open = false;
        for (int i = 1; i < g_depth; i++) g_stack[i - 1] = g_stack[i];
        g_depth--;
    }
    g_stack[g_depth++] = m;
    m->open = true;
    m->closing = false;
    m->hot = -1;
    m->anim_ms = anim_now();
}

/* Topmost interactive (non-closing) menu, or NULL when only ghosts remain. */
static wg_menu_t *stack_top(void) {
    for (int i = g_depth - 1; i >= 0; i--)
        if (!g_stack[i]->closing) return g_stack[i];
    return NULL;
}

static int stack_index_of(const wg_menu_t *m) {
    for (int i = 0; i < g_depth; i++)
        if (g_stack[i] == m) return i;
    return -1;
}

/* Menu depth counting only interactive entries: a top-level menu always has
 * interactive depth 0 even when closing ghosts sit below it on the stack. */
static int stack_depth_of(const wg_menu_t *m) {
    int idx = stack_index_of(m);
    if (idx < 0) return -1;
    int n = 0;
    for (int i = 0; i <= idx; i++)
        if (!g_stack[i]->closing) n++;
    return n - 1;
}

/* Nearest interactive menu below `m` on the stack (its parent). */
static wg_menu_t *stack_parent_of(wg_menu_t *m) {
    int idx = stack_index_of(m);
    for (int i = idx - 1; i >= 0; i--)
        if (!g_stack[i]->closing) return g_stack[i];
    return NULL;
}

/* Pop everything above `m` immediately (submenu swaps stay snappy). */
static void close_submenus_of(wg_menu_t *m) {
    while (g_depth > 0 && g_stack[g_depth - 1] != m) {
        g_stack[g_depth - 1]->open = false;
        g_stack[g_depth - 1]->hot = -1;
        g_stack[g_depth - 1]->closing = false;
        g_depth--;
    }
}

static void menu_open_at(wg_menu_t *m, int x, int y, bool keyboard) {
    if (!m) return;
    stack_sweep();
    stack_close_all();
    m->x = x;
    m->y = y;
    menu_place(m);
    stack_push(m);
    if (keyboard) {
        for (int i = 0; i < m->item_count; i++)
            if (!m->items[i].separator && m->items[i].enabled) {
                m->hot = i;
                break;
            }
    }
}

void wg_menu_open(wg_menu_t *m, int x, int y) { menu_open_at(m, x, y, false); }

void wg_menu_close(wg_menu_t *m) {
    if (!m) return;
    /* Close this menu and everything above it on the stack. */
    for (int i = 0; i < g_depth; i++) {
        if (g_stack[i] == m) {
            uint32_t now = anim_now();
            for (int k = i; k < g_depth; k++) {
                if (!g_stack[k]->closing) {
                    g_stack[k]->closing = true;
                    g_stack[k]->anim_ms = now;
                }
                g_stack[k]->hot = -1;
            }
            /* A dismissed top-level menu releases the bar highlight; a
             * submenu leaves its parent (still open) highlighted. */
            if (i == 0 && g_active_bar) g_active_bar->active_tab = -1;
            return;
        }
    }
    m->open = false;
}

void wg_menu_close_all(void) {
    stack_sweep();
    stack_close_all();
}

bool wg_menu_any_open(void) {
    stack_sweep();
    for (int i = 0; i < g_depth; i++)
        if (!g_stack[i]->closing) return true;
    return false;
}

/* ---- geometry -------------------------------------------------------- */

static int menu_width(const wg_menu_t *m) {
    int w = WG_MENU_MIN_W;
    for (int i = 0; i < m->item_count; i++) {
        const wg_menu_item_t *it = &m->items[i];
        if (it->separator) continue;
        int iw = WG_MENU_PAD + 16 + 12 + text_width(font_ui(), it->label) + 12;
        if (it->submenu) iw += 12;
        if (it->shortcut) iw += text_width(font_ui(), it->shortcut) + 12;
        if (iw > w) w = iw;
    }
    return w;
}

static int menu_height(const wg_menu_t *m) {
    int h = WG_MENU_PAD * 2;
    for (int i = 0; i < m->item_count; i++)
        h += m->items[i].separator ? 9 : WG_MENU_ROW_H;
    return h;
}

static int scr_w_clamp(void) {
    fb_info_t *fb = fb_get_info();
    return fb ? (int)fb->width : 1024;
}

static int scr_h_clamp(void) {
    fb_info_t *fb = fb_get_info();
    return fb ? (int)fb->height : 768;
}

/* Clamp a popup so it fits the screen; flip up/left when it would overflow. */
static void menu_place(wg_menu_t *m) {
    int w = menu_width(m);
    int h = menu_height(m);
    int x = m->x;
    int y = m->y;
    if (x + w > scr_w_clamp()) x = scr_w_clamp() - w;
    if (y + h > scr_h_clamp()) y = m->y - h - WG_MENU_ROW_H - 4;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    m->x = x;
    m->y = y;
}

/* Place a submenu to the right of its parent row, flipping left if needed. */
static void submenu_place(wg_menu_t *sub, wg_menu_t *parent, int row) {
    int pw = menu_width(parent);
    sub->x = parent->x + pw - 2;
    sub->y = parent->y + WG_MENU_PAD + row * WG_MENU_ROW_H - 4;
    if (sub->x + menu_width(sub) > scr_w_clamp())
        sub->x = parent->x - menu_width(sub) + 2;
    menu_place(sub);
}

static rect_t menu_rect(const wg_menu_t *m) {
    rect_t r = { m->x, m->y, menu_width(m), menu_height(m) };
    return r;
}

/* Vertical slide in pixels for the open/close animation. Open: -8..0
 * (drops into place), close: 0..-8 (slides up toward the anchor). Eased,
 * opaque, framerate-independent. */
static int menu_slide(const wg_menu_t *m) {
    uint32_t dur = m->closing ? WG_MENU_CLOSE_MS : WG_MENU_OPEN_MS;
    uint32_t dt = anim_elapsed(m->anim_ms);
    uint32_t p = dt >= dur ? 256 : (dt * 256) / dur;
    uint32_t e = 256 - ((256 - p) * (256 - p)) / 256;   /* ease-out quad */
    if (m->closing) return -(int)(WG_MENU_SLIDE * e / 256);
    return -(int)(WG_MENU_SLIDE * (256 - e) / 256);
}

/* Index of the first enabled, non-separator item (-1 when none). */
static int menu_first_enabled(const wg_menu_t *m) {
    for (int i = 0; i < m->item_count; i++)
        if (!m->items[i].separator && m->items[i].enabled) return i;
    return -1;
}

/* Walk `dir` steps from `from`, skipping separators and disabled items;
 * returns -1 when the menu has no selectable item. */
static int menu_step_hot(const wg_menu_t *m, int from, int dir) {
    int n = m->item_count;
    if (n <= 0) return -1;
    int i = from;
    if (i < 0) i = dir > 0 ? -1 : n;
    for (int k = 0; k < n; k++) {
        i = (i + dir + n) % n;
        if (!m->items[i].separator && m->items[i].enabled) return i;
    }
    return -1;
}

static int row_at(const wg_menu_t *m, int px, int py) {
    if (px < m->x || px >= m->x + menu_width(m)) return -1;
    int y = m->y + WG_MENU_PAD;
    for (int i = 0; i < m->item_count; i++) {
        int h = m->items[i].separator ? 9 : WG_MENU_ROW_H;
        if (py >= y && py < y + h) return m->items[i].separator ? -1 : i;
        y += h;
    }
    return -1;
}

/* ---- painting -------------------------------------------------------- */

static void paint_menu(wg_menu_t *m, surface_t *s) {
    rect_t r = menu_rect(m);
    if (r.w <= 0 || r.h <= 0) return;
    int dy = menu_slide(m);
    r.y += dy;
    int my = m->y + dy;
    ui_drop_shadow(s->pixels, s->pitch / 4, &r, 6);
    surface_rounded_fill(s, &r, RADIUS_CARD, TH_SURFACE);
    surface_rounded_outline(s, &r, RADIUS_CARD, TH_BORDER, 1);

    int y = my + WG_MENU_PAD;
    for (int i = 0; i < m->item_count; i++) {
        const wg_menu_item_t *it = &m->items[i];
        if (it->separator) {
            rect_t line = { m->x + WG_MENU_PAD, y + 4, r.w - WG_MENU_PAD * 2, 1 };
            surface_fill_rect(s, &line, TH_BORDER);
            y += 9;
            continue;
        }
        int h = WG_MENU_ROW_H;
        rect_t row = { m->x + 2, y, r.w - 4, h };
        if (i == m->hot && it->enabled)
            surface_rounded_fill(s, &row, 4, TH_SELECTION);

        int tx = m->x + WG_MENU_PAD + 14;
        if (it->checkmark) {
            /* vector check: two segments */
            color_t cc = TH_TEXT_PRIMARY;
            int cx = m->x + WG_MENU_PAD, cy = y + 12;
            surface_fill_rect(s, &(rect_t){cx + 1, cy - 3, 3, 3}, cc);
            surface_fill_rect(s, &(rect_t){cx + 3, cy - 1, 3, 3}, cc);
            surface_fill_rect(s, &(rect_t){cx + 5, cy - 4, 3, 3}, cc);
            surface_fill_rect(s, &(rect_t){cx + 6, cy - 7, 3, 3}, cc);
            surface_fill_rect(s, &(rect_t){cx + 7, cy - 10, 3, 3}, cc);
        }
        color_t fg = it->enabled ? TH_TEXT_PRIMARY : TH_TEXT_MUTED;
        text_draw(s, font_ui(), tx, y + 4, it->label, fg);
        if (it->shortcut)
            text_draw(s, font_ui(), m->x + r.w - WG_MENU_PAD - 12 -
                      text_width(font_ui(), it->shortcut), y + 4,
                      it->shortcut, TH_TEXT_MUTED);
        if (it->submenu) {
            /* right-pointing triangle */
            color_t tc = fg;
            int ax = m->x + r.w - WG_MENU_PAD - 12;
            surface_fill_rect(s, &(rect_t){ax, y + 8, 2, 8}, tc);
            surface_fill_rect(s, &(rect_t){ax + 2, y + 10, 2, 4}, tc);
            surface_fill_rect(s, &(rect_t){ax + 4, y + 12, 2, 2}, tc);
        }
        y += h;
    }
}

void wg_menubar_paint(wg_menubar_t *bar, surface_t *s) {
    if (!bar || !s) return;
    stack_sweep();
    /* the bar itself */
    int tx = bar->w.r.x + 6;
    for (int i = 0; i < bar->tab_count; i++) {
        int tw = text_width(font_ui(), bar->tabs[i].title) + 14;
        rect_t tab = { tx, bar->w.r.y + 2, tw, bar->w.r.h - 4 };
        if (i == bar->active_tab) {
            surface_rounded_fill(s, &tab, 4, TH_SELECTION);
        } else if (i == bar->hot_tab) {
            surface_rounded_fill(s, &tab, 4, TH_SURFACE_ALT);
            surface_rounded_outline(s, &tab, 4, TH_BORDER, 1);
        }
        text_draw(s, font_ui(), tx + 7, bar->w.r.y + 7, bar->tabs[i].title,
                  i == bar->active_tab ? TH_TEXT_PRIMARY :
                  (i == bar->hot_tab ? TH_TEXT_PRIMARY : TH_TEXT_MUTED));
        tx += tw;
    }
    /* open menus, deepest last */
    for (int i = 0; i < g_depth; i++) paint_menu(g_stack[i], s);
}

/* ---- events ---------------------------------------------------------- */

bool wg_menubar_event(wg_menubar_t *bar, const gui_event_t *e) {
    if (!bar || !e) return false;
    stack_sweep();

    /* Topmost interactive menu gets the event first (submenus live above
     * parents). Closing ghosts still on the stack are inert. */
    wg_menu_t *top = stack_top();
    int top_idx = top ? stack_index_of(top) : -1;
    int top_depth = top ? stack_depth_of(top) : -1;
    if (top) {
        if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_ESCAPE) {
            wg_menu_close(top);
            return true;
        }
        rect_t r = menu_rect(top);
        bool inside = e->x >= r.x && e->x < r.x + r.w &&
                      e->y >= r.y && e->y < r.y + r.h;
        if (e->type == EV_MOUSE_MOVE) {
            if (inside) {
                top->hot = row_at(top, e->x, e->y);
                if (top->hot >= 0) {
                    wg_menu_item_t *it = &top->items[top->hot];
                    if (it->submenu) {
                        bool shown = g_depth >= 2 &&
                                     g_stack[g_depth - 1] == it->submenu;
                        if (!shown) {
                            close_submenus_of(top);
                            submenu_place(it->submenu, top, top->hot);
                            stack_push(it->submenu);
                        }
                    } else if (g_depth > top_idx + 1) {
                        close_submenus_of(top);
                    }
                }
                return true;
            }
            if (top_depth > 0) {
                /* moved onto the parent menu? re-target */
                wg_menu_t *parent = stack_parent_of(top);
                if (parent &&
                    e->x >= parent->x && e->x < parent->x + menu_width(parent) &&
                    e->y >= parent->y && e->y < parent->y + menu_height(parent)) {
                    close_submenus_of(parent);
                    parent->hot = row_at(parent, e->x, e->y);
                }
            }
            /* Pointer outside every open menu: fall through to the bar-level
             * handlers below (tab hover highlight, hover-switch). */
        }
        if (e->type == EV_MOUSE_DOWN) {
            if (inside) {
                int row = row_at(top, e->x, e->y);
                top->hot = row;
                if (row >= 0) {
                    wg_menu_item_t *it = &top->items[row];
                    if (it->enabled && !it->submenu) {
                        wg_action_fn fn = it->on_click;
                        void *u = it->user;
                        stack_close_all();
                        if (fn) fn(NULL, u);
                        return true;
                    }
                    if (it->submenu && g_depth <= top_idx + 1) {
                        close_submenus_of(top);
                        submenu_place(it->submenu, top, row);
                        stack_push(it->submenu);
                    }
                }
                return true;
            }
            /* outside any open menu: dismiss and fall through to the bar */
            stack_close_all();
        }
        /* Submenu navigation: Left steps back out, Right steps in. */
        if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_LEFT) {
            if (top_depth > 0) { wg_menu_close(top); return true; }
        }
        if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_RIGHT) {
            if (top_depth > 0 && top->hot >= 0 &&
                top->items[top->hot].submenu) {
                wg_menu_t *sub = top->items[top->hot].submenu;
                close_submenus_of(top);
                submenu_place(sub, top, top->hot);
                stack_push(sub);
                sub->hot = menu_first_enabled(sub);
                return true;
            }
        }
        if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_UP) {
            int h = menu_step_hot(top, top->hot, -1);
            if (h >= 0) top->hot = h;
            return true;
        }
        if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_DOWN) {
            int h = menu_step_hot(top, top->hot, +1);
            if (h >= 0) top->hot = h;
            return true;
        }
        if (e->type == EV_KEY_DOWN &&
            (e->keycode == GUIKEY_ENTER || e->ascii == '\r')) {
            if (top->hot >= 0) {
                wg_menu_item_t *it = &top->items[top->hot];
                if (it->enabled && it->submenu) {
                    wg_menu_t *sub = it->submenu;
                    close_submenus_of(top);
                    submenu_place(sub, top, top->hot);
                    stack_push(sub);
                    sub->hot = menu_first_enabled(sub);
                    return true;
                }
                if (it->enabled) {
                    wg_action_fn fn = it->on_click;
                    void *u = it->user;
                    stack_close_all();
                    if (fn) fn(NULL, u);
                    return true;
                }
            }
            return true;
        }
    }

    /* Keyboard activation: F10 toggles the bar; arrows drive an open menu. */
    if (e->type == EV_KEY_DOWN && g_active_bar) {
        wg_menubar_t *kb = g_active_bar;
        if (e->keycode == KEY_F10) {
            if (wg_menu_any_open()) { stack_close_all(); return true; }
            if (kb->tab_count > 0) {
                menu_open_at(kb->tabs[0].menu, kb->w.r.x,
                             kb->w.r.y + kb->w.r.h + 2, true);
                kb->active_tab = 0;
                return true;
            }
        }
        if (top && top_depth == 0) {
            if (e->keycode == KEY_RIGHT || e->keycode == KEY_LEFT) {
                int t = kb->active_tab;
                if (t < 0) t = 0;
                int nt = (t + (e->keycode == KEY_RIGHT ? 1 : kb->tab_count - 1)) % kb->tab_count;
                kb->active_tab = nt;
                menu_open_at(kb->tabs[nt].menu, kb->w.r.x,
                             kb->w.r.y + kb->w.r.h + 2, true);
                kb->active_tab = nt;
                return true;
            }
        }
        if (e->keycode == GUIKEY_ESCAPE) {
            stack_close_all();
            return true;
        }
    }

    /* No menu open (or dismissed): the bar's tabs open top-level menus. */
    if (e->type == EV_MOUSE_DOWN) {
        int tx = bar->w.r.x + 6;
        for (int i = 0; i < bar->tab_count; i++) {
            int tw = text_width(font_ui(), bar->tabs[i].title) + 14;
            rect_t tab = { tx, bar->w.r.y + 2, tw, bar->w.r.h - 4 };
            if (e->x >= tab.x && e->x < tab.x + tab.w &&
                e->y >= tab.y && e->y < tab.y + tab.h) {
                wg_menu_open(bar->tabs[i].menu, tab.x, tab.y + tab.h + 2);
                g_active_bar = bar;
                bar->active_tab = i;
                return true;
            }
            tx += tw;
        }
    }
    /* Tab hover highlight (no menu is open, or one is but the pointer sweeps
     * the bar anyway). */
    if (e->type == EV_MOUSE_MOVE) {
        int hov = -1;
        int tx = bar->w.r.x + 6;
        for (int i = 0; i < bar->tab_count; i++) {
            int tw = text_width(font_ui(), bar->tabs[i].title) + 14;
            rect_t tab = { tx, bar->w.r.y + 2, tw, bar->w.r.h - 4 };
            if (e->x >= tab.x && e->x < tab.x + tab.w &&
                e->y >= bar->w.r.y && e->y <= bar->w.r.y + bar->w.r.h)
                hov = i;
            tx += tw;
        }
        bar->hot_tab = hov;
    }
    if (e->type == EV_MOUSE_MOVE && bar->active_tab >= 0 &&
        top && top_depth == 0 &&
        top == bar->tabs[bar->active_tab].menu) {
        /* hover-switch tabs while one menu is open */
        int tx = bar->w.r.x + 6;
        for (int i = 0; i < bar->tab_count; i++) {
            int tw = text_width(font_ui(), bar->tabs[i].title) + 14;
            rect_t tab = { tx, bar->w.r.y + 2, tw, bar->w.r.h - 4 };
            if (e->y <= bar->w.r.y + bar->w.r.h &&
                e->x >= tab.x && e->x < tab.x + tab.w && i != bar->active_tab) {
                wg_menu_open(bar->tabs[i].menu, tab.x, tab.y + tab.h + 2);
                bar->active_tab = i;
                return true;
            }
            tx += tw;
        }
    }
    return false;
}
