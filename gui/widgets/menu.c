#include "widget.h"
#include "theme.h"
#include "../drivers/framebuffer.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../drivers/keyboard.h"

/* =========================================================================
 * Menu bar + dropdown menus
 *
 * Screen-space model: the menu bar sits in the window chrome; popups are
 * transient surfaces kept on a small static stack so submenus, Esc and
 * outside-click behaviour compose. All geometry is clamped to the screen.
 * ====================================================================== */

#define WG_MENU_ROW_H  24
#define WG_MENU_PAD    6
#define WG_MENU_MIN_W 150

static void menu_place(wg_menu_t *m);

static wg_menubar_t *g_active_bar;
static wg_menu_t    *g_stack[WG_MENU_MAX_DEPTH];
static int           g_depth;

void wg_menubar_init(wg_menubar_t *bar, rect_t r) {
    if (!bar) return;
    wg_init(&bar->w, r);
    bar->tab_count = 0;
    bar->active_tab = -1;
}

void wg_menubar_activate(wg_menubar_t *bar) { g_active_bar = bar; }

bool wg_menubar_add(wg_menubar_t *bar, const char *title, wg_menu_t *menu) {
    if (!bar || !menu || bar->tab_count >= 8 || !title) return false;
    bar->tabs[bar->tab_count].title = title;
    bar->tabs[bar->tab_count].menu = menu;
    bar->tab_count++;
    return true;
}

static void stack_reset(void) {
    for (int i = 0; i < g_depth; i++) {
        g_stack[i]->open = false;
        g_stack[i]->hot = -1;
    }
    g_depth = 0;
    if (g_active_bar) g_active_bar->active_tab = -1;
}

static void stack_push(wg_menu_t *m) {
    if (!m) return;
    if (g_depth < WG_MENU_MAX_DEPTH) g_stack[g_depth++] = m;
    m->open = true;
    m->hot = -1;
}

void wg_menu_open(wg_menu_t *m, int x, int y) {
    if (!m) return;
    stack_reset();
    m->x = x;
    m->y = y;
    menu_place(m);
    stack_push(m);
}

void wg_menu_close(wg_menu_t *m) {
    if (!m) return;
    /* Close this menu and everything above it on the stack. */
    for (int i = 0; i < g_depth; i++) {
        if (g_stack[i] == m) {
            for (int k = i; k < g_depth; k++) {
                g_stack[k]->open = false;
                g_stack[k]->hot = -1;
            }
            g_depth = i;
            if (g_active_bar) g_active_bar->active_tab = -1;
            return;
        }
    }
    m->open = false;
}

void wg_menu_close_all(void) { stack_reset(); }

bool wg_menu_any_open(void) { return g_depth > 0; }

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
    ui_drop_shadow(s->pixels, s->pitch, &r, 6);
    surface_rounded_fill(s, &r, 6, TH_SURFACE);
    surface_rounded_outline(s, &r, 6, TH_BORDER, 1);

    int y = m->y + WG_MENU_PAD;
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
    /* the bar itself */
    int tx = bar->w.r.x + 6;
    for (int i = 0; i < bar->tab_count; i++) {
        int tw = text_width(font_ui(), bar->tabs[i].title) + 14;
        rect_t tab = { tx, bar->w.r.y + 2, tw, bar->w.r.h - 4 };
        if (i == bar->active_tab)
            surface_rounded_fill(s, &tab, 4, TH_SELECTION);
        text_draw(s, font_ui(), tx + 7, bar->w.r.y + 7, bar->tabs[i].title,
                  i == bar->active_tab ? TH_TEXT_PRIMARY : TH_TEXT_MUTED);
        tx += tw;
    }
    /* open menus, deepest last */
    for (int i = 0; i < g_depth; i++) paint_menu(g_stack[i], s);
}

/* ---- events ---------------------------------------------------------- */

static void close_submenus_of(wg_menu_t *m) {
    while (g_depth > 0 && g_stack[g_depth - 1] != m) {
        g_stack[g_depth - 1]->open = false;
        g_stack[g_depth - 1]->hot = -1;
        g_depth--;
    }
}

bool wg_menubar_event(wg_menubar_t *bar, const gui_event_t *e) {
    if (!bar || !e) return false;

    /* Topmost open menu gets the event first (submenus live above parents). */
    if (g_depth > 0) {
        wg_menu_t *top = g_stack[g_depth - 1];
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
                    if (it->submenu && g_depth >= 1 &&
                        (g_depth < 2 || g_stack[1] != it->submenu)) {
                        close_submenus_of(top);
                        submenu_place(it->submenu, top, top->hot);
                        stack_push(it->submenu);
                    } else if (!it->submenu && g_depth >= 2) {
                        close_submenus_of(top);
                    }
                }
            } else if (g_depth >= 2) {
                /* moved onto the parent menu? re-target */
                wg_menu_t *parent = g_stack[g_depth - 2];
                if (e->x >= parent->x && e->x < parent->x + menu_width(parent) &&
                    e->y >= parent->y && e->y < parent->y + menu_height(parent)) {
                    close_submenus_of(parent);
                    parent->hot = row_at(parent, e->x, e->y);
                }
            }
            return inside;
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
                        stack_reset();
                        if (fn) fn(NULL, u);
                        return true;
                    }
                    if (it->submenu && g_depth < 2) {
                        submenu_place(it->submenu, top, row);
                        stack_push(it->submenu);
                    }
                }
                return true;
            }
            /* outside any open menu: dismiss and fall through to the bar */
            stack_reset();
        }
        if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_UP) {
            int n = top->item_count;
            for (int k = 1; k <= n; k++) {
                int idx = (top->hot - k + n) % n;
                if (!top->items[idx].separator) { top->hot = idx; break; }
            }
            return true;
        }
        if (e->type == EV_KEY_DOWN && e->keycode == GUIKEY_DOWN) {
            int n = top->item_count;
            for (int k = 1; k <= n; k++) {
                int idx = (top->hot + k + n) % n;
                if (!top->items[idx].separator) { top->hot = idx; break; }
            }
            return true;
        }
        if (e->type == EV_KEY_DOWN &&
            (e->keycode == GUIKEY_ENTER || e->ascii == '\r')) {
            if (top->hot >= 0) {
                wg_menu_item_t *it = &top->items[top->hot];
                if (it->enabled && it->submenu) {
                    submenu_place(it->submenu, top, top->hot);
                    stack_push(it->submenu);
                    return true;
                }
                if (it->enabled) {
                    wg_action_fn fn = it->on_click;
                    void *u = it->user;
                    stack_reset();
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
            if (g_depth > 0) { stack_reset(); return true; }
            if (kb->tab_count > 0) {
                wg_menu_open(kb->tabs[0].menu, kb->w.r.x, kb->w.r.y + kb->w.r.h + 2);
                kb->active_tab = 0;
                return true;
            }
        }
        if (g_depth == 1) {
            if (e->keycode == KEY_RIGHT || e->keycode == KEY_LEFT) {
                int t = kb->active_tab;
                if (t < 0) t = 0;
                int nt = (t + (e->keycode == KEY_RIGHT ? 1 : kb->tab_count - 1)) % kb->tab_count;
                kb->active_tab = nt;
                wg_menu_open(kb->tabs[nt].menu, kb->w.r.x, kb->w.r.y + kb->w.r.h + 2);
                kb->active_tab = nt;
                return true;
            }
        }
        if (g_depth > 0 && e->keycode == GUIKEY_ESCAPE) {
            stack_reset();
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
    if (e->type == EV_MOUSE_MOVE && bar->active_tab >= 0 &&
        g_depth == 1 && g_stack[0] == bar->tabs[bar->active_tab].menu) {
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
