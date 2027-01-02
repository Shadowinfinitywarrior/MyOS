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
 * MyOS Browser — a tabbed window on top of the built-in render core.
 *
 * Features:
 *   - Tab strip with active accent underline, close 'x', and '+' new tab
 *   - Crisp integer vector icon toolbar (Back, Forward, Reload, Stop, Home)
 *   - Rounded omnibox URL/search bar with focus ring and protocol pill
 *   - Bookmarks bar with one-click local & HTTP bookmarks + DuckDuckGo
 *   - Plain query detection routing directly to DuckDuckGo Lite HTTP search
 *   - Interactive HTML GET <form>/<input> forwarding (for about:home & web)
 *   - Status bar with hovered link/bookmark URL and integer scroll %
 * ====================================================================== */

#define BR_MAX_TABS    4
#define BR_URL_LEN     256
#define BR_TITLE_LEN   64
#define BR_STATUS_LEN  160
#define BR_HISTORY     12
#define BR_TABS_H      28
#define BR_TOOLBAR_H   36
#define BR_BOOKMARK_H  26
#define BR_STATUS_H    22
#define BR_FIND_H      26
#define BR_SCROLL_W    10
#define BR_THUMB_MIN   18
#define BR_WHEEL_STEP  40
#define BR_BTN         26
#define BR_FETCH_CAP   65536
#define BR_START_URL   "about:home"
#define BR_BOOKMARK_N  8

/* Fetch layer (gui/nsfetch.c) */
extern bool nsfetch_load(const char *url, char *buf, int cap, int *out_len);
extern const char *nsfetch_last_error(void);
extern int nsfetch_blocked_count(void);
extern bool nsfetch_adblock_enabled(void);
extern void nsfetch_set_adblock(bool enabled);
extern bool nsfetch_proxy_enabled(void);
extern void nsfetch_set_proxy_enabled(bool enabled);
extern bool nsfetch_is_search_query(const char *input);
extern int nsfetch_build_search_url(const char *query, char *out, int out_size);

/* Interactive GET form helpers (gui/nscore.c) */
extern bool ns_page_form_active(const ns_page_t *p);
extern void ns_page_form_blur(ns_page_t *p);
extern bool ns_page_form_click(ns_page_t *p, int x, int y, char *out_url, int out_size);
extern bool ns_page_form_key(ns_page_t *p, uint16_t keycode, char ascii,
                             char *out_url, int out_size);

static void browser_paint(wm_window_t *w, surface_t *s, const rect_t *client);

/* ---- bookmarks ---------------------------------------------------------- */

typedef struct {
    const char *label;
    const char *url;
} br_bookmark_t;

static const br_bookmark_t g_bookmarks[BR_BOOKMARK_N] = {
    { "Home",       "about:home" },
    { "Local:8080", "http://127.0.0.1:8080" },
    { "Host:8080",  "http://10.0.2.15:8080" },
    { "Nova",       "file:///nova/index.html" },
    { "Link",       "file:///nova/link.html" },
    { "MemInfo",    "file:///proc/meminfo" },
    { "Example",    "http://example.com/" },
    { "DuckDuckGo", "http://lite.duckduckgo.com/lite/" }
};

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
    int       view_w, view_h;
    int       hover;
    bool      sb_drag;
    int       sb_grab;
    bool      find_on;
    int       find_count;
    wg_textfield_t addr;
    wg_textfield_t find;
} br_win_t;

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

static void br_copy_n(char *dst, int cap, const char *src, int bytes) {
    if (!dst || cap <= 0) return;
    if (bytes < 0) bytes = 0;
    if (bytes > cap - 1) bytes = cap - 1;
    int n = 0;
    if (src) for (; src[n] && n < bytes; n++) dst[n] = src[n];
    dst[n] = '\0';
}

static void br_html_escape(const char *src, char *dst, int dst_size) {
    if (!dst || dst_size <= 0) return;
    int pos = 0;
    for (const char *p = src ? src : ""; *p; p++) {
        const char *rep = NULL;
        if (*p == '&') rep = "&amp;";
        else if (*p == '<') rep = "&lt;";
        else if (*p == '>') rep = "&gt;";
        else if (*p == '"') rep = "&quot;";
        if (rep) {
            int rl = (int)strlen(rep);
            if (pos + rl >= dst_size) break;
            memcpy(dst + pos, rep, (size_t)rl);
            pos += rl;
        } else {
            if (pos + 1 >= dst_size) break;
            dst[pos++] = *p;
        }
    }
    dst[pos] = '\0';
}

static bool br_alive(wm_window_t *w) {
    if (!w) return false;
    for (int i = 0; i < wm_window_count(); i++) {
        wm_window_t *cand = wm_window_at(i);
        if (cand == w && cand->paint == browser_paint) return true;
    }
    return false;
}

static void br_invalidate(void) {
    if (g_br_win && br_alive(g_br_win)) wm_invalidate(g_br_win);
}

static int br_scroll_max(const br_tab_t *t, int vh) {
    if (!t || t->content_h <= vh) return 0;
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
    if (st->tab_count <= 0) br_tab_new(st);
}

/* ---- navigation --------------------------------------------------------- */

static void br_refresh_title(wm_window_t *w, br_win_t *st) {
    if (!w) return;
    br_tab_t *t = br_tab(st);
    if (t && t->title[0]) br_copy(w->title, WM_TITLE_MAX, t->title);
    else br_copy(w->title, WM_TITLE_MAX, "MyOS Browser");
}

static void br_addr_sync(br_win_t *st) {
    br_tab_t *t = br_tab(st);
    if (st && t) wg_textfield_set(&st->addr, t->url);
}

static ns_page_t *br_make_error_page(const char *url, const char *err, int view_w) {
    char esc_url[BR_URL_LEN];
    char esc_err[BR_STATUS_LEN];
    char html[1024];
    br_html_escape(url ? url : "", esc_url, (int)sizeof(esc_url));
    br_html_escape(err ? err : "Request failed", esc_err, (int)sizeof(esc_err));
    int n = snprintf(html, sizeof(html),
        "<html><head><title>Page Load Error</title></head><body>"
        "<h1>Could Not Open Page</h1>"
        "<blockquote><b>%s</b></blockquote>"
        "<p><b>Address:</b> <code>%s</code></p><hr>"
        "<p><a href=\"about:home\">Back to Home</a> | "
        "<a href=\"file:///nova/index.html\">Local Test Page</a> | "
        "<a href=\"about:net\">Network Status</a></p>"
        "</body></html>",
        esc_err, esc_url);
    if (n <= 0) return NULL;
    if (n >= (int)sizeof(html)) n = (int)sizeof(html) - 1;
    return ns_page_parse(html, (size_t)n, view_w);
}

static void br_load(wm_window_t *w, br_win_t *st, br_tab_t *t, const char *url,
                    bool push_hist) {
    if (!w || !st || !t || !url || !url[0]) return;

    if (push_hist && t->url[0] && strcmp(t->url, url) != 0) {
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
        ns_page_t *ep = br_make_error_page(t->url, err, st->view_w);
        if (t->page) ns_page_free(t->page);
        t->page = ep;
        t->content_h = ep ? ns_page_height(ep) : 0;
        br_copy(t->title, BR_TITLE_LEN, "Load Error");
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

    /* Live Ring 3 IPC: if page contains <script> or <img>, spawn browser_worker.elf */
    {
        extern void br_worker_maybe_spawn(const char *url);
        br_worker_maybe_spawn(t->url);
    }
}

static void br_resolve_url(const char *base, const char *href, char *out, int cap) {
    if (!href || !href[0]) { out[0] = '\0'; return; }
    while (*href == ' ' || *href == '\t') href++;
    if (!href[0]) { out[0] = '\0'; return; }

    /* Absolute URL or internal scheme */
    if (strncasecmp(href, "http://", 7) == 0 || strncasecmp(href, "https://", 8) == 0 ||
        strncasecmp(href, "about:", 6) == 0 || strncasecmp(href, "file:", 5) == 0) {
        br_copy(out, cap, href);
        return;
    }
    /* Plain search queries go directly to DuckDuckGo Lite HTTP search */
    if (nsfetch_is_search_query(href)) {
        if (nsfetch_build_search_url(href, out, cap) > 0) return;
    }
    /* Root-relative URL */
    if (href[0] == '/') {
        if (base && strncasecmp(base, "http://", 7) == 0) {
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
    /* Relative to current page */
    if (base && (base[0] == '/' || strncasecmp(base, "http://", 7) == 0 ||
                 strncasecmp(base, "file:", 5) == 0)) {
        const char *last_slash = NULL;
        for (const char *p = base; *p; p++) {
            if (*p == '/') last_slash = p;
        }
        int min_off = strncasecmp(base, "http://", 7) == 0 ? 7 :
                      (strncasecmp(base, "file://", 7) == 0 ? 7 : 0);
        if (last_slash && last_slash >= base + min_off) {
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
    br_resolve_url(t->url, url, resolved, (int)sizeof(resolved));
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
    br_tab_t *t = br_tab(st);
    if (t && t->page) ns_page_form_blur(t->page);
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
    BR_HIT_HOME,
    BR_HIT_ADDR,
    BR_HIT_NEWTAB,
    BR_HIT_FIND,
    BR_HIT_FINDX,
    BR_HIT_PROXY,
    BR_HIT_SB,
    BR_HIT_PAGE,
    BR_HIT_BM = 20,             /* + bookmark index (0..BR_BOOKMARK_N-1) */
    BR_HIT_TAB = 40,            /* + tab index (0..BR_MAX_TABS-1) */
    BR_HIT_TABX = 60            /* + tab index */
};

typedef struct {
    rect_t band, tabs, toolbar, bookmarks, find, viewport, status;
    rect_t b_back, b_fwd, b_reload, b_stop, b_home, b_addr;
    rect_t b_newtab, tab[BR_MAX_TABS], tabx[BR_MAX_TABS];
    rect_t bm[BR_BOOKMARK_N];
    rect_t b_find, b_findx, b_proxy, sb;
} br_geom_t;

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
    G->bookmarks = rect_make(c->x, y, c->w, BR_BOOKMARK_H);
    y += BR_BOOKMARK_H;
    G->status = rect_make(c->x, c->y + c->h - BR_STATUS_H, c->w, BR_STATUS_H);
    if (find_on) G->find = rect_make(c->x, G->status.y - BR_FIND_H, c->w, BR_FIND_H);
    else G->find = rect_make(c->x, G->status.y, c->w, 0);

    int vh = G->find.y - y;
    G->viewport = rect_make(c->x, y, c->w, vh > 8 ? vh : 8);

    /* Toolbar: back, forward, reload, stop, home, then rounded omnibox. */
    int by = G->toolbar.y + (BR_TOOLBAR_H - BR_BTN) / 2;
    int bx = G->toolbar.x + 8;
    G->b_back = rect_make(bx, by, BR_BTN, BR_BTN);
    bx += BR_BTN + 4;
    G->b_fwd = rect_make(bx, by, BR_BTN, BR_BTN);
    bx += BR_BTN + 4;
    G->b_reload = rect_make(bx, by, BR_BTN, BR_BTN);
    bx += BR_BTN + 4;
    G->b_stop = rect_make(bx, by, BR_BTN, BR_BTN);
    bx += BR_BTN + 4;
    G->b_home = rect_make(bx, by, BR_BTN, BR_BTN);
    bx += BR_BTN + 8;
    int aw = G->toolbar.x + G->toolbar.w - 10 - bx;
    G->b_addr = rect_make(bx, G->toolbar.y + 4, aw > 60 ? aw : 60, 28);

    /* Right-aligned Proxy toggle pill on the bookmarks bar. */
    int prx_w = 84;
    G->b_proxy = rect_make(G->bookmarks.x + G->bookmarks.w - prx_w - 8,
                           G->bookmarks.y + 3, prx_w, BR_BOOKMARK_H - 6);

    /* Bookmarks bar pills. */
    int bmx = G->bookmarks.x + 8;
    int bmy = G->bookmarks.y + 3;
    for (int i = 0; i < BR_BOOKMARK_N; i++) {
        int bw = text_width(font_ui(), g_bookmarks[i].label) + 18;
        if (bmx + bw > G->b_proxy.x - 8) {
            G->bm[i] = rect_make(0, 0, 0, 0);
        } else {
            G->bm[i] = rect_make(bmx, bmy, bw, BR_BOOKMARK_H - 6);
            bmx += bw + 6;
        }
    }

    /* Tab strip + new tab button. */
    int slot = (G->tabs.w - 38) / BR_MAX_TABS;
    if (slot < 44) slot = 44;
    for (int i = 0; i < BR_MAX_TABS; i++) {
        rect_t tr = rect_make(G->tabs.x + 6 + i * slot, G->tabs.y + 3,
                              slot - 4, BR_TABS_H - 6);
        G->tab[i] = tr;
        G->tabx[i] = rect_make(tr.x + tr.w - 18, tr.y + 4, 14, 14);
    }
    G->b_newtab = rect_make(G->tabs.x + G->tabs.w - 30, G->tabs.y + 3, 24,
                            BR_TABS_H - 6);

    /* Find row. */
    int fw = G->find.w - 16 - 84;
    G->b_find = rect_make(c->x + 8, G->find.y + 3, fw > 60 ? fw : 60, BR_FIND_H - 6);
    G->b_findx = rect_make(c->x + c->w - 30, G->find.y + 3, 22, BR_FIND_H - 6);

    G->sb = rect_make(c->x + c->w - BR_SCROLL_W - 3, G->viewport.y + 2,
                      BR_SCROLL_W, G->viewport.h - 4);

    rect_t *all[] = {
        &G->band, &G->tabs, &G->toolbar, &G->bookmarks, &G->find, &G->viewport, &G->status,
        &G->b_back, &G->b_fwd, &G->b_reload, &G->b_stop, &G->b_home, &G->b_addr,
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
    if (rect_contains_point(&G->b_proxy, x, y)) return BR_HIT_PROXY;
    if (rect_contains_point(&G->b_home, x, y)) return BR_HIT_HOME;
    if (rect_contains_point(&G->b_addr, x, y)) return BR_HIT_ADDR;
    if (rect_contains_point(&G->b_newtab, x, y)) return BR_HIT_NEWTAB;
    for (int i = 0; i < BR_BOOKMARK_N; i++) {
        if (G->bm[i].w > 0 && rect_contains_point(&G->bm[i], x, y)) return BR_HIT_BM + i;
    }
    for (int i = 0; i < BR_MAX_TABS; i++) {
        if (rect_contains_point(&G->tabx[i], x, y)) return BR_HIT_TABX + i;
        if (rect_contains_point(&G->tab[i], x, y)) return BR_HIT_TAB + i;
    }
    if (rect_contains_point(&G->sb, x, y)) return BR_HIT_SB;
    if (rect_contains_point(&G->viewport, x, y)) return BR_HIT_PAGE;
    return BR_HIT_NONE;
}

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

/* ---- chrome drawing (integer math only) --------------------------------- */

static void br_seg(surface_t *s, int x0, int y0, int x1, int y1, color_t c) {
    int dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
    int sx = (x0 < x1) ? 1 : -1;
    int dy = (y1 > y0) ? (y0 - y1) : (y1 - y0);
    int sy = (y0 < y1) ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        surface_pixel(s, x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = err * 2;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static color_t br_mix(color_t a, color_t b, int pct) {
    if (pct <= 0) return a;
    if (pct >= 100) return b;
    int inv = 100 - pct;
    int r = (int)(((a >> 16) & 0xFF) * inv + ((b >> 16) & 0xFF) * pct) / 100;
    int g = (int)(((a >> 8)  & 0xFF) * inv + ((b >> 8)  & 0xFF) * pct) / 100;
    int bl = (int)((a & 0xFF) * inv + (b & 0xFF) * pct) / 100;
    return RGB(r, g, bl);
}

static void br_btn(surface_t *s, const rect_t *r, bool hover, bool enabled) {
    if (hover && enabled) {
        surface_rounded_fill(s, r, RADIUS_BUTTON, br_mix(TH_SURFACE, TH_TEXT_PRIMARY, 10));
    }
}

static void br_icon_back(surface_t *s, const rect_t *r, color_t col) {
    int cx = r->x + r->w / 2;
    int cy = r->y + r->h / 2;
    br_seg(s, cx + 5, cy, cx - 4, cy, col);
    br_seg(s, cx + 5, cy + 1, cx - 4, cy + 1, col);
    br_seg(s, cx - 4, cy, cx + 1, cy - 5, col);
    br_seg(s, cx - 4, cy + 1, cx + 1, cy + 6, col);
}

static void br_icon_fwd(surface_t *s, const rect_t *r, color_t col) {
    int cx = r->x + r->w / 2;
    int cy = r->y + r->h / 2;
    br_seg(s, cx - 5, cy, cx + 4, cy, col);
    br_seg(s, cx - 5, cy + 1, cx + 4, cy + 1, col);
    br_seg(s, cx + 4, cy, cx - 1, cy - 5, col);
    br_seg(s, cx + 4, cy + 1, cx - 1, cy + 6, col);
}

static void br_icon_reload(surface_t *s, const rect_t *r, color_t col, color_t bg) {
    int side = 14;
    rect_t ring = rect_make(r->x + (r->w - side) / 2, r->y + (r->h - side) / 2,
                            side, side);
    surface_rounded_outline(s, &ring, side / 2, col, 2);
    rect_t gap = rect_make(ring.x + ring.w - 6, ring.y - 1, 7, 6);
    surface_fill_rect(s, &gap, bg);
    int ax = ring.x + ring.w - 2;
    int ay = ring.y + 4;
    br_seg(s, ax, ay, ax - 4, ay - 2, col);
    br_seg(s, ax, ay, ax, ay - 4, col);
    br_seg(s, ax - 1, ay, ax - 4, ay, col);
}

static void br_icon_stop(surface_t *s, const rect_t *r, color_t col) {
    rect_t sq = rect_make(r->x + (r->w - 10) / 2, r->y + (r->h - 10) / 2, 10, 10);
    surface_rounded_fill(s, &sq, 2, col);
}

static void br_icon_home(surface_t *s, const rect_t *r, color_t col) {
    int cx = r->x + r->w / 2;
    int cy = r->y + r->h / 2;
    br_seg(s, cx, cy - 6, cx - 6, cy, col);
    br_seg(s, cx, cy - 5, cx - 5, cy, col);
    br_seg(s, cx, cy - 6, cx + 6, cy, col);
    br_seg(s, cx, cy - 5, cx + 5, cy, col);
    surface_rect_outline(s, &(rect_t){ cx - 4, cy, 9, 6 }, col, 1);
    surface_fill_rect(s, &(rect_t){ cx - 1, cy + 3, 3, 3 }, col);
}

static void br_icon_plus(surface_t *s, const rect_t *r, color_t col) {
    int cx = r->x + r->w / 2;
    int cy = r->y + r->h / 2;
    surface_fill_rect(s, &(rect_t){ cx - 4, cy, 9, 1 }, col);
    surface_fill_rect(s, &(rect_t){ cx, cy - 4, 1, 9 }, col);
}

static void br_icon_close(surface_t *s, const rect_t *r, color_t col) {
    int cx = r->x + r->w / 2;
    int cy = r->y + r->h / 2;
    br_seg(s, cx - 3, cy - 3, cx + 3, cy + 3, col);
    br_seg(s, cx + 3, cy - 3, cx - 3, cy + 3, col);
}

static const char *br_proto_label(const char *url, color_t *col_out) {
    if (!url || !url[0] || strncasecmp(url, "about:", 6) == 0 ||
        strncasecmp(url, "file:", 5) == 0 || url[0] == '/') {
        if (col_out) *col_out = TH_BTN_MAX;
        return "local";
    }
    if (strncasecmp(url, "https://", 8) == 0) {
        if (col_out) *col_out = TH_BTN_CLOSE;
        return "https";
    }
    if (col_out) *col_out = TH_TEXT_MUTED;
    return "http";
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

    /* Menu bar strip. */
    surface_fill_rect(s, &G.band, TH_SURFACE_ALT);
    surface_fill_rect(s, &(rect_t){ c->x, G.band.y + G.band.h - 1, c->w, 1 }, TH_BORDER);

    /* Tab strip with active accent underline and hoverable close x. */
    surface_fill_rect(s, &G.tabs, TH_SURFACE_ALT);
    surface_fill_rect(s, &(rect_t){ c->x, G.tabs.y + G.tabs.h - 1, c->w, 1 }, TH_BORDER);
    for (int i = 0; i < st->tab_count && i < BR_MAX_TABS; i++) {
        br_tab_t *tb = st->tabs[i];
        if (!tb) continue;
        bool act = (i == st->active);
        bool tab_hov = (st->hover == BR_HIT_TAB + i);
        color_t tbg = act ? TH_SURFACE : (tab_hov ? br_mix(TH_SURFACE, TH_SURFACE_ALT, 65) : TH_SURFACE_ALT);
        surface_rounded_fill(s, &G.tab[i], 6, tbg);
        if (act) {
            surface_rounded_outline(s, &G.tab[i], 6, TH_BORDER, 1);
            surface_rounded_fill(s, &(rect_t){ G.tab[i].x + 8, G.tab[i].y + G.tab[i].h - 2,
                                               G.tab[i].w - 16, 2 }, 1, TH_ACCENT_PRIMARY);
        }
        char label[BR_TITLE_LEN + 4];
        if (tb->title[0])
            br_copy_n(label, (int)sizeof(label), tb->title, (G.tab[i].w - 28) / 7);
        else
            br_copy(label, (int)sizeof(label), "New Tab");
        text_draw_fit(s, act ? font_bold() : font_ui(), G.tab[i].x + 9, G.tab[i].y + 4,
                      label, G.tab[i].w - 30, act ? TH_TEXT_PRIMARY : TH_TEXT_SECONDARY);
        bool x_hov = (st->hover == BR_HIT_TABX + i);
        if (x_hov)
            surface_rounded_fill(s, &G.tabx[i], 4, br_mix(TH_SURFACE_ALT, TH_BTN_CLOSE, 26));
        br_icon_close(s, &G.tabx[i], x_hov ? TH_BTN_CLOSE : TH_TEXT_MUTED);
    }
    bool nt_hov = (st->hover == BR_HIT_NEWTAB && st->tab_count < BR_MAX_TABS);
    if (nt_hov)
        surface_rounded_fill(s, &G.b_newtab, 6, br_mix(TH_SURFACE, TH_TEXT_PRIMARY, 10));
    br_icon_plus(s, &G.b_newtab,
                 st->tab_count >= BR_MAX_TABS ? TH_TEXT_MUTED : TH_TEXT_PRIMARY);

    /* Toolbar row with crisp integer vector icons. */
    surface_fill_rect(s, &G.toolbar, TH_SURFACE_ALT);
    surface_fill_rect(s, &(rect_t){ c->x, G.toolbar.y + G.toolbar.h - 1, c->w, 1 }, TH_BORDER);
    bool can_back = (t && t->back_len > 0);
    bool can_fwd  = (t && t->fwd_len > 0);
    bool back_hov = (st->hover == BR_HIT_BACK);
    bool fwd_hov  = (st->hover == BR_HIT_FWD);
    bool rel_hov  = (st->hover == BR_HIT_RELOAD);
    bool stop_hov = (st->hover == BR_HIT_STOP);
    bool home_hov = (st->hover == BR_HIT_HOME);

    br_btn(s, &G.b_back, back_hov, can_back);
    br_icon_back(s, &G.b_back, can_back ? TH_TEXT_PRIMARY : TH_TEXT_MUTED);

    br_btn(s, &G.b_fwd, fwd_hov, can_fwd);
    br_icon_fwd(s, &G.b_fwd, can_fwd ? TH_TEXT_PRIMARY : TH_TEXT_MUTED);

    br_btn(s, &G.b_reload, rel_hov, true);
    color_t rel_bg = rel_hov ? br_mix(TH_SURFACE, TH_TEXT_PRIMARY, 10) : TH_SURFACE_ALT;
    br_icon_reload(s, &G.b_reload, TH_TEXT_PRIMARY, rel_bg);

    br_btn(s, &G.b_stop, stop_hov, true);
    br_icon_stop(s, &G.b_stop, (t && t->loading) ? TH_BTN_CLOSE : TH_TEXT_MUTED);

    br_btn(s, &G.b_home, home_hov, true);
    br_icon_home(s, &G.b_home, home_hov ? TH_TEXT_PRIMARY : TH_TEXT_SECONDARY);

    /* Calm omnibox URL/search bar with single 1px hairline border. */
    bool addr_foc = st->addr.w.focused;
    surface_rounded_fill(s, &G.b_addr, 8, TH_BG_DEEP);
    surface_rounded_outline(s, &G.b_addr, 8,
                            addr_foc ? TH_ACCENT_PRIMARY : TH_BORDER, 1);
    color_t proto_col = TH_TEXT_MUTED;
    const char *proto = br_proto_label(t ? t->url : "", &proto_col);
    int pw = text_width(font_ui(), proto) + 12;
    rect_t pill = rect_make(G.b_addr.x + 4, G.b_addr.y + 4, pw, G.b_addr.h - 8);
    surface_rounded_fill(s, &pill, 5, TH_SURFACE_ALT);
    text_draw(s, font_ui(), pill.x + 6, pill.y + (pill.h - 13) / 2, proto, proto_col);

    rect_t inner_addr = rect_make(pill.x + pill.w + 4, G.b_addr.y + 3,
                                  G.b_addr.w - (pill.w + 16), G.b_addr.h - 6);
    if (inner_addr.w < 20) inner_addr.w = 20;
    st->addr.w.r = inner_addr;
    const char *u = wg_textfield_text(&st->addr);
    text_draw_fit(s, font_mono(), inner_addr.x + 4,
                  inner_addr.y + (inner_addr.h - 13) / 2,
                  (u && u[0]) ? u : "Search DuckDuckGo or enter URL",
                  inner_addr.w - 10,
                  (u && u[0]) ? TH_TEXT_PRIMARY : TH_TEXT_MUTED);
    if (addr_foc) {
        int cw = text_width(font_mono(), u ? u : "");
        int cx = inner_addr.x + 4 + cw;
        if (cx > inner_addr.x + inner_addr.w - 4) cx = inner_addr.x + inner_addr.w - 4;
        surface_fill_rect(s, &(rect_t){ cx, inner_addr.y + 3, 1, inner_addr.h - 6 },
                          TH_ACCENT_PRIMARY);
    }

    /* Bookmarks bar/strip — calm flat items without nested borders. */
    surface_fill_rect(s, &G.bookmarks, TH_SURFACE);
    surface_fill_rect(s, &(rect_t){ c->x, G.bookmarks.y + G.bookmarks.h - 1, c->w, 1 },
                      TH_BORDER);
    for (int i = 0; i < BR_BOOKMARK_N; i++) {
        if (G.bm[i].w <= 0) continue;
        bool bm_hov = (st->hover == BR_HIT_BM + i);
        bool bm_act = (t && strcmp(t->url, g_bookmarks[i].url) == 0);
        if (bm_hov || bm_act) {
            surface_rounded_fill(s, &G.bm[i], 6,
                                 bm_act ? br_mix(TH_SURFACE, TH_ACCENT_PRIMARY, 16)
                                        : TH_SURFACE_ALT);
        }
        text_draw(s, bm_act ? font_bold() : font_ui(),
                  G.bm[i].x + 9, G.bm[i].y + (G.bm[i].h - 13) / 2,
                  g_bookmarks[i].label,
                  bm_act ? TH_TEXT_PRIMARY : (bm_hov ? TH_TEXT_PRIMARY : TH_TEXT_MUTED));
    }
    /* Proxy ON/OFF toggle pill (10.0.2.2:8088 HTTP-to-HTTPS proxy). */
    {
        bool prx_on = nsfetch_proxy_enabled();
        bool prx_hov = (st->hover == BR_HIT_PROXY);
        const char *plbl = prx_on ? "Proxy: ON" : "Proxy: OFF";
        surface_rounded_fill(s, &G.b_proxy, 4,
                             prx_on ? br_mix(TH_SURFACE, TH_ACCENT_PRIMARY, 28)
                                    : (prx_hov ? TH_SURFACE_ALT : TH_SURFACE));
        surface_rounded_outline(s, &G.b_proxy, 4,
                                prx_on ? TH_ACCENT_PRIMARY : TH_BORDER, 1);
        int plw = text_width(font_ui(), plbl);
        text_draw(s, font_ui(),
                  G.b_proxy.x + (G.b_proxy.w - plw) / 2,
                  G.b_proxy.y + (G.b_proxy.h - 13) / 2,
                  plbl, prx_on ? TH_TEXT_PRIMARY : TH_TEXT_MUTED);
    }

    /* Find row (Ctrl+F). */
    if (st->find_on) {
        surface_fill_rect(s, &G.find, TH_SURFACE_ALT);
        surface_fill_rect(s, &(rect_t){ c->x, G.find.y + G.find.h - 1, c->w, 1 }, TH_BORDER);
        st->find.w.r = G.b_find;
        wg_paint(&st->find.w, s);
        char cnt[32];
        if (st->find_count > 0)
            snprintf(cnt, sizeof(cnt), "%d matches", st->find_count);
        else
            br_copy(cnt, (int)sizeof(cnt), "no match");
        int cw = text_width(font_ui(), cnt);
        text_draw(s, font_ui(), G.b_findx.x - cw - 10, G.find.y + 8, cnt,
                  st->find_count > 0 ? TH_ACCENT_PRIMARY : TH_TEXT_MUTED);
        if (st->hover == BR_HIT_FINDX)
            surface_rounded_fill(s, &G.b_findx, 4, TH_BTN_HOVER);
        text_draw(s, font_ui(), G.b_findx.x + 6, G.find.y + 5, "x", TH_TEXT_MUTED);
    }

    /* Viewport. */
    surface_fill_rect(s, &G.viewport, TH_BG_DEEP);
    if (t && t->page) {
        ns_page_paint(t->page, s, &G.viewport, t->scroll_y);
    } else if (t) {
        const char *hint = (t->error && t->status[0]) ? t->status
                          : "No page loaded - type a search query or URL above";
        int n = (G.viewport.w - 28) / 7;
        if (n < 8) n = 8;
        text_draw_n(s, font_ui(), G.viewport.x + 14, G.viewport.y + 14, hint, n,
                    TH_TEXT_MUTED);
    }

    /* Scrollbar. */
    if (t && t->page && t->content_h > G.viewport.h) {
        surface_rounded_fill(s, &G.sb, BR_SCROLL_W / 2, TH_SURFACE_ALT);
        rect_t th = br_thumb(&G, t);
        surface_rounded_fill(s, &th, BR_SCROLL_W / 2,
                             st->hover == BR_HIT_SB ? TH_ACCENT_PRIMARY : TH_BORDER);
    }

    /* Status bar: hovered URL on left, integer scroll % and tab count on right. */
    surface_fill_rect(s, &G.status, TH_SURFACE_ALT);
    surface_fill_rect(s, &(rect_t){ c->x, G.status.y, c->w, 1 }, TH_BORDER);
    if (t) {
        char right[64];
        int smax = br_scroll_max(t, G.viewport.h);
        int spct = (smax > 0) ? ((t->scroll_y * 100) / smax) : 0;
        if (spct < 0) spct = 0;
        if (spct > 100) spct = 100;
        if (st->find_on && st->find_count > 0) {
            snprintf(right, sizeof(right), "%d%% | %d matches | tab %d/%d",
                     spct, st->find_count, st->active + 1, st->tab_count);
        } else {
            snprintf(right, sizeof(right), "%d%% | tab %d/%d",
                     spct, st->active + 1, st->tab_count);
        }
        int rw = text_width(font_mono(), right);
        text_draw(s, font_mono(), G.status.x + G.status.w - 10 - rw, G.status.y + 4,
                  right, TH_TEXT_MUTED);

        const char *msg = t->loading ? "Loading..."
                        : (t->status[0] ? t->status : t->url);
        color_t col = t->error ? TH_BTN_CLOSE : TH_TEXT_MUTED;
        int max_lw = G.status.w - rw - 32;
        if (max_lw > 24)
            text_draw_fit(s, font_ui(), G.status.x + 10, G.status.y + 4, msg, max_lw, col);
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

    /* Dragging the scroll thumb. */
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
        if (hit >= BR_HIT_BM && hit < BR_HIT_BM + BR_BOOKMARK_N && t) {
            const char *want = g_bookmarks[hit - BR_HIT_BM].url;
            if (strcmp(t->status, want) != 0) {
                br_set_status(t, want);
                dirty = true;
            }
        } else if (hit == BR_HIT_PAGE && t && t->page) {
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
        t->scroll_y += delta;
        br_tab_clamp(t, G.viewport.h);
        wm_invalidate(w);
        return true;
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        int hit = br_hit(&G, e->x, e->y);
        st->addr.w.focused = false;
        st->find.w.focused = false;
        if (t && t->page && hit != BR_HIT_PAGE) ns_page_form_blur(t->page);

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
        case BR_HIT_PROXY: {
            bool on = !nsfetch_proxy_enabled();
            nsfetch_set_proxy_enabled(on);
            if (t) br_set_status(t, on ? "HTTPS proxy enabled (10.0.2.2:8088)"
                                       : "HTTPS proxy disabled (direct HTTP only)");
            wm_invalidate(w);
            return true;
        }
        case BR_HIT_HOME:
            br_go(w, st, t, BR_START_URL, true);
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

        if (hit >= BR_HIT_BM && hit < BR_HIT_BM + BR_BOOKMARK_N) {
            br_go(w, st, t, g_bookmarks[hit - BR_HIT_BM].url, true);
            return true;
        }
        if (hit >= BR_HIT_TABX && hit < BR_HIT_TABX + BR_MAX_TABS) {
            br_tab_close(st, hit - BR_HIT_TABX);
            br_refresh_title(w, st);
            br_addr_sync(st);
            wm_invalidate(w);
            return true;
        }
        if (hit >= BR_HIT_TAB && hit < BR_HIT_TAB + BR_MAX_TABS) {
            int idx = hit - BR_HIT_TAB;
            if (idx < st->tab_count) {
                st->active = idx;
                br_refresh_title(w, st);
                br_addr_sync(st);
            }
            wm_invalidate(w);
            return true;
        }
        if (hit == BR_HIT_PAGE && t && t->page) {
            int px = e->x - G.viewport.x;
            int py = e->y - G.viewport.y + t->scroll_y;
            char form_url[BR_URL_LEN];
            if (ns_page_form_click(t->page, px, py, form_url, (int)sizeof(form_url))) {
                if (form_url[0]) {
                    br_go(w, st, t, form_url, true);
                } else {
                    wm_invalidate(w);
                }
                return true;
            }
            const char *href = ns_page_link_at(t->page, px, py);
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
                if (t && t->page) ns_page_form_blur(t->page);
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
                st->addr.w.focused = false;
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

        if (t && t->page && ns_page_form_active(t->page)) {
            char form_url[BR_URL_LEN];
            if (ns_page_form_key(t->page, e->keycode, e->ascii,
                                 form_url, (int)sizeof(form_url))) {
                if (form_url[0]) {
                    br_go(w, st, t, form_url, true);
                } else {
                    wm_invalidate(w);
                }
                return true;
            }
        }

        if (t && t->page && !st->addr.w.focused && !(st->find_on && st->find.w.focused)) {
            int step = 0;
            if (e->keycode == GUIKEY_DOWN) step = BR_WHEEL_STEP;
            else if (e->keycode == GUIKEY_UP) step = -BR_WHEEL_STEP;
            else if (e->keycode == GUIKEY_PGDN) step = G.viewport.h - 24;
            else if (e->keycode == GUIKEY_PGUP) step = -(G.viewport.h - 24);
            else if (e->keycode == GUIKEY_HOME) { t->scroll_y = 0; wm_invalidate(w); return true; }
            else if (e->keycode == GUIKEY_END) { t->scroll_y = br_scroll_max(t, G.viewport.h); wm_invalidate(w); return true; }
            if (step != 0) {
                t->scroll_y += step;
                br_tab_clamp(t, G.viewport.h);
                wm_invalidate(w);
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

    if (g_br) {
        br_state_free(g_br);
        g_br = NULL;
    }

    br_win_t *st = kzalloc(sizeof(br_win_t));
    if (!st) return;
    wm_window_t *w = wm_create("MyOS Browser", 100, 42, 720, 480);
    if (!w) {
        kfree(st);
        return;
    }

    st->view_w = 680;
    st->view_h = 340;
    st->hover = BR_HIT_NONE;
    wg_textfield_init(&st->addr, rect_make(0, 0, 1, 1),
                      "Search DuckDuckGo or enter URL", NULL, NULL);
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
    extern void br_worker_poll(void);
    br_worker_poll();
    br_tab_t *t = br_tab(g_br);
    if (!t || t->loading || strncasecmp(t->url, "about:", 6) != 0) return;
    if (t->page && ns_page_form_active(t->page)) return;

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

/* ---- DevTools Console ring buffer & tab crash isolation hooks ----------- */
#define BR_CON_LINES 32
#define BR_CON_LEN   128
static char g_br_console[BR_CON_LINES][BR_CON_LEN];
static int  g_br_con_head;
static int  g_br_con_count;
static bool g_br_devtools_open;

void browser_console_append(const char *line) {
    if (!line || !line[0]) return;
    int i = 0;
    while (line[i] && i < BR_CON_LEN - 1) {
        g_br_console[g_br_con_head][i] = line[i];
        i++;
    }
    g_br_console[g_br_con_head][i] = '\0';
    g_br_con_head = (g_br_con_head + 1) % BR_CON_LINES;
    if (g_br_con_count < BR_CON_LINES) g_br_con_count++;
    if (g_br_win && br_alive(g_br_win)) wm_invalidate(g_br_win);
}

void browser_devtools_toggle(void) {
    g_br_devtools_open = !g_br_devtools_open;
    if (g_br_win && br_alive(g_br_win)) wm_invalidate(g_br_win);
}

void browser_mark_tab_crashed(const char *reason) {
    if (!g_br || !g_br_win || !br_alive(g_br_win)) return;
    br_tab_t *t = br_tab(g_br);
    if (!t) return;
    t->error = true;
    t->loading = false;
    static const char html_pre[] =
        "<html><body><h2>Tab Crashed</h2>"
        "<p>The Ring 3 browser worker terminated unexpectedly. "
        "The desktop and other tabs are unaffected.</p><p>Reason: ";
    static const char html_post[] =
        "</p><p><a href=\"about:home\">Reload Home</a></p></body></html>";
    char msg[512];
    snprintf(msg, sizeof(msg), "%s%s%s", html_pre, reason ? reason : "fault", html_post);
    if (t->page) ns_page_free(t->page);
    t->page = ns_page_parse(msg, strlen(msg), g_br->view_w > 0 ? g_br->view_w : 640);
    t->content_h = t->page ? ns_page_height(t->page) : 0;
    browser_console_append(reason ? reason : "[QJS] worker crashed");
    wm_invalidate(g_br_win);
}

/* ---- Live Ring 3 browser_worker.elf IPC bridge (temp-file channel) ------ */
#include "../kernel/process.h"
#include "../fs/vfs.h"
#include "../fs/ramfs.h"
#include "../lib/printf.h"

static pid_t g_br_worker_pid = -1;
static int   g_br_worker_ticks = 0;

void br_worker_maybe_spawn(const char *url) {
    if (!url || !url[0] || strncasecmp(url, "about:", 6) == 0) return;
    if (g_br_worker_pid > 0) return; /* one worker per active load */

    /* Load HTML from path or via nsfetch into /tmp/br_page.html */
    char *html = (char *)kmalloc(BR_FETCH_CAP);
    if (!html) return;
    int hlen = 0;
    const char *path = url;
    if (strncasecmp(path, "file://", 7) == 0) path += 7;
    vfs_node_t *src = (path[0] == '/') ? vfs_resolve_path(path) : NULL;
    if (src && src->length > 0) {
        uint32_t want = (uint32_t)(src->length < (BR_FETCH_CAP - 1) ? src->length : (BR_FETCH_CAP - 1));
        hlen = vfs_read(src, 0, want, html);
    } else {
        nsfetch_load(url, html, BR_FETCH_CAP, &hlen);
    }
    if (hlen <= 0) { kfree(html); return; }
    html[hlen] = '\0';

    /* Only spawn worker if page actually contains <script or <img */
    if (!strstr(html, "<script") && !strstr(html, "<img")) {
        kfree(html);
        return;
    }

    vfs_node_t *tmp = vfs_resolve_path("/tmp");
    if (!tmp) { kfree(html); return; }
    vfs_node_t *pf = vfs_finddir(tmp, "br_page.html");
    if (!pf) pf = ramfs_create_file(tmp, "br_page.html");
    if (pf) vfs_write(pf, 0, (uint32_t)hlen, html);
    kfree(html);

    /* Clear stale /tmp/br_out.txt */
    vfs_node_t *of = vfs_finddir(tmp, "br_out.txt");
    if (of) {
        char empty = 0;
        vfs_write(of, 0, 1, &empty);
    }

    vfs_node_t *wf = vfs_resolve_path("/initrd/browser_worker.elf");
    if (!wf || wf->length == 0) return;
    uint32_t wsz = (uint32_t)wf->length;
    uint8_t *wbuf = (uint8_t *)kmalloc(wsz);
    if (!wbuf) return;
    int got = vfs_read(wf, 0, wsz, wbuf);
    if (got <= 0) { kfree(wbuf); return; }

    process_t *wp = process_create_user("browser_worker", wbuf, (uint64_t)got);
    kfree(wbuf);
    if (wp && wp->pid > 0) {
        g_br_worker_pid = wp->pid;
        g_br_worker_ticks = 0;
        kprintf("[BROWSER_IPC] spawned worker pid=%d for %s\n", (int)wp->pid, url);
    }
}

void br_worker_poll(void) {
    if (g_br_worker_pid <= 0) return;
    g_br_worker_ticks++;
    process_t *p = process_get_by_pid(g_br_worker_pid);
    bool finished = (!p || p->state == PROC_ZOMBIE || p->state == PROC_DEAD);
    if (!finished && g_br_worker_ticks < 200) return;

    pid_t pid = g_br_worker_pid;
    g_br_worker_pid = -1;

    vfs_node_t *of = vfs_resolve_path("/tmp/br_out.txt");
    char *obuf = (char *)kmalloc(4096);
    if (!of || !obuf || of->length == 0) {
        if (obuf) kfree(obuf);
        kprintf("[BROWSER_IPC] worker pid=%d crashed (no IPC output) -> tab isolated\n", (int)pid);
        browser_mark_tab_crashed("worker faulted or exited without IPC output");
        return;
    }

    uint32_t want = (uint32_t)(of->length < 4095 ? of->length : 4095);
    int n = vfs_read(of, 0, want, obuf);
    if (n <= 0) {
        kfree(obuf);
        kprintf("[BROWSER_IPC] worker pid=%d crashed (empty read) -> tab isolated\n", (int)pid);
        browser_mark_tab_crashed("worker IPC output unreadable");
        return;
    }
    obuf[n] = '\0';

    int logs = 0, errs = 0, doms = 0, imgs = 0;
    bool saw_done = false;
    char *line = obuf;
    while (*line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        if (strncmp(line, "LOG ", 4) == 0) {
            logs++;
            browser_console_append(line);
        } else if (strncmp(line, "ERR ", 4) == 0) {
            errs++;
            browser_console_append(line);
        } else if (strncmp(line, "DOM ", 4) == 0) {
            doms++;
            browser_console_append(line);
        } else if (strncmp(line, "IMG ", 4) == 0) {
            imgs++;
            browser_console_append(line);
        } else if (strncmp(line, "DONE ", 5) == 0) {
            saw_done = true;
        }
        if (!nl) break;
        line = nl + 1;
    }
    kfree(obuf);

    if (!saw_done) {
        kprintf("[BROWSER_IPC] worker pid=%d crashed (missing DONE) -> tab isolated\n", (int)pid);
        browser_mark_tab_crashed("worker exited abnormally");
        return;
    }

    kprintf("[BROWSER_IPC] worker pid=%d done logs=%d errs=%d dom=%d img=%d\n",
            (int)pid, logs, errs, doms, imgs);
    if (g_br_win && br_alive(g_br_win)) wm_invalidate(g_br_win);
}
