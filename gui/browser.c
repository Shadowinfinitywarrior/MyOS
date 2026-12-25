#include "browser.h"
#include "desktop.h"
#include "nscore.h"
#include "text.h"
#include "theme.h"
#include "util.h"
#include "widgets/widget.h"
#include "../drivers/keyboard.h"
#include "../kernel/heap.h"
#include "../lib/string.h"

/* =========================================================================
 * MyOS Browser — a window on top of the NetSurf render core (gui/nscore.h).
 *
 * One window owns a tab strip; each tab owns its own ns_page_t, scroll offset,
 * url, title and back/forward history. The chrome (menu bar, tab strip,
 * toolbar, viewport, status line) is drawn from theme tokens and AA shapes,
 * the same way gui/apps.c and gui/term.c draw theirs.
 *
 * Fetching is delegated: http(s) URLs go through the fetch layer
 * (nsfetch_load), local paths through ns_page_parse_file, and the render core
 * does the layout and the painting. This file never touches the network.
 * ====================================================================== */

#define BR_MAX_TABS    4
#define BR_URL_LEN     192
#define BR_TITLE_LEN   64
#define BR_STATUS_LEN  160
#define BR_HISTORY     12
#define BR_TABS_H      28
#define BR_TOOLBAR_H   36
#define BR_STATUS_H    22
#define BR_FIND_H      26
#define BR_SCROLL_W    10
#define BR_THUMB_MIN   18
#define BR_WHEEL_STEP  40
#define BR_BTN         26
#define BR_FETCH_CAP   65536
#define BR_START_URL   "about:home"

/* Fetch layer (gui/nsfetch.c): resolve a URL into a caller buffer. Returns true
 * and fills *out_len on success, false on failure. */
extern bool nsfetch_load(const char *url, char *buf, int cap, int *out_len);
extern const char *nsfetch_last_error(void);
extern int nsfetch_blocked_count(void);
extern bool nsfetch_adblock_enabled(void);
extern void nsfetch_set_adblock(bool enabled);

static void browser_paint(wm_window_t *w, surface_t *s, const rect_t *client);

/* ---- per-tab state ------------------------------------------------------ */

typedef struct {
    ns_page_t *page;
    char   url[BR_URL_LEN];
    char   title[BR_TITLE_LEN];
    char   status[BR_STATUS_LEN];
    int    scroll_y;
    int    content_h;
    bool   error;
    bool   loading;
    bool   stop;
    char   back[BR_HISTORY][BR_URL_LEN];
    int    back_len;
    char   fwd[BR_HISTORY][BR_URL_LEN];
    int    fwd_len;
} br_tab_t;

typedef struct {
    br_tab_t *tabs[BR_MAX_TABS];
    int       tab_count;
    int       active;
    int       view_w, view_h;      /* viewport size the pages were laid out for */
    int       hover;
    bool      sb_drag;
    int       sb_grab;             /* pointer offset inside the scroll thumb   */
    bool      find_on;
    int       find_count;
    wg_textfield_t addr;
    wg_textfield_t find;
} br_win_t;

/* The window state outlives the window: wm_destroy() runs no on_close hook,
 * so the tabs are reclaimed on the next open instead of being leaked. */
static br_win_t *g_br;
static wm_window_t *g_br_win;
static wg_menubar_t g_br_bar;
static wg_menu_t g_br_file_menu;
static wg_menu_t g_br_go_menu;
static wg_menu_t g_br_view_menu;

/* ---- small helpers ------------------------------------------------------ */

static br_win_t *br_of(wm_window_t *w) { return (br_win_t *)w->user; }

static br_tab_t *br_tab(br_win_t *st) {
    if (!st || st->active < 0 || st->active >= st->tab_count) return NULL;
    return st->tabs[st->active];
}

static void br_copy(char *dst, int cap, const char *src) {
    if (!dst || cap <= 0) return;
    int n = 0;
    if (src) for (; src[n] && n < cap - 1; n++) dst[n] = src[n];
    dst[n] = '\0';
}

/* Copy at most `bytes` of src, which keeps a long label inside a control. */
static void br_copy_n(char *dst, int cap, const char *src, int bytes) {
    if (!dst || cap <= 0) return;
    if (bytes > cap - 1) bytes = cap - 1;
    int n = 0;
    if (src) for (; src[n] && n < bytes; n++) dst[n] = src[n];
    dst[n] = '\0';
}

static bool br_alive(wm_window_t *w) {
    if (!w) return false;
    for (int i = 0; i < wm_window_count(); i++) {
        wm_window_t *cand = wm_window_at(i);
        /* Match on the paint hook, not the pointer alone: freed window memory
         * can be handed to a different window at the same address. */
        if (cand == w && cand->paint == browser_paint) return true;
    }
    return false;
}

static void br_invalidate(void) {
    if (g_br_win && br_alive(g_br_win)) wm_invalidate(g_br_win);
}

static int br_scroll_max(const br_tab_t *t, int vh) {
    if (t->content_h <= vh) return 0;
    return t->content_h - vh;
}

static void br_tab_clamp(br_tab_t *t, int vh) {
    int m = br_scroll_max(t, vh);
    if (t->scroll_y < 0) t->scroll_y = 0;
    if (t->scroll_y > m) t->scroll_y = m;
}

static void br_set_status(br_tab_t *t, const char *msg) {
    if (!t) return;
    br_copy(t->status, BR_STATUS_LEN, msg);
}

/* ---- history ------------------------------------------------------------ */

static void br_hist_push(char stack[BR_HISTORY][BR_URL_LEN], int *len,
                         const char *url) {
    if (!url || !url[0] || *len >= BR_HISTORY) return;
    br_copy(stack[*len], BR_URL_LEN, url);
    (*len)++;
}

static bool br_hist_pop(char stack[BR_HISTORY][BR_URL_LEN], int *len, char *out) {
    if (!len || !out || *len <= 0) return false;
    (*len)--;
    br_copy(out, BR_URL_LEN, stack[*len]);
    return true;
}

/* ---- url forms ---------------------------------------------------------- */

static bool br_is_local(const char *url) {
    if (!url || !url[0]) return false;
    return url[0] == '/' || strncmp(url, "file://", 7) == 0 ||
           strncmp(url, "file:", 5) == 0;
}


/* ---- tab lifecycle ------------------------------------------------------ */

static void br_tab_free(br_tab_t *t) {
    if (!t) return;
    if (t->page) ns_page_free(t->page);
    kfree(t);
}

static void br_state_free(br_win_t *st) {
    if (!st) return;
    for (int i = 0; i < BR_MAX_TABS; i++) br_tab_free(st->tabs[i]);
    kfree(st);
}

static br_tab_t *br_tab_new(br_win_t *st) {
    if (!st || st->tab_count >= BR_MAX_TABS) return NULL;
    br_tab_t *t = kzalloc(sizeof(br_tab_t));
    if (!t) return NULL;
    st->tabs[st->tab_count++] = t;
    st->active = st->tab_count - 1;
    return t;
}

static void br_tab_close(br_win_t *st, int idx) {
    if (!st || idx < 0 || idx >= st->tab_count) return;
    br_tab_free(st->tabs[idx]);
    for (int i = idx; i < st->tab_count - 1; i++) st->tabs[i] = st->tabs[i + 1];
    st->tab_count--;
    st->tabs[st->tab_count] = NULL;
    if (st->active >= st->tab_count) st->active = st->tab_count - 1;
    if (st->tab_count <= 0) br_tab_new(st);   /* a browser always has a tab */
}

/* ---- navigation --------------------------------------------------------- */

static void br_refresh_title(wm_window_t *w, br_win_t *st) {
    if (!w) return;
    br_tab_t *t = br_tab(st);
    if (t && t->title[0]) br_copy(w->title, WM_TITLE_MAX, t->title);
    else br_copy(w->title, WM_TITLE_MAX, "MyOS Browser");
}

/* The address field always shows the active tab's url. */
static void br_addr_sync(br_win_t *st) {
    br_tab_t *t = br_tab(st);
    if (st && t) wg_textfield_set(&st->addr, t->url);
}

/* Fetch + parse one document into the tab. push_hist records the previous url
 * on the tab's back stack; back/forward manage their own stacks. */
static void br_load(wm_window_t *w, br_win_t *st, br_tab_t *t, const char *url,
                    bool push_hist) {
    if (!w || !st || !t || !url || !url[0]) return;

    if (push_hist && t->url[0]) {
        br_hist_push(t->back, &t->back_len, t->url);
        t->fwd_len = 0;
    }
    br_copy(t->url, BR_URL_LEN, url);
    br_addr_sync(st);
    t->title[0] = '\0';
    t->scroll_y = 0;
    t->content_h = 0;
    t->error = false;
    t->loading = true;
    t->stop = false;

    ns_page_t *page = NULL;
    char err[BR_STATUS_LEN];
    err[0] = '\0';

    if (br_is_local(t->url)) {
        /* Local files go through the same fetch+parse path the debug console
         * uses (ns_page_parse_file reserves a read buffer itself and fails
         * once the desktop's surfaces have taken the kernel heap). */
        char *fbuf = (char *)kmalloc(BR_FETCH_CAP);
        if (!fbuf) {
            br_copy(err, BR_STATUS_LEN, "Out of memory fetching the page");
        } else {
            int flen = 0;
            if (!nsfetch_load(t->url, fbuf, BR_FETCH_CAP, &flen)) {
                const char *e = nsfetch_last_error();
                br_copy(err, BR_STATUS_LEN, (e && e[0]) ? e : "Cannot open that file");
            } else if (flen <= 0 || flen > BR_FETCH_CAP) {
                br_copy(err, BR_STATUS_LEN, "Empty response");
            } else {
                page = ns_page_parse(fbuf, (size_t)flen, st->view_w);
                if (!page) br_copy(err, BR_STATUS_LEN, "Out of memory parsing the page");
            }
            kfree(fbuf);
        }
    } else {
        char *buf = (char *)kmalloc(BR_FETCH_CAP);
        if (!buf) {
            br_copy(err, BR_STATUS_LEN, "Out of memory fetching the page");
        } else {
            int len = 0;
            if (!nsfetch_load(t->url, buf, BR_FETCH_CAP, &len)) {
                const char *e = nsfetch_last_error();
                br_copy(err, BR_STATUS_LEN, (e && e[0]) ? e : "Fetch failed");
            } else if (len <= 0 || len > BR_FETCH_CAP) {
                br_copy(err, BR_STATUS_LEN, "Empty response");
            } else {
                page = ns_page_parse(buf, (size_t)len, st->view_w);
                if (!page) br_copy(err, BR_STATUS_LEN, "Out of memory parsing the page");
            }
            kfree(buf);
        }
    }

    if (t->stop) {
        if (page) ns_page_free(page);
        br_set_status(t, "Stopped");
        t->loading = false;
        br_refresh_title(w, st);
        wm_invalidate(w);
        return;
    }

    if (!page) {
        t->loading = false;
        t->error = true;
        br_set_status(t, err);
        desktop_show_notification("Browser", err, TH_BTN_CLOSE);
        br_refresh_title(w, st);
        wm_invalidate(w);
        return;
    }

    if (t->page) ns_page_free(t->page);
    t->page = page;
    t->loading = false;
    t->content_h = ns_page_height(page);
    br_copy(t->title, BR_TITLE_LEN, ns_page_title(page));
    br_tab_clamp(t, st->view_h);
    br_set_status(t, t->url);
    br_refresh_title(w, st);
    wm_invalidate(w);
}

static void br_resolve_url(const char *base, const char *href, char *out, int cap) {
    if (!href || !href[0]) { out[0] = '\0'; return; }
    if (strncmp(href, "http://", 7) == 0 || strncmp(href, "https://", 8) == 0 ||
        strncmp(href, "about:", 6) == 0 || strncmp(href, "file:", 5) == 0) {
        br_copy(out, cap, href);
        return;
    }
    if (href[0] == '/') {
        if (base && strncmp(base, "http://", 7) == 0) {
            const char *slash = base + 7;
            while (*slash && *slash != '/') slash++;
            int hlen = (int)(slash - base);
            if (hlen < cap - 1) {
                memcpy(out, base, (size_t)hlen);
                br_copy(out + hlen, cap - hlen, href);
                return;
            }
        }
        br_copy(out, cap, href);
        return;
    }
    if (base && (base[0] == '/' || strncmp(base, "http://", 7) == 0)) {
        const char *last_slash = NULL;
        for (const char *p = base; *p; p++) {
            if (*p == '/') last_slash = p;
        }
        if (last_slash && last_slash >= base + (strncmp(base, "http://", 7) == 0 ? 7 : 0)) {
            int dlen = (int)(last_slash - base + 1);
            if (dlen < cap - 1) {
                memcpy(out, base, (size_t)dlen);
                br_copy(out + dlen, cap - dlen, href);
                return;
            }
        }
    }
    br_copy(out, cap, href);
}

static void br_go(wm_window_t *w, br_win_t *st, br_tab_t *t, const char *url,
                  bool push_hist) {
    if (!t) return;
    if (!url || !url[0]) {
        br_set_status(t, "No address");
        br_invalidate();
        return;
    }
    char resolved[BR_URL_LEN];
    br_resolve_url(t->url, url, resolved, sizeof(resolved));
    br_load(w, st, t, resolved, push_hist);
}

static void br_go_back(wm_window_t *w, br_win_t *st, br_tab_t *t) {
    if (!t || t->back_len <= 0) return;
    char url[BR_URL_LEN];
    if (!br_hist_pop(t->back, &t->back_len, url)) return;
    if (t->url[0]) br_hist_push(t->fwd, &t->fwd_len, t->url);
    br_go(w, st, t, url, false);
}

static void br_go_forward(wm_window_t *w, br_win_t *st, br_tab_t *t) {
    if (!t || t->fwd_len <= 0) return;
    char url[BR_URL_LEN];
    if (!br_hist_pop(t->fwd, &t->fwd_len, url)) return;
    if (t->url[0]) br_hist_push(t->back, &t->back_len, t->url);
    br_go(w, st, t, url, false);
}

static void br_reload(wm_window_t *w, br_win_t *st, br_tab_t *t) {
    if (!t) return;
    if (!t->url[0]) {
        br_go(w, st, t, BR_START_URL, false);
        return;
    }
    br_load(w, st, t, t->url, false);
}

static void br_stop_load(br_tab_t *t) {
    if (!t) return;
    t->stop = true;
    t->loading = false;
    br_set_status(t, "Stopped");
    br_invalidate();
}

static void br_new_tab(wm_window_t *w, br_win_t *st) {
    if (!st) return;
    br_tab_t *cur = br_tab(st);
    if (st->tab_count >= BR_MAX_TABS) {
        br_set_status(cur, "Tab strip is full (4 tabs)");
        br_invalidate();
        return;
    }
    br_tab_t *t = br_tab_new(st);
    if (!t) {
        br_set_status(cur, "Out of memory opening a tab");
        br_invalidate();
        return;
    }
    br_load(w, st, t, BR_START_URL, false);
}

static void br_close_tab(br_win_t *st) {
    if (!st || st->tab_count <= 0) return;
    br_tab_close(st, st->active);
    br_refresh_title(g_br_win, st);
    br_addr_sync(st);
    br_invalidate();
}

static void br_find_open(br_win_t *st) {
    if (!st) return;
    st->find_on = true;
    st->find_count = 0;
    st->find.w.focused = true;
    st->addr.w.focused = false;
    br_invalidate();
}

static void br_find_close(br_win_t *st) {
    if (!st) return;
    st->find_on = false;
    st->find.w.focused = false;
    br_invalidate();
}

static void br_find_run(br_win_t *st) {
    if (!st) return;
    br_tab_t *t = br_tab(st);
    const char *needle = t && t->page ? wg_textfield_text(&st->find) : NULL;
    st->find_count = (needle && needle[0]) ? ns_page_find(t->page, needle) : 0;
    br_invalidate();
}

/* ---- chrome geometry ---------------------------------------------------- */

enum {
    BR_HIT_NONE = 0,
    BR_HIT_BACK,
    BR_HIT_FWD,
    BR_HIT_RELOAD,
    BR_HIT_STOP,
    BR_HIT_ADDR,
    BR_HIT_NEWTAB,
    BR_HIT_FIND,
    BR_HIT_FINDX,
    BR_HIT_SB,
    BR_HIT_PAGE,
    BR_HIT_TAB,                 /* + tab index (0..BR_MAX_TABS-1) */
    BR_HIT_TABX                 /* + tab index, so the ranges never collide */
};

typedef struct {
    rect_t band, tabs, toolbar, find, viewport, status;
    rect_t b_back, b_fwd, b_reload, b_stop, b_addr;
    rect_t b_newtab, tab[BR_MAX_TABS], tabx[BR_MAX_TABS];
    rect_t b_find, b_findx, sb;
} br_geom_t;

/* Every rect is derived from the client rect, so a small window can only
 * shrink the chrome; nothing is ever drawn outside the client surface. */
static rect_t br_fit(const rect_t *r, const rect_t *c) {
    rect_t o = *r;
    if (o.x < c->x) { o.w -= c->x - o.x; o.x = c->x; }
    if (o.y < c->y) { o.h -= c->y - o.y; o.y = c->y; }
    if (o.x + o.w > c->x + c->w) o.w = c->x + c->w - o.x;
    if (o.y + o.h > c->y + c->h) o.h = c->y + c->h - o.y;
    if (o.w < 0) o.w = 0;
    if (o.h < 0) o.h = 0;
    return o;
}

static void br_geom(br_geom_t *G, const rect_t *c, bool find_on) {
    memset(G, 0, sizeof(*G));
    if (!c || c->w <= 0 || c->h <= 0) return;

    int y = c->y;
    G->band = rect_make(c->x, y, c->w, WM_MENUBAR_H);
    y += WM_MENUBAR_H;
    G->tabs = rect_make(c->x, y, c->w, BR_TABS_H);
    y += BR_TABS_H;
    G->toolbar = rect_make(c->x, y, c->w, BR_TOOLBAR_H);
    y += BR_TOOLBAR_H;
    G->status = rect_make(c->x, c->y + c->h - BR_STATUS_H, c->w, BR_STATUS_H);
    if (find_on) G->find = rect_make(c->x, G->status.y - BR_FIND_H, c->w, BR_FIND_H);
    else G->find = rect_make(c->x, G->status.y, c->w, 0);

    int vh = G->find.y - y;
    G->viewport = rect_make(c->x, y, c->w, vh > 8 ? vh : 8);

    /* Toolbar: back, forward, reload, stop, then the address field. */
    int by = G->toolbar.y + (BR_TOOLBAR_H - BR_BTN) / 2;
    int bx = G->toolbar.x + 8;
    G->b_back = rect_make(bx, by, BR_BTN, BR_BTN);
    bx += BR_BTN + 4;
    G->b_fwd = rect_make(bx, by, BR_BTN, BR_BTN);
    bx += BR_BTN + 4;
    G->b_reload = rect_make(bx, by, BR_BTN, BR_BTN);
    bx += BR_BTN + 4;
    G->b_stop = rect_make(bx, by, BR_BTN, BR_BTN);
    bx += BR_BTN + 8;
    int aw = G->toolbar.x + G->toolbar.w - 10 - bx;
    G->b_addr = rect_make(bx, G->toolbar.y + 4, aw > 60 ? aw : 60, 28);

    /* Tab strip: fixed slots plus the [+] button at the right edge. */
    int slot = (G->tabs.w - 38) / BR_MAX_TABS;
    if (slot < 44) slot = 44;
    for (int i = 0; i < BR_MAX_TABS; i++) {
        rect_t tr = rect_make(G->tabs.x + 6 + i * slot, G->tabs.y + 3,
                              slot - 4, BR_TABS_H - 7);
        G->tab[i] = tr;
        G->tabx[i] = rect_make(tr.x + tr.w - 17, tr.y + 4, 14, 14);
    }
    G->b_newtab = rect_make(G->tabs.x + G->tabs.w - 30, G->tabs.y + 3, 24,
                            BR_TABS_H - 7);

    /* Find row: field, match count, close button. */
    int fw = G->find.w - 16 - 84;
    G->b_find = rect_make(c->x + 8, G->find.y + 3, fw > 60 ? fw : 60, BR_FIND_H - 6);
    G->b_findx = rect_make(c->x + c->w - 30, G->find.y + 3, 22, BR_FIND_H - 6);

    G->sb = rect_make(c->x + c->w - BR_SCROLL_W - 3, G->viewport.y + 2,
                      BR_SCROLL_W, G->viewport.h - 4);

    /* blit_fill() does not clip, so keep every rect inside the client. */
    rect_t *all[] = {
        &G->band, &G->tabs, &G->toolbar, &G->find, &G->viewport, &G->status,
        &G->b_back, &G->b_fwd, &G->b_reload, &G->b_stop, &G->b_addr,
        &G->b_newtab, &G->b_find, &G->b_findx, &G->sb,
        &G->tab[0], &G->tab[1], &G->tab[2], &G->tab[3],
        &G->tabx[0], &G->tabx[1], &G->tabx[2], &G->tabx[3]
    };
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++)
        *all[i] = br_fit(all[i], c);
}

static int br_hit(const br_geom_t *G, int x, int y) {
    if (rect_contains_point(&G->b_find, x, y)) return BR_HIT_FIND;
    if (rect_contains_point(&G->b_findx, x, y)) return BR_HIT_FINDX;
    if (rect_contains_point(&G->b_back, x, y)) return BR_HIT_BACK;
    if (rect_contains_point(&G->b_fwd, x, y)) return BR_HIT_FWD;
    if (rect_contains_point(&G->b_reload, x, y)) return BR_HIT_RELOAD;
    if (rect_contains_point(&G->b_stop, x, y)) return BR_HIT_STOP;
    if (rect_contains_point(&G->b_addr, x, y)) return BR_HIT_ADDR;
    if (rect_contains_point(&G->b_newtab, x, y)) return BR_HIT_NEWTAB;
    for (int i = 0; i < BR_MAX_TABS; i++) {
        if (rect_contains_point(&G->tabx[i], x, y)) return BR_HIT_TABX + i;
        if (rect_contains_point(&G->tab[i], x, y)) return BR_HIT_TAB + i;
    }
    if (rect_contains_point(&G->sb, x, y)) return BR_HIT_SB;
    if (rect_contains_point(&G->viewport, x, y)) return BR_HIT_PAGE;
    return BR_HIT_NONE;
}

/* Scroll thumb for the current tab; only meaningful when it overflows. */
static rect_t br_thumb(const br_geom_t *G, const br_tab_t *t) {
    int th = G->sb.h * G->viewport.h / t->content_h;
    if (th < BR_THUMB_MIN) th = BR_THUMB_MIN;
    if (th > G->sb.h) th = G->sb.h;
    int travel = G->sb.h - th;
    int pos = 0;
    if (travel > 0 && t->content_h > G->viewport.h)
        pos = travel * t->scroll_y / (t->content_h - G->viewport.h);
    return rect_make(G->sb.x, G->sb.y + pos, G->sb.w, th);
}

/* ---- chrome drawing ----------------------------------------------------- */

static void br_btn(surface_t *s, const rect_t *r, bool hover, const char *label,
                   color_t col) {
    surface_rounded_fill(s, r, RADIUS_BUTTON, hover ? TH_BTN_HOVER : TH_SURFACE_ALT);
    surface_rounded_outline(s, r, RADIUS_BUTTON, TH_BORDER, 1);
    if (label && label[0]) {
        int tw = text_width(font_bold(), label);
        text_draw(s, font_bold(), r->x + (r->w - tw) / 2, r->y + (r->h - 15) / 2,
                  label, col);
    }
}

static void br_icon_reload(surface_t *s, const rect_t *r, color_t col, color_t bg) {
    int side = 16;
    rect_t ring = rect_make(r->x + (r->w - side) / 2, r->y + (r->h - side) / 2,
                            side, side);
    surface_rounded_outline(s, &ring, side / 2, col, 2);
    /* Break the ring above its top and drop a dot there: reads as "fetch again". */
    rect_t gap = rect_make(ring.x + ring.w - 6, ring.y - 2, 8, 5);
    surface_fill_rect(s, &gap, bg);
    rect_t dot = rect_make(ring.x + ring.w - 5, ring.y - 1, 4, 4);
    surface_rounded_fill(s, &dot, 2, col);
}

static void br_icon_stop(surface_t *s, const rect_t *r, color_t col) {
    rect_t sq = rect_make(r->x + (r->w - 10) / 2, r->y + (r->h - 10) / 2, 10, 10);
    surface_rounded_fill(s, &sq, 2, col);
}

static void br_sync_menus(br_win_t *st) {
    br_tab_t *t = br_tab(st);
    bool have_page = (t && t->page);
    g_br_go_menu.items[0].enabled = (t && t->back_len > 0);
    g_br_go_menu.items[1].enabled = (t && t->fwd_len > 0);
    g_br_view_menu.items[0].enabled = have_page;
}

/* ---- painting ----------------------------------------------------------- */

static void browser_paint(wm_window_t *w, surface_t *s, const rect_t *c) {
    br_win_t *st = br_of(w);
    if (!st || !s || !c || c->w <= 0 || c->h <= 0) return;
    br_tab_t *t = br_tab(st);

    br_geom_t G;
    br_geom(&G, c, st->find_on);

    /* Re-flow every page when the viewport changes shape (window resize). */
    int vw = G.viewport.w - (BR_SCROLL_W + 6);
    if (vw < 40) vw = 40;
    if (st->view_w != vw || st->view_h != G.viewport.h) {
        st->view_w = vw;
        st->view_h = G.viewport.h;
        for (int i = 0; i < st->tab_count; i++) {
            br_tab_t *tb = st->tabs[i];
            if (!tb || !tb->page) continue;
            ns_page_relayout(tb->page, vw);
            tb->content_h = ns_page_height(tb->page);
        }
        if (t) br_tab_clamp(t, G.viewport.h);
    }
    br_sync_menus(st);

    surface_fill_rect(s, c, TH_SURFACE);

    /* Menu bar strip: the desktop paints the live bar over this band. */
    surface_fill_rect(s, &G.band, TH_SURFACE_ALT);
    surface_fill_rect(s, &(rect_t){ c->x, G.band.y + G.band.h - 1, c->w, 1 }, TH_BORDER);

    /* Tab strip. */
    surface_fill_rect(s, &G.tabs, TH_SURFACE_ALT);
    surface_fill_rect(s, &(rect_t){ c->x, G.tabs.y + G.tabs.h - 1, c->w, 1 }, TH_BORDER);
    for (int i = 0; i < st->tab_count && i < BR_MAX_TABS; i++) {
        br_tab_t *tb = st->tabs[i];
        if (!tb) continue;
        bool act = (i == st->active);
        surface_rounded_fill(s, &G.tab[i], 5, act ? TH_BG_DEEP : TH_SURFACE);
        surface_rounded_outline(s, &G.tab[i], 5,
                                act ? TH_ACCENT_PRIMARY : TH_BORDER, 1);
        char label[BR_TITLE_LEN + 4];
        if (tb->title[0])
            br_copy_n(label, sizeof(label), tb->title, (G.tab[i].w - 26) / 7);
        else
            br_copy(label, sizeof(label), "New Tab");
        text_draw(s, act ? font_bold() : font_ui(), G.tab[i].x + 8, G.tab[i].y + 5,
                  label, act ? TH_TEXT_PRIMARY : TH_TEXT_SECONDARY);
        if (st->hover == BR_HIT_TABX + i)
            surface_rounded_fill(s, &G.tabx[i], 4, TH_BTN_HOVER);
        text_draw(s, font_ui(), G.tabx[i].x + 3, G.tabx[i].y - 1, "x", TH_TEXT_MUTED);
    }
    surface_rounded_fill(s, &G.b_newtab, 5,
                         st->tab_count >= BR_MAX_TABS ? TH_SURFACE : TH_SURFACE_ALT);
    text_draw(s, font_bold(), G.b_newtab.x + 7, G.b_newtab.y + 3, "+",
              TH_ACCENT_PRIMARY);

    /* Toolbar row. */
    surface_fill_rect(s, &G.toolbar, TH_SURFACE_ALT);
    surface_fill_rect(s, &(rect_t){ c->x, G.toolbar.y + G.toolbar.h - 1, c->w, 1 },
                      TH_BORDER);
    br_btn(s, &G.b_back, st->hover == BR_HIT_BACK, "<",
           t && t->back_len > 0 ? TH_TEXT_PRIMARY : TH_TEXT_MUTED);
    br_btn(s, &G.b_fwd, st->hover == BR_HIT_FWD, ">",
           t && t->fwd_len > 0 ? TH_TEXT_PRIMARY : TH_TEXT_MUTED);
    br_btn(s, &G.b_reload, st->hover == BR_HIT_RELOAD, NULL, TH_ACCENT_PRIMARY);
    br_btn(s, &G.b_stop, st->hover == BR_HIT_STOP, NULL, TH_BTN_CLOSE);
    br_icon_reload(s, &G.b_reload, TH_ACCENT_PRIMARY, TH_SURFACE_ALT);
    br_icon_stop(s, &G.b_stop, TH_BTN_CLOSE);

    st->addr.w.r = G.b_addr;
    wg_paint(&st->addr.w, s);

    /* Find row (View > Find in Page / Ctrl+F). */
    if (st->find_on) {
        surface_fill_rect(s, &G.find, TH_SURFACE_ALT);
        surface_fill_rect(s, &(rect_t){ c->x, G.find.y + G.find.h - 1, c->w, 1 },
                          TH_BORDER);
        st->find.w.r = G.b_find;
        wg_paint(&st->find.w, s);
        char cnt[32];
        if (st->find_count > 0)
            snprintf(cnt, sizeof(cnt), "%d matches", st->find_count);
        else
            br_copy(cnt, sizeof(cnt), "no match");
        int cw = text_width(font_ui(), cnt);
        text_draw(s, font_ui(), G.b_findx.x - cw - 10, G.find.y + 8, cnt,
                  st->find_count > 0 ? TH_ACCENT_PRIMARY : TH_TEXT_MUTED);
        if (st->hover == BR_HIT_FINDX)
            surface_rounded_fill(s, &G.b_findx, 4, TH_BTN_HOVER);
        text_draw(s, font_ui(), G.b_findx.x + 6, G.b_findx.y - 1, "x", TH_TEXT_MUTED);
    }

    /* Viewport. */
    surface_fill_rect(s, &G.viewport, TH_BG_DEEP);
    if (t && t->page) {
        ns_page_paint(t->page, s, &G.viewport, t->scroll_y);
    } else if (t) {
        const char *hint = (t->error && t->status[0]) ? t->status
                          : "No page loaded - type a URL or a local path above";
        int n = (G.viewport.w - 28) / 7;
        if (n < 8) n = 8;
        text_draw_n(s, font_ui(), G.viewport.x + 14, G.viewport.y + 14, hint, n,
                    TH_TEXT_MUTED);
    }

    /* Scrollbar: size and position come from the page height. */
    if (t && t->page && t->content_h > G.viewport.h) {
        surface_rounded_fill(s, &G.sb, BR_SCROLL_W / 2, TH_SURFACE_ALT);
        rect_t th = br_thumb(&G, t);
        surface_rounded_fill(s, &th, BR_SCROLL_W / 2,
                             st->hover == BR_HIT_SB ? TH_ACCENT_PRIMARY : TH_BORDER);
    }

    /* Status line. */
    surface_fill_rect(s, &G.status, TH_SURFACE_ALT);
    surface_fill_rect(s, &(rect_t){ c->x, G.status.y, c->w, 1 }, TH_BORDER);
    if (t) {
        const char *msg = t->loading ? "Loading..."
                        : (t->status[0] ? t->status : t->url);
        color_t col = t->error ? TH_BTN_CLOSE
                     : t->loading ? TH_TEXT_SECONDARY : TH_ACCENT_PRIMARY;
        int n = (G.status.w - 20) / 7;
        if (n < 8) n = 8;
        text_draw_n(s, font_ui(), G.status.x + 10, G.status.y + 4, msg, n, col);

        char right[48];
        if (st->find_on && st->find_count > 0)
            snprintf(right, sizeof(right), "%d matches - tab %d of %d",
                     st->find_count, st->active + 1, st->tab_count);
        else
            snprintf(right, sizeof(right), "tab %d of %d", st->active + 1,
                     st->tab_count);
        text_draw(s, font_ui(), G.status.x + G.status.w - 10 -
                  text_width(font_ui(), right), G.status.y + 4, right,
                  TH_TEXT_MUTED);
    }
}

/* ---- events ------------------------------------------------------------- */

static bool browser_event(wm_window_t *w, const gui_event_t *e) {
    br_win_t *st = br_of(w);
    if (!st || !e) return false;
    br_tab_t *t = br_tab(st);

    rect_t c;
    wm_client_screen_rect(w, &c);
    br_geom_t G;
    br_geom(&G, &c, st->find_on);
    st->addr.w.r = G.b_addr;
    st->find.w.r = G.b_find;

    /* Dragging the scroll thumb keeps working across moves and the release. */
    if (st->sb_drag && (e->type == EV_MOUSE_MOVE || e->type == EV_MOUSE_UP)) {
        if (t && t->page && t->content_h > G.viewport.h) {
            rect_t th = br_thumb(&G, t);
            int travel = G.sb.h - th.h;
            if (travel > 0) {
                int ty = e->y - st->sb_grab;
                if (ty < G.sb.y) ty = G.sb.y;
                if (ty > G.sb.y + travel) ty = G.sb.y + travel;
                int sy = (ty - G.sb.y) * (t->content_h - G.viewport.h) / travel;
                t->scroll_y = sy > 0 ? sy : 0;
                br_tab_clamp(t, G.viewport.h);
            }
        }
        if (e->type == EV_MOUSE_UP) st->sb_drag = false;
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_MOUSE_MOVE) {
        int hit = br_hit(&G, e->x, e->y);
        bool dirty = (hit != st->hover);
        st->hover = hit;
        if (hit == BR_HIT_PAGE && t && t->page) {
            const char *href = ns_page_link_at(t->page, e->x - G.viewport.x,
                                               e->y - G.viewport.y + t->scroll_y);
            const char *want = (href && href[0]) ? href : t->url;
            if (strcmp(t->status, want) != 0) {
                br_set_status(t, want);
                dirty = true;
            }
        } else if (t && strcmp(t->status, t->url) != 0 && !t->loading && !t->error) {
            br_set_status(t, t->url);
            dirty = true;
        }
        if (dirty) wm_invalidate(w);
        return false;
    }

    if (e->type == EV_MOUSE_SCROLL) {
        if (!t || !t->page || !rect_contains_point(&G.viewport, e->x, e->y))
            return false;
        int delta = (e->scroll > 0) ? -BR_WHEEL_STEP : BR_WHEEL_STEP;
        t->scroll_y = ns_page_scroll(t->page, delta);
        if (t->scroll_y < 0) t->scroll_y = 0;
        br_tab_clamp(t, G.viewport.h);
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        int hit = br_hit(&G, e->x, e->y);
        st->addr.w.focused = false;
        st->find.w.focused = false;

        switch (hit) {
        case BR_HIT_BACK:
            br_go_back(w, st, t);
            wm_invalidate(w);
            return true;
        case BR_HIT_FWD:
            br_go_forward(w, st, t);
            wm_invalidate(w);
            return true;
        case BR_HIT_RELOAD:
            br_reload(w, st, t);
            return true;
        case BR_HIT_STOP:
            br_stop_load(t);
            return true;
        case BR_HIT_ADDR:
            st->addr.w.focused = true;
            wm_invalidate(w);
            return true;
        case BR_HIT_NEWTAB:
            br_new_tab(w, st);
            return true;
        case BR_HIT_FIND:
            st->find.w.focused = true;
            wg_event(&st->find.w, e);
            wm_invalidate(w);
            return true;
        case BR_HIT_FINDX:
            br_find_close(st);
            return true;
        case BR_HIT_SB:
            if (t && t->page && t->content_h > G.viewport.h) {
                rect_t th = br_thumb(&G, t);
                st->sb_grab = e->y - th.y;
                st->sb_drag = true;
            }
            wm_invalidate(w);
            return true;
        default:
            break;
        }

        if (hit >= BR_HIT_TABX && hit < BR_HIT_TABX + BR_MAX_TABS) {
            br_tab_close(st, hit - BR_HIT_TABX);
            br_refresh_title(w, st);
            wm_invalidate(w);
            return true;
        }
        if (hit >= BR_HIT_TAB && hit < BR_HIT_TAB + BR_MAX_TABS) {
            int idx = hit - BR_HIT_TAB;
            if (idx < st->tab_count) {
                st->active = idx;
                if (t) t->scroll_y = 0;
                br_refresh_title(w, st);
                br_addr_sync(st);
            }
            wm_invalidate(w);
            return true;
        }
        if (hit == BR_HIT_PAGE && t && t->page) {
            /* Link click: the render core hit-tests in page coordinates, so
             * add the current scroll offset. */
            const char *href = ns_page_link_at(t->page, e->x - G.viewport.x,
                                               e->y - G.viewport.y + t->scroll_y);
            if (href && href[0]) {
                br_go(w, st, t, href, true);
                return true;
            }
        }
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_KEY_DOWN) {
        bool ctrl = (e->modifiers & KMOD_CTRL) != 0;

        if (ctrl) {
            switch (e->keycode) {
            case KEY_L:
                st->addr.w.focused = true;
                st->find.w.focused = false;
                wm_invalidate(w);
                return true;
            case KEY_T:
                br_new_tab(w, st);
                return true;
            case KEY_W:
                br_close_tab(st);
                return true;
            case KEY_F:
                br_find_open(st);
                return true;
            default:
                return false;
            }
        }
        if (e->keycode == KEY_F5) {
            br_reload(w, st, t);
            return true;
        }

        if (st->addr.w.focused) {
            if (e->keycode == GUIKEY_ESCAPE || e->keycode == GUIKEY_TAB) {
                st->addr.w.focused = false;
                wm_invalidate(w);
                return true;
            }
            if (e->ascii == '\r' || e->keycode == GUIKEY_ENTER) {
                br_go(w, st, t, wg_textfield_text(&st->addr), true);
                return true;
            }
            if (wg_event(&st->addr.w, e)) {
                wm_invalidate(w);
                return true;
            }
        }

        if (st->find_on && st->find.w.focused) {
            if (e->keycode == GUIKEY_ESCAPE) {
                br_find_close(st);
                return true;
            }
            if (e->ascii == '\r' || e->keycode == GUIKEY_ENTER) {
                br_find_run(st);
                return true;
            }
            if (wg_event(&st->find.w, e)) {
                br_find_run(st);
                return true;
            }
        }
    }

    return false;
}

/* ---- menu bar ----------------------------------------------------------- */

static wm_window_t *br_menu_win(void) {
    if (!g_br_win || !br_alive(g_br_win)) return NULL;
    return g_br_win;
}

static void br_menu_new_tab(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    wm_window_t *win = br_menu_win();
    if (!win || !g_br) return;
    br_new_tab(win, g_br);
    br_invalidate();
}

static void br_menu_close_tab(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    if (!g_br) return;
    br_close_tab(g_br);
}

static void br_menu_quit(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    if (g_br_win) wm_destroy(g_br_win);
    g_br_win = NULL;
    desktop_set_menu_bar(NULL, NULL);
}

static void br_menu_back(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    wm_window_t *win = br_menu_win();
    if (!win || !g_br) return;
    br_go_back(win, g_br, br_tab(g_br));
    br_invalidate();
}

static void br_menu_forward(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    wm_window_t *win = br_menu_win();
    if (!win || !g_br) return;
    br_go_forward(win, g_br, br_tab(g_br));
    br_invalidate();
}

static void br_menu_reload(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    wm_window_t *win = br_menu_win();
    if (!win || !g_br) return;
    br_reload(win, g_br, br_tab(g_br));
    br_invalidate();
}

static void br_menu_stop(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    if (!g_br) return;
    br_stop_load(br_tab(g_br));
}

static void br_menu_find(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    br_find_open(g_br);
}

static void br_build_menus(void) {
    wg_menubar_init(&g_br_bar, rect_make(0, 0, 1, WM_MENUBAR_H));

    wg_menu_t *m = &g_br_file_menu;
    m->title = "File";
    m->item_count = 0;
    m->items[m->item_count++] = (wg_menu_item_t){
        "New Tab", "Ctrl+T", false, false, true, NULL, br_menu_new_tab, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){
        "Close Tab", "Ctrl+W", false, false, true, NULL, br_menu_close_tab, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){
        "", NULL, true, false, true, NULL, NULL, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){
        "Quit", NULL, false, false, true, NULL, br_menu_quit, NULL };
    wg_menubar_add(&g_br_bar, "File", m);

    m = &g_br_go_menu;
    m->title = "Go";
    m->item_count = 0;
    m->items[m->item_count++] = (wg_menu_item_t){
        "Back", NULL, false, false, true, NULL, br_menu_back, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){
        "Forward", NULL, false, false, true, NULL, br_menu_forward, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){
        "Reload", "F5", false, false, true, NULL, br_menu_reload, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){
        "Stop", NULL, false, false, true, NULL, br_menu_stop, NULL };
    wg_menubar_add(&g_br_bar, "Go", m);

    m = &g_br_view_menu;
    m->title = "View";
    m->item_count = 0;
    m->items[m->item_count++] = (wg_menu_item_t){
        "Find in Page", "Ctrl+F", false, false, true, NULL, br_menu_find, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){
        "", NULL, true, false, true, NULL, NULL, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){
        "Zoom In", "Ctrl+=", false, false, false, NULL, NULL, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){
        "Zoom Out", NULL, false, false, false, NULL, NULL, NULL };
    m->items[m->item_count++] = (wg_menu_item_t){
        "Actual Size", "Ctrl+0", false, false, false, NULL, NULL, NULL };
    wg_menubar_add(&g_br_bar, "View", m);
}

/* ---- entry points ------------------------------------------------------- */

void app_open_browser(void) {
    if (br_alive(g_br_win)) {
        wm_focus(g_br_win);
        wm_raise(g_br_win);
        return;
    }

    /* The previous window is gone (the WM's close button runs no hook), so
     * reclaim its tabs before taking a new state. */
    if (g_br) {
        br_state_free(g_br);
        g_br = NULL;
    }

    br_win_t *st = kzalloc(sizeof(br_win_t));
    if (!st) return;
    wm_window_t *w = wm_create("MyOS Browser", 120, 48, 640, 420);
    if (!w) {
        kfree(st);
        return;
    }

    /* The first parse happens before the first paint, so give the layout a
     * sane width; the first paint re-flows when it differs. */
    st->view_w = 560;
    st->view_h = 420;
    st->hover = BR_HIT_NONE;
    wg_textfield_init(&st->addr, rect_make(0, 0, 1, 1),
                      "Enter a URL or a local path", NULL, NULL);
    wg_textfield_init(&st->find, rect_make(0, 0, 1, 1), "Find in page", NULL, NULL);

    g_br = st;
    g_br_win = w;
    w->user = st;
    w->paint = browser_paint;
    w->event = browser_event;

    br_build_menus();
    desktop_set_menu_bar(w, &g_br_bar);

    br_tab_t *t = br_tab_new(st);
    if (t) br_load(w, st, t, BR_START_URL, false);
    br_refresh_title(w, st);
    wm_invalidate(w);
}

void app_open_browser_url(const char *url) {
    app_open_browser();
    if (!g_br_win || !g_br || !br_alive(g_br_win) || !url || !url[0]) return;
    br_tab_t *t = br_tab(g_br);
    if (t) br_go(g_br_win, g_br, t, url, true);
}

void app_browser_tick(void) {
    if (!br_alive(g_br_win) || !g_br) return;
    br_tab_t *t = br_tab(g_br);
    if (!t || t->loading || strncmp(t->url, "about:", 6) != 0) return;

    char *buf = (char *)kmalloc(BR_FETCH_CAP);
    if (!buf) return;
    int len = 0;
    if (nsfetch_load(t->url, buf, BR_FETCH_CAP, &len) && len > 0) {
        ns_page_t *page = ns_page_parse(buf, (size_t)len, g_br->view_w);
        if (page) {
            int saved_scroll = t->scroll_y;
            if (t->page) ns_page_free(t->page);
            t->page = page;
            t->content_h = ns_page_height(page);
            t->scroll_y = saved_scroll;
            br_tab_clamp(t, g_br->view_h);
            wm_invalidate(g_br_win);
        }
    }
    kfree(buf);
}
