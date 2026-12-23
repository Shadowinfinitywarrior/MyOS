#include "wm.h"
#include "theme.h"
#include "cursor.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../kernel/heap.h"
#include "../kernel/timer.h"
#include "../drivers/framebuffer.h"

/* gui/desktop.c drops the desktop menu bar when its host window closes, and
 * supplies the dock icon a minimize/restore animation flies toward. */
void desktop_clear_menu_bar_for(wm_window_t *w);
void desktop_dock_target(const wm_window_t *w, int *x, int *y);

/* ---- state -------------------------------------------------------------- */

static wm_window_t *windows[WM_MAX_WINDOWS];   /* back == topmost (z order) */
static int          win_count;
static wm_window_t *focus;
static int          screen_w, screen_h;
static uint32_t     next_id = 1;
static uint32_t     last_click_time;
static int          last_click_x, last_click_y;
static wm_window_t *hot_btn_win;   /* window whose titlebar button is hovered */
static int          hot_btn_slot = -1;
static wm_window_t *press_btn_win; /* window whose titlebar button is pressed  */
static int          press_btn_slot = -1;

/* Drag-to-snap preview: while a window is dragged near a screen edge the WM
 * shows where it would land. Solid flat panel, no translucency. */
static rect_t snap_preview_rect;
static bool   snap_preview_active;
static rect_t snap_preview_painted;  /* last footprint, for damage repair */
static bool   snap_preview_painted_valid;

/* Damage footprint of the Alt+Tab switcher, repaired when the overlay closes. */
static rect_t alt_tab_overlay_rect;
static bool   alt_tab_overlay_valid;

/* Enhanced WM state */
static int alt_tab_active = 0;
static wm_window_t *alt_tab_candidates[WM_MAX_WINDOWS];
static int alt_tab_count = 0;
static int alt_tab_index = 0;

static int current_desktop = 0;
static wm_window_t *desktop_windows[WM_MAX_DESKTOPS][WM_MAX_WINDOWS];
static int desktop_win_count[WM_MAX_DESKTOPS] = {0};

static int show_desktop_prev_desktop = -1;
int show_desktop_active = 0;

/* A window's surface covers the WHOLE frame, title bar included. Keeping the
 * decorations inside the surface means every coordinate the window manager
 * draws with is surface-local, and presenting a window is a single blit. The
 * client area is then just a sub-rect of that surface handed to the app. */
static void client_in_surface(const wm_window_t *w, rect_t *out) {
    if (w->flags & WF_NO_DECOR) { *out = w->frame; out->x = out->y = 0; return; }
    out->x = WM_BORDER_W;
    out->y = WM_BORDER_W + WM_TITLEBAR_H;
    out->w = w->frame.w - WM_BORDER_W * 2;
    out->h = w->frame.h - WM_BORDER_W * 2 - WM_TITLEBAR_H;
}

/* Client area in absolute screen coordinates. */
static void client_on_screen(const wm_window_t *w, rect_t *out) {
    client_in_surface(w, out);
    out->x += w->frame.x;
    out->y += w->frame.y;
}

void wm_client_screen_rect(const wm_window_t *w, rect_t *out) {
    if (w) client_on_screen(w, out);
}

/* Total screen area a window occupies, including its drop shadow. */
void wm_visual_rect(const wm_window_t *w, rect_t *out) {
    *out = w->frame;
    if (w->flags & WF_MAXIMIZED) return;
    rect_inset(out, -WM_SHADOW_PAD, -WM_SHADOW_PAD);
}

void wm_window_damage(const wm_window_t *w) {
    rect_t vr;
    wm_visual_rect(w, &vr);
    rect_t clip = { 0, 0, screen_w, screen_h };
    rect_t vis;
    if (rect_intersect(&vr, &clip, &vis))
        fb_add_damage(vis.x, vis.y, vis.w, vis.h);
}

/* ---- window animations ---------------------------------------------------
 *
 * Animations interpolate a *visual* rect and opacity only; w->frame always
 * holds the final geometry so hit-testing and client layout never see the
 * in-between states. Evaluated from the wall clock each compose, so frame
 * drops just skip steps instead of desyncing. */

static int anim_lerp(int a, int b, int t) {          /* t: 0..1024 */
    return a + (int)(((int64_t)(b - a) * t) >> 10);
}

/* Alpha a window is presenting right now. Chaining animations read this as
 * their alpha_from, so interrupting a fade jumps nowhere: a minimize that is
 * half faded out restores from that same opacity instead of snapping to 0. */
static int anim_alpha_now(const wm_window_t *w, uint32_t now) {
    if (w->anim == WM_ANIM_NONE) return 255;
    if (now - w->anim_start >= w->anim_dur) return w->anim_alpha_to;
    int t = (int)(((now - w->anim_start) * 1024) / w->anim_dur);
    return anim_lerp(w->anim_alpha_from, w->anim_alpha_to, t);
}

static int ease_out_cubic(int t) {                   /* t: 0..1024 */
    float x = t / 1024.0f;
    float u = 1.0f - x;
    float e = 1.0f - u * u * u;
    return (int)(e * 1024.0f + 0.5f);
}

static int ease_in_cubic(int t) {                    /* t: 0..1024 */
    float x = t / 1024.0f;
    return (int)(x * x * x * 1024.0f + 0.5f);
}

static void anim_rect_lerp(const rect_t *a, const rect_t *b, int t, rect_t *out) {
    out->x = anim_lerp(a->x, b->x, t);
    out->y = anim_lerp(a->y, b->y, t);
    out->w = anim_lerp(a->w, b->w, t);
    out->h = anim_lerp(a->h, b->h, t);
}

static void anim_begin(wm_window_t *w, int kind, const rect_t *from,
                       const rect_t *to, uint32_t dur_ms,
                       int alpha_from, int alpha_to) {
    w->anim = kind;
    w->anim_start = timer_get_ms();
    w->anim_dur = dur_ms ? dur_ms : 1;
    w->anim_from = *from;
    w->anim_to = *to;
    w->anim_alpha_from = alpha_from;
    w->anim_alpha_to = alpha_to;
}

/* Current visual rect + alpha. When the animation has just completed the
 * final values are returned and `finished` is set; the caller decides what
 * completion means (destroy, minimize, or just settle). */
static void anim_eval(const wm_window_t *w, uint32_t now,
                      rect_t *vis, int *alpha, bool *finished) {
    *finished = false;
    if (w->anim == WM_ANIM_NONE) {
        *vis = w->frame;
        *alpha = 255;
        return;
    }
    uint32_t dt = now - w->anim_start;
    bool ease_in = (w->anim == WM_ANIM_CLOSE || w->anim == WM_ANIM_MINIMIZE);
    if (dt >= w->anim_dur) {
        *vis = w->anim_to;
        *alpha = w->anim_alpha_to;
        *finished = true;
        return;
    }
    int t = (int)((dt * 1024) / w->anim_dur);
    int e = ease_in ? ease_in_cubic(t) : ease_out_cubic(t);
    anim_rect_lerp(&w->anim_from, &w->anim_to, e, vis);
    *alpha = anim_lerp(w->anim_alpha_from, w->anim_alpha_to, t);
    if (vis->w < 8) vis->w = 8;
    if (vis->h < 8) vis->h = 8;
}

/* Where the window would be drawn right now (mid-animation aware). Used as
 * the `from` rect when a new animation interrupts an old one. */
static void visual_now(const wm_window_t *w, uint32_t now, rect_t *vis) {
    int alpha;
    bool fin;
    anim_eval(w, now, vis, &alpha, &fin);
    /* A finished animation's anim_to is the best "from": for minimize it is
     * the dock pill even though the logical frame is already the window. */
    if (w->anim == WM_ANIM_NONE) *vis = w->frame;
}

/* A drag or resize grabbed mid-animation: move the logical frame to where
 * the window is *drawn* so the interaction continues from what the user
 * sees instead of snapping to the animation's target. */
static void anim_adopt_visual(wm_window_t *w) {
    if (w->anim == WM_ANIM_NONE) return;
    rect_t vis;
    visual_now(w, timer_get_ms(), &vis);
    w->frame.x = vis.x;
    w->frame.y = vis.y;
    client_on_screen(w, &w->client);
}

/* The small pill a minimize/restore animation targets on the dock. */
static void dock_pill_rect(const wm_window_t *w, rect_t *out) {
    int tx = 0, ty = 0;
    desktop_dock_target(w, &tx, &ty);
    out->w = 72;
    out->h = 36;
    out->x = tx - out->w / 2;
    out->y = ty - out->h / 2;
}

/* Cancel any in-flight animation; the visual snaps to the logical frame. */
static void anim_cancel(wm_window_t *w) {
    if (w->anim != WM_ANIM_NONE) {
        w->anim = WM_ANIM_NONE;
        w->last_visual_valid = false;
        wm_window_damage(w);
    }
}

/* Repair the screen area a window occupied last frame (used when it moves,
 * hides, or is destroyed mid-animation). */
static void damage_last_visual(wm_window_t *w) {
    if (!w->last_visual_valid) return;
    rect_t vr = w->last_visual;
    rect_inset(&vr, -WM_SHADOW_PAD, -WM_SHADOW_PAD);
    rect_t clip = { 0, 0, screen_w, screen_h };
    rect_t vis;
    if (rect_intersect(&vr, &clip, &vis))
        fb_add_damage(vis.x, vis.y, vis.w, vis.h);
    w->last_visual_valid = false;
}

/* ---- lifecycle ---------------------------------------------------------- */

void wm_init(int w, int h) {
    ui_theme_init();
    screen_w = w;
    screen_h = h;
    win_count = 0;
    focus = NULL;
    for (int i = 0; i < WM_MAX_WINDOWS; i++) windows[i] = NULL;
}

static void sync_surface(wm_window_t *w);

void wm_resize(int w, int h) {
    if (w <= 0 || h <= 0) return;
    screen_w = w;
    screen_h = h;
    /* Clamp every window back onto the shrunk screen. */
    for (int i = 0; i < win_count; i++) {
        wm_window_t *win = windows[i];
        if (!win) continue;
        win->anim = WM_ANIM_NONE;   /* mode change: drop in-flight anims */
        win->last_visual_valid = false;
        if (win->frame.w > screen_w) win->frame.w = screen_w;
        if (win->frame.h > screen_h) win->frame.h = screen_h;
        if (win->frame.x > screen_w - WM_MIN_W) win->frame.x = screen_w - WM_MIN_W;
        if (win->frame.y > screen_h - WM_MIN_H) win->frame.y = screen_h - WM_MIN_H;
        sync_surface(win);
        client_on_screen(win, &win->client);
        wm_invalidate(win);
    }
    fb_add_damage(0, 0, screen_w, screen_h);
}

void wm_shutdown(void) {
    for (int i = 0; i < win_count; i++) {
        if (windows[i] && windows[i]->surf) surface_destroy(windows[i]->surf);
    }
    win_count = 0;
    focus = NULL;
}

static void sync_surface(wm_window_t *w) {
    if (w->surf && w->surf->w == w->frame.w && w->surf->h == w->frame.h) return;
    surface_t *ns = surface_create(w->frame.w, w->frame.h);
    if (!ns) {
        /* Allocation failed: roll the frame back to the size the surface
         * actually backs, otherwise every paint pass writes past the old
         * (smaller) allocation. */
        if (w->surf) { w->frame.w = w->surf->w; w->frame.h = w->surf->h; }
        client_on_screen(w, &w->client);
        return;
    }
    if (w->surf) surface_destroy(w->surf);
    w->surf = ns;
    w->dirty = true;
}

wm_window_t *wm_create(const char *title, int x, int y, int w, int h) {
    if (win_count >= WM_MAX_WINDOWS) return NULL;
    if (w < WM_MIN_W) w = WM_MIN_W;
    if (h < WM_MIN_H + WM_TITLEBAR_H) h = WM_MIN_H + WM_TITLEBAR_H;
    if (w > screen_w) w = screen_w;
    if (h > screen_h) h = screen_h;

    wm_window_t *win = kzalloc(sizeof(wm_window_t));
    if (!win) return NULL;

    win->frame.x = x;
    win->frame.y = y;
    win->frame.w = w;
    win->frame.h = h;
    win->restore = win->frame;
    win->id = next_id++;
    win->visible = true;
    win->dirty = true;
    if (title) {
        int n = (int)strlen(title);
        if (n > WM_TITLE_MAX - 1) n = WM_TITLE_MAX - 1;
        for (int i = 0; i < n; i++) win->title[i] = title[i];
        win->title[n] = 0;
    }
    win->surf = surface_create(w, h);
    if (!win->surf) { kfree(win); return NULL; }

    client_on_screen(win, &win->client);
    windows[win_count++] = win;
    wm_focus(win);
    /* Open animation: grow from a centered 80% rect while fading in. */
    rect_t from = { win->frame.x + win->frame.w / 10,
                    win->frame.y + win->frame.h / 10,
                    win->frame.w * 8 / 10, win->frame.h * 8 / 10 };
    anim_begin(win, WM_ANIM_OPEN, &from, &win->frame, 190, 0, 255);
    return win;
}

void wm_destroy(wm_window_t *w) {
    if (!w) return;
    /* Damage the last *presented* rect too: mid-animation the visual rect
     * differs from the frame, and the frame alone would leave ghost pixels. */
    damage_last_visual(w);
    wm_window_damage(w);
    int idx = -1;
    for (int i = 0; i < win_count; i++) if (windows[i] == w) { idx = i; break; }
    if (idx < 0) return;
    if (hot_btn_win == w) { hot_btn_win = NULL; hot_btn_slot = -1; }
    if (press_btn_win == w) { press_btn_win = NULL; press_btn_slot = -1; }
    /* The desktop menu bar must not outlive the window that hosts it. */
    desktop_clear_menu_bar_for(w);
    if (focus == w) {
        /* Focus falls to the window underneath, or the new topmost. */
        focus = (idx > 0) ? windows[idx - 1] : NULL;
    }
    for (int i = idx; i < win_count - 1; i++) windows[i] = windows[i + 1];
    win_count--;
    /* Purge the destroyed window from the Alt+Tab candidate list: it holds
     * raw pointers, so a later cycle would wm_focus() freed memory. */
    for (int i = 0; i < alt_tab_count; i++) {
        if (alt_tab_candidates[i] == w) {
            for (int j = i; j < alt_tab_count - 1; j++)
                alt_tab_candidates[j] = alt_tab_candidates[j + 1];
            alt_tab_count--;
            if (alt_tab_index >= alt_tab_count) alt_tab_index = 0;
            break;
        }
    }
    /* The fallback focus target was never focused, so mark it properly:
     * the old guard tested focus->focused (always false here) and left the
     * new window unpainted/unfocused. */
    if (focus) { focus->focused = true; focus->dirty = true; }
    if (w->surf) surface_destroy(w->surf);
    kfree(w);
    if (focus) wm_invalidate(focus);
}

void wm_close(wm_window_t *w) {
    if (!w) return;
    if (w->anim == WM_ANIM_CLOSE) return;   /* already animating out */
    kprintf("[WM] close '%s'\n", w->title);
    /* A minimized window is already off-screen; wm_compose skips it, so a
     * close animation would never finish and the window would linger in the
     * list. Tear it down immediately instead. */
    if (w->flags & WF_MINIMIZED) {
        if (w->on_close) w->on_close(w);
        w->anim_pending_destroy = false;
        wm_destroy(w);
        return;
    }
    if (w->on_close) w->on_close(w);
    /* Move focus off the dying window: its client state (w->user) is freed
     * by on_close, so no paint/event may run during the close animation. */
    if (focus == w) {
        int idx = -1;
        for (int i = 0; i < win_count; i++)
            if (windows[i] == w) { idx = i; break; }
        focus = (idx > 0) ? windows[idx - 1] : NULL;
        if (focus) { focus->focused = true; focus->dirty = true; }
        wm_raise(focus);
    }
    /* Shrink toward the center and fade; wm_compose destroys at the end. */
    uint32_t now = timer_get_ms();
    rect_t vis;
    visual_now(w, now, &vis);
    int nw = vis.w * 9 / 10, nh = vis.h * 9 / 10;
    rect_t to = { vis.x + (vis.w - nw) / 2, vis.y + (vis.h - nh) / 2,
                  nw, nh };
    anim_begin(w, WM_ANIM_CLOSE, &vis, &to, 150,
               anim_alpha_now(w, now), 0);
    w->anim_pending_destroy = true;
    wm_window_damage(w);
}

void wm_minimize(wm_window_t *w) {
    if (!w || !w->visible || (w->flags & WF_MINIMIZED) ||
        w->anim == WM_ANIM_CLOSE || w->anim == WM_ANIM_MINIMIZE)
        return;
    uint32_t now = timer_get_ms();
    rect_t vis, pill;
    visual_now(w, now, &vis);
    dock_pill_rect(w, &pill);
    anim_begin(w, WM_ANIM_MINIMIZE, &vis, &pill, 240,
               anim_alpha_now(w, now), 0);
    wm_window_damage(w);
}

void wm_restore(wm_window_t *w) {
    if (!w || w->anim == WM_ANIM_CLOSE) return;
    if (!(w->flags & WF_MINIMIZED) && w->anim != WM_ANIM_MINIMIZE &&
        w->anim != WM_ANIM_RESTORE)
        return;
    bool was_min = (w->flags & WF_MINIMIZED) != 0;
    w->flags &= ~WF_MINIMIZED;
    rect_t vis;
    if (w->anim == WM_ANIM_MINIMIZE || w->anim == WM_ANIM_RESTORE) {
        /* Mid-flight: chain from the current interpolated position. */
        visual_now(w, timer_get_ms(), &vis);
    } else if (was_min) {
        /* Sitting in the dock: grow back out of the icon. */
        dock_pill_rect(w, &vis);
    } else {
        vis = w->frame;
    }
    anim_begin(w, WM_ANIM_RESTORE, &vis, &w->frame, 220,
               anim_alpha_now(w, timer_get_ms()), 255);
    wm_invalidate(w);
    wm_window_damage(w);
}

void wm_invalidate(wm_window_t *w) { if (w) w->dirty = true; }

void wm_invalidate_all(void) {
    for (int i = 0; i < win_count; i++) windows[i]->dirty = true;
}

void wm_raise(wm_window_t *w) {
    if (!w) return;
    int idx = -1;
    for (int i = 0; i < win_count; i++) if (windows[i] == w) { idx = i; break; }
    if (idx < 0 || idx == win_count - 1) return;
    for (int i = idx; i < win_count - 1; i++) windows[i] = windows[i + 1];
    windows[win_count - 1] = w;
}

int wm_window_count(void) { return win_count; }

wm_window_t *wm_window_at(int index) {
    if (index < 0 || index >= win_count) return NULL;
    return windows[index];
}

/* The i-th window in creation order.
 *
 * wm_window_at() indexes z-order, and raising a window moves it to the end of
 * the array, so any UI that keys off it (taskbar buttons, say) reshuffles and
 * can end up pointing at a different window after an unrelated focus change.
 * Ordering by id is stable for the lifetime of the window. */
wm_window_t *wm_window_by_creation(int index) {
    if (index < 0) return NULL;
    for (int i = 0; i < win_count; i++) {
        int rank = 0;
        for (int j = 0; j < win_count; j++)
            if (windows[j]->id < windows[i]->id) rank++;
        if (rank == index) return windows[i];
    }
    return NULL;
}

wm_window_t *wm_find(const char *title) {
    if (!title) return NULL;
    for (int i = 0; i < win_count; i++)
        if (strcmp(windows[i]->title, title) == 0) return windows[i];
    return NULL;
}

/* Find by title PREFIX. Window titles carry app suffixes ("Files — Storage &
 * Package Manager"), so taskbar/dock matching must not depend on the exact
 * full string: exact matching silently made dock clicks relaunch apps. */
wm_window_t *wm_find_prefix(const char *prefix) {
    if (!prefix || !prefix[0]) return NULL;
    size_t n = strlen(prefix);
    for (int i = 0; i < win_count; i++) {
        if (strncmp(windows[i]->title, prefix, n) == 0) return windows[i];
    }
    return NULL;
}

wm_window_t *wm_focused(void) { return focus; }

bool wm_capture_active(void) {
    for (int i = 0; i < win_count; i++)
        if (windows[i]->flags & (WF_DRAGGING | WF_RESIZING)) return true;
    return false;
}
wm_window_t *wm_first_of(void) { return win_count ? windows[0] : NULL; }

int wm_visible_count(void) {
    int n = 0;
    for (int i = 0; i < win_count; i++)
        if (windows[i]->visible && !(windows[i]->flags & WF_MINIMIZED)) n++;
    return n;
}

wm_window_t *wm_visible_at(int index) {
    int n = 0;
    for (int i = 0; i < win_count; i++) {
        wm_window_t *w = windows[i];
        if (!w->visible || (w->flags & WF_MINIMIZED)) continue;
        if (n == index) return w;
        n++;
    }
    return NULL;
}

/* ---- hit testing -------------------------------------------------------- */

wm_window_t *wm_window_at_point(int x, int y) {
    for (int i = win_count - 1; i >= 0; i--) {
        wm_window_t *w = windows[i];
        if (!w->visible || (w->flags & WF_MINIMIZED)) continue;
        if (w->anim == WM_ANIM_CLOSE) continue;   /* clicks pass through */
        if (rect_contains_point(&w->frame, x, y)) return w;
    }
    return NULL;
}

typedef enum { HIT_CLIENT, HIT_TITLE, HIT_CLOSE, HIT_MIN, HIT_MAX, HIT_EDGE } hit_t;

/* Modern traffic-light buttons on the top-left of the titlebar */
#define BTN_SIZE 12
#define BTN_GAP  8
#define BTN_START_X 14

static int btn_x(const wm_window_t *w, int slot) {
    /* slot 0 = close, 1 = maximize, 2 = minimize */
    int x0 = w->frame.x + BTN_START_X;
    if (slot == 0) return x0;
    if (slot == 2) return x0 + (BTN_SIZE + BTN_GAP);
    return x0 + (BTN_SIZE + BTN_GAP) * 2;
}

static hit_t hit_test(const wm_window_t *w, int x, int y, wm_edge_t *edge_out) {
    if (edge_out) *edge_out = EDGE_NONE;
    if (!rect_contains_point(&w->frame, x, y)) return HIT_CLIENT;
    if (w->flags & WF_NO_DECOR) return HIT_CLIENT;

    /* The title bar stays hit-testable while maximized */
    int tb_y = w->frame.y + WM_BORDER_W;
    if (y >= tb_y && y < tb_y + WM_TITLEBAR_H) {
        for (int slot = 0; slot < 3; slot++) {
            int bx = btn_x(w, slot);
            int by = tb_y + (WM_TITLEBAR_H - BTN_SIZE) / 2;
            if (x >= bx - 3 && x < bx + BTN_SIZE + 3 && y >= by - 3 && y < by + BTN_SIZE + 3)
                return slot == 0 ? HIT_CLOSE : (slot == 1 ? HIT_MAX : HIT_MIN);
        }
        return HIT_TITLE;
    }

    /* A maximized window already fills the work area, so it has no edges left
     * to grab; only the title bar above is interactive. */
    if (w->flags & WF_MAXIMIZED) return HIT_CLIENT;

    /* Resize edges just inside the frame; corners take priority over sides. */
    int g = 6;
    int fx0 = w->frame.x, fy0 = w->frame.y;
    int fx1 = w->frame.x + w->frame.w, fy1 = w->frame.y + w->frame.h;
    bool near_l = x < fx0 + g, near_r = x >= fx1 - g;
    bool near_t = y < fy0 + g, near_b = y >= fy1 - g;
    bool in_h = x >= fx0 - g && x <= fx1 + g;
    bool in_v = y >= fy0 - g && y <= fy1 + g;
    if (in_h && in_v) {
        if (near_t && near_l) { if (edge_out) *edge_out = EDGE_NW; return HIT_EDGE; }
        if (near_t && near_r) { if (edge_out) *edge_out = EDGE_NE; return HIT_EDGE; }
        if (near_b && near_l) { if (edge_out) *edge_out = EDGE_SW; return HIT_EDGE; }
        if (near_b && near_r) { if (edge_out) *edge_out = EDGE_SE; return HIT_EDGE; }
        if (near_t) { if (edge_out) *edge_out = EDGE_N; return HIT_EDGE; }
        if (near_b) { if (edge_out) *edge_out = EDGE_S; return HIT_EDGE; }
        if (near_l) { if (edge_out) *edge_out = EDGE_W; return HIT_EDGE; }
        if (near_r) { if (edge_out) *edge_out = EDGE_E; return HIT_EDGE; }
    }
    return HIT_CLIENT;
}

/* Titlebar traffic-light hover: slot 0=close 1=max 2=min, -1 = none. macOS
 * reveals the glyph only while hovered, so the WM repaints just the window
 * chrome (decor_only) when the hot button changes. hot_btn_win/hot_btn_slot
 * live with the other WM state at the top of the file. */
static int button_slot_at(const wm_window_t *w, int x, int y) {
    if (w->flags & (WF_NO_DECOR | WF_MINIMIZED)) return -1;
    int tb_y = w->frame.y + WM_BORDER_W;
    if (y < tb_y || y >= tb_y + WM_TITLEBAR_H) return -1;
    for (int slot = 0; slot < 3; slot++) {
        int bx = btn_x(w, slot);
        int by = tb_y + (WM_TITLEBAR_H - BTN_SIZE) / 2;
        if (x >= bx - 3 && x < bx + BTN_SIZE + 3 &&
            y >= by - 3 && y < by + BTN_SIZE + 3)
            return slot;
    }
    return -1;
}

static void update_button_hover(wm_window_t *w, int x, int y) {
    int slot = w ? button_slot_at(w, x, y) : -1;
    if (w == hot_btn_win && slot == hot_btn_slot) return;
    if (hot_btn_win) {
        hot_btn_win->decor_only = true;
        hot_btn_win->dirty = true;
    }
    if (w && slot >= 0) {
        w->decor_only = true;
        w->dirty = true;
    }
    hot_btn_win = (slot >= 0) ? w : NULL;
    hot_btn_slot = slot;
}

/* Re-derive hover from the current pointer position. Used after geometry
 * moves a window under a stationary pointer (snap, maximize, drag release):
 * the tracked hot button would otherwise stay stale until the next move. */
static void refresh_button_hover(void) {
    int mx = input_mouse_x(), my = input_mouse_y();
    update_button_hover(wm_window_at_point(mx, my), mx, my);
}

/* ---- pointer cursors ------------------------------------------------------
 * The WM owns cursor feedback: everything else on screen leaves the shape at
 * CUR_ARROW, so edge-hover and resize-grab hints live here. */

static cursor_shape_t cursor_for_edge(wm_edge_t e) {
    switch (e) {
        case EDGE_N:  case EDGE_S:  return CUR_RESIZE_V;
        case EDGE_E:  case EDGE_W:  return CUR_RESIZE_H;
        case EDGE_NE: case EDGE_SW: return CUR_RESIZE_NESW;
        case EDGE_NW: case EDGE_SE: return CUR_RESIZE_NWSE;
        default:                    return CUR_ARROW;
    }
}

/* Cursor for the pointer merely hovering the desktop/a window. */
static void update_hover_cursor(wm_window_t *w, int x, int y) {
    if (!w) { cursor_set_shape(CUR_ARROW); return; }
    wm_edge_t edge;
    switch (hit_test(w, x, y, &edge)) {
        case HIT_EDGE: cursor_set_shape(cursor_for_edge(edge)); break;
        case HIT_CLOSE:
        case HIT_MIN:
        case HIT_MAX:  cursor_set_shape(CUR_HAND); break;
        default:       cursor_set_shape(CUR_ARROW); break;
    }
}

/* ---- drag-to-snap --------------------------------------------------------- */

#define WM_SNAP_MARGIN 28

/* Snap zone the pointer currently picks out while dragging: corners yield
 * quarters, plain edges yield halves, the middle yields none. */
static wm_edge_t snap_zone_at(int px, int py) {
    bool near_l = px < WM_SNAP_MARGIN;
    bool near_r = px >= screen_w - WM_SNAP_MARGIN;
    bool near_t = py < WM_SNAP_MARGIN;
    bool near_b = py >= screen_h - WM_SNAP_MARGIN;
    if (near_t && near_l) return EDGE_NW;
    if (near_t && near_r) return EDGE_NE;
    if (near_b && near_l) return EDGE_SW;
    if (near_b && near_r) return EDGE_SE;
    if (near_l) return EDGE_W;
    if (near_r) return EDGE_E;
    if (near_t) return EDGE_N;
    if (near_b) return EDGE_S;
    return EDGE_NONE;
}

/* Screen rect a snap edge lands on. An empty rect means "not a snap zone". */
static rect_t snap_target_rect(int edge) {
    int half_w = screen_w / 2;
    int half_h = screen_h / 2;
    rect_t r = { 0, 0, 0, 0 };
    switch (edge) {
        case EDGE_W:  r.x = 0; r.y = 0; r.w = half_w;  r.h = screen_h; break;
        case EDGE_E:  r.x = half_w; r.y = 0; r.w = half_w; r.h = screen_h; break;
        case EDGE_N:  r.x = 0; r.y = 0; r.w = screen_w; r.h = half_h; break;
        case EDGE_S:  r.x = 0; r.y = half_h; r.w = screen_w; r.h = half_h; break;
        case EDGE_NW: r.x = 0; r.y = 0; r.w = half_w; r.h = half_h; break;
        case EDGE_NE: r.x = half_w; r.y = 0; r.w = half_w; r.h = half_h; break;
        case EDGE_SW: r.x = 0; r.y = half_h; r.w = half_w; r.h = half_h; break;
        case EDGE_SE: r.x = half_w; r.y = half_h; r.w = half_w; r.h = half_h; break;
        default: break;
    }
    return r;
}

/* Show or hide the drag-to-snap preview for the pointer position. */
static void update_snap_preview(wm_window_t *w, int px, int py) {
    wm_edge_t zone = ((w->flags & WF_DRAGGING) && !(w->flags & WF_MAXIMIZED))
                     ? snap_zone_at(px, py) : EDGE_NONE;
    if (zone != EDGE_NONE) {
        snap_preview_rect = snap_target_rect(zone);
        snap_preview_active = true;
    } else if (snap_preview_active) {
        snap_preview_active = false;
    }
}

static void clear_snap_preview(void) {
    snap_preview_active = false;
}

static void clamp_to_screen(wm_window_t *w) {
    if (w->frame.w > screen_w) w->frame.w = screen_w;
    if (w->frame.h > screen_h) w->frame.h = screen_h;
    if (w->frame.x > screen_w - 60) w->frame.x = screen_w - 60;
    if (w->frame.y > screen_h - WM_TITLEBAR_H - 4) w->frame.y = screen_h - WM_TITLEBAR_H - 4;
    if (w->frame.x < -w->frame.w + 60) w->frame.x = -w->frame.w + 60;
    if (w->frame.y < 0) w->frame.y = 0;
    client_on_screen(w, &w->client);
}

static void toggle_maximize(wm_window_t *w) {
    wm_window_damage(w);
    rect_t before;
    visual_now(w, timer_get_ms(), &before);
    if (w->flags & WF_MAXIMIZED) {
        w->frame = w->restore;
        w->flags &= ~WF_MAXIMIZED;
    } else {
        w->restore = w->frame;
        w->frame.x = 0;
        w->frame.y = 0;
        w->frame.w = screen_w;
        w->frame.h = screen_h;
        w->flags |= WF_MAXIMIZED;
    }
    client_on_screen(w, &w->client);
    sync_surface(w);
    anim_begin(w, WM_ANIM_GEOMETRY, &before, &w->frame, 200, 255, 255);
    wm_invalidate(w);
    wm_window_damage(w);
    refresh_button_hover();
}

void wm_focus(wm_window_t *w) {
    /* A closing window's client state is already freed; it must not take
     * focus (keys would reach its event handler). */
    if (w && (w->anim == WM_ANIM_CLOSE || w->anim_pending_destroy)) return;
    if (focus == w) { if (w) wm_raise(w); return; }
    if (focus) { focus->focused = false; focus->dirty = true; }
    focus = w;
    if (w) { w->focused = true; w->dirty = true; wm_raise(w); }
}

/* ---- event dispatch ------------------------------------------------------ */

static void apply_resize(wm_window_t *w, wm_edge_t e, int dx, int dy) {
    wm_window_damage(w);
    /* Recompute from the geometry captured at grab time. The old code applied
     * the cumulative pointer delta to the already-resized frame on every
     * motion event, so deltas compounded (+10 then +20 gave +30) and the
     * frame could grow past the surface allocation with no upper clamp. */
    int x = w->orig_x, y = w->orig_y;
    int ww = w->orig_w, hh = w->orig_h;
    switch (e) {
        case EDGE_N:  y += dy; hh -= dy; break;
        case EDGE_S:  hh += dy; break;
        case EDGE_E:  ww += dx; break;
        case EDGE_W:  x += dx; ww -= dx; break;
        case EDGE_NE: y += dy; hh -= dy; ww += dx; break;
        case EDGE_NW: y += dy; hh -= dy; x += dx; ww -= dx; break;
        case EDGE_SE: hh += dy; ww += dx; break;
        case EDGE_SW: hh += dy; x += dx; ww -= dx; break;
        default: return;
    }
    if (ww < WM_MIN_W) {
        if (e == EDGE_W || e == EDGE_NW || e == EDGE_SW) x -= (WM_MIN_W - ww);
        ww = WM_MIN_W;
    }
    if (hh < WM_MIN_H + WM_TITLEBAR_H) {
        if (e == EDGE_N || e == EDGE_NE || e == EDGE_NW) y -= (WM_MIN_H + WM_TITLEBAR_H - hh);
        hh = WM_MIN_H + WM_TITLEBAR_H;
    }
    /* Clamp to the screen: oversized frames produced surfaces larger than
     * the backing store could hold and unclipped blits past the buffer. */
    if (ww > screen_w) {
        if (e == EDGE_W || e == EDGE_NW || e == EDGE_SW) x -= (ww - screen_w);
        ww = screen_w;
    }
    if (hh > screen_h) {
        if (e == EDGE_N || e == EDGE_NE || e == EDGE_NW) y -= (hh - screen_h);
        hh = screen_h;
    }
    w->frame.x = x; w->frame.y = y; w->frame.w = ww; w->frame.h = hh;
    client_on_screen(w, &w->client);
    sync_surface(w);
    wm_invalidate(w);
    wm_window_damage(w);
}

bool wm_handle_event(const gui_event_t *e) {
    if (!e) return false;

    if (e->type == EV_MOUSE_DOWN) {
        wm_window_t *w = wm_window_at_point(e->x, e->y);
        if (!w) return false;
        wm_focus(w);

        wm_edge_t edge;
        hit_t hit = hit_test(w, e->x, e->y, &edge);
        /* Press feedback on the traffic lights: the pressed look survives
         * until the mouse button is released, wherever the release lands. */
        if (hit == HIT_CLOSE || hit == HIT_MIN || hit == HIT_MAX) {
            press_btn_win = w;
            press_btn_slot = hit == HIT_CLOSE ? 0 : (hit == HIT_MIN ? 2 : 1);
        }
        switch (hit) {
            case HIT_CLOSE:
                cursor_set_shape(CUR_HAND);
                wm_close(w);
                return true;
            case HIT_MIN:
                cursor_set_shape(CUR_HAND);
                wm_minimize(w);
                return true;
            case HIT_MAX:
                cursor_set_shape(CUR_HAND);
                toggle_maximize(w);
                return true;
            case HIT_TITLE: {
                if (e->button == 2) { wm_close(w); return true; }
                bool dbl = (e->x - last_click_x) < 6 && (e->x - last_click_x) > -6 &&
                           (e->y - last_click_y) < 6 && (e->y - last_click_y) > -6 &&
                           (e->timestamp - last_click_time) < 500;
                last_click_time = e->timestamp;
                last_click_x = e->x;
                last_click_y = e->y;
                if (dbl) { toggle_maximize(w); return true; }
                if (w->flags & WF_MAXIMIZED) return true;
                anim_adopt_visual(w);
                anim_cancel(w);
                w->flags |= WF_DRAGGING;
                w->grab_px = e->x;
                w->grab_py = e->y;
                w->orig_x = w->frame.x;
                w->orig_y = w->frame.y;
                clear_snap_preview();
                return true;
            }
            case HIT_EDGE:
                if (w->flags & WF_MAXIMIZED) return true;
                cursor_set_shape(cursor_for_edge(edge));
                anim_adopt_visual(w);
                anim_cancel(w);
                w->flags |= WF_RESIZING;
                w->grab_edge = edge;
                w->grab_px = e->x;
                w->grab_py = e->y;
                w->orig_x = w->frame.x;
                w->orig_y = w->frame.y;
                w->orig_w = w->frame.w;
                w->orig_h = w->frame.h;
                return true;
            case HIT_CLIENT:
            default:
                if (w->event) w->event(w, e);
                return true;
        }
    }

    if (e->type == EV_MOUSE_MOVE) {
        /* If any window is being dragged or resized, it retains exclusive mouse capture */
        wm_window_t *w = NULL;
        for (int i = 0; i < win_count; i++) {
            if (windows[i]->flags & (WF_DRAGGING | WF_RESIZING)) {
                w = windows[i];
                break;
            }
        }
        if (!w) {
            w = wm_window_at_point(e->x, e->y);
            if (w && (w->flags & WF_MINIMIZED)) w = NULL;
        }
        if (!w) {
            update_button_hover(NULL, e->x, e->y);
            if (snap_preview_active) clear_snap_preview();
            cursor_set_shape(CUR_ARROW);
            return false;
        }

        if (w->flags & WF_DRAGGING) {
            int nx = w->orig_x + (e->x - w->grab_px);
            int ny = w->orig_y + (e->y - w->grab_py);
            if (nx != w->frame.x || ny != w->frame.y) {
                wm_window_damage(w);
                w->frame.x = nx;
                w->frame.y = ny;
                clamp_to_screen(w);
                wm_window_damage(w);
            }
            /* Drag-to-snap: preview follows the pointer while it nears an
             * edge; the preview itself is painted in wm_compose. */
            update_snap_preview(w, e->x, e->y);
            cursor_set_shape(CUR_ARROW);
            return true;
        }
        if (w->flags & WF_RESIZING) {
            apply_resize(w, w->grab_edge, e->x - w->grab_px, e->y - w->grab_py);
            cursor_set_shape(cursor_for_edge(w->grab_edge));
            return true;
        }
        update_button_hover(w, e->x, e->y);
        update_hover_cursor(w, e->x, e->y);
        if (w->event) return w->event(w, e);
        return false;
    }

    if (e->type == EV_MOUSE_UP) {
        press_btn_win = NULL;
        press_btn_slot = -1;
        for (int i = 0; i < win_count; i++) {
            wm_window_t *w = windows[i];
            if (w->flags & WF_DRAGGING) {
                w->flags &= ~WF_DRAGGING;
                w->grab_edge = EDGE_NONE;
                cursor_set_shape(CUR_ARROW);
                /* Releasing inside a snap zone commits the zone: the preview
                 * the user watched is exactly what they get. */
                if (snap_preview_active) {
                    wm_edge_t zone = snap_zone_at(e->x, e->y);
                    clear_snap_preview();
                    if (zone != EDGE_NONE) wm_snap_window(w, zone);
                }
                refresh_button_hover();
                return true;
            }
            if (w->flags & WF_RESIZING) {
                wm_window_damage(w);
                w->flags &= ~WF_RESIZING;
                w->grab_edge = EDGE_NONE;
                cursor_set_shape(CUR_ARROW);
                wm_window_damage(w);
                refresh_button_hover();
                return true;
            }
        }
        wm_window_t *w = wm_window_at_point(e->x, e->y);
        if (w && w->event) return w->event(w, e);
        return false;
    }

    if (e->type == EV_MOUSE_SCROLL) {
        wm_window_t *w = wm_window_at_point(e->x, e->y);
        if (!w) return false;
        wm_focus(w);
        if (w->event) return w->event(w, e);
        return false;
    }

    if (e->type == EV_KEY_DOWN) {
        if (!focus || (focus->flags & WF_MINIMIZED)) return false;
        if (focus->event) return focus->event(focus, e);
        return false;
    }

    return false;
}

/* ---- painting ------------------------------------------------------------ */


static void glyph_px(surface_t *s, int x, int y, color_t c) {
    surface_pixel(s, x, y, c);
}

/* macOS traffic-light glyphs, revealed only while the button is hovered.
 * Drawn in dark warm gray, ~7px inside the 12px circle. */
static void draw_button_glyph(surface_t *s, int bx, int by, int slot) {
    color_t c = RGB(0x45, 0x2C, 0x28);
    int cx = bx + BTN_SIZE / 2, cy = by + BTN_SIZE / 2;
    if (slot == 0) {                       /* close: X */
        for (int i = -3; i <= 3; i++) {
            glyph_px(s, cx + i, cy + i, c);
            glyph_px(s, cx + i, cy - i, c);
        }
    } else if (slot == 2) {                /* minimize: – */
        for (int i = -3; i <= 3; i++) glyph_px(s, cx + i, cy, c);
    } else {                               /* maximize: + */
        for (int i = -3; i <= 3; i++) {
            glyph_px(s, cx, cy + i, c);
            glyph_px(s, cx + i, cy, c);
        }
    }
}

/* Flat feedback for the traffic lights: hover lifts the fill one step toward
 * white, pressed sinks it toward black, and both reveal the glyph. No
 * translucency — the shade is baked into an opaque colour. */
#define BTN_STATE_IDLE     0
#define BTN_STATE_HOVER    1
#define BTN_STATE_PRESSED  2

static color_t color_shade(color_t c, int delta) {
    int r = (int)((c >> 16) & 0xFF) + delta;
    int g = (int)((c >> 8) & 0xFF) + delta;
    int b = (int)(c & 0xFF) + delta;
    if (r > 255) r = 255;
    if (r < 0) r = 0;
    if (g > 255) g = 255;
    if (g < 0) g = 0;
    if (b > 255) b = 255;
    if (b < 0) b = 0;
    return RGB((uint32_t)r, (uint32_t)g, (uint32_t)b);
}

static void draw_traffic_light(surface_t *s, const rect_t *r, color_t base,
                               int slot, int state) {
    color_t fill = base;
    if (state == BTN_STATE_HOVER)      fill = color_shade(base, 30);
    else if (state == BTN_STATE_PRESSED) fill = color_shade(base, -38);
    surface_rounded_fill(s, r, 6, fill);
    if (state == BTN_STATE_HOVER)
        surface_rounded_outline(s, r, 6, RGB(0xFF, 0xFF, 0xFF), 1);
    if (state != BTN_STATE_IDLE)
        draw_button_glyph(s, r->x, r->y, slot);
}

static void draw_decorations(wm_window_t *w) {
    surface_t *s = w->surf;
    if (!s) return;

    color_t text = w->focused ? TH_TEXT_PRIMARY : TH_TEXT_SECONDARY;

    /* Rounded frame edge. The present path clips the corners to the same
     * radius, so the outline only needs to look right along the arc. */
    rect_t r = { 0, 0, w->frame.w, w->frame.h };
    if (w->flags & (WF_NO_DECOR | WF_MAXIMIZED))
        surface_rect_outline(s, &r, TH_BORDER, 1);
    else
        surface_rounded_outline(s, &r, WM_RADIUS, TH_BORDER, 1);

    if (w->flags & WF_NO_DECOR) return;

    /* Title bar: soft vertical gradient with a hairline separator. No
     * bevels or hard accent borders — focus reads through the lights and
     * title brightness instead. */
    rect_t tb = { 1, 1, w->frame.w - 2, WM_TITLEBAR_H };
    if (w->focused)
        surface_gradient_v(s, &tb, TH_SURFACE_ALT, TH_SURFACE);
    else
        surface_fill_rect(s, &tb, TH_SURFACE);
    /* Faint top highlight, like light catching the bar's upper edge. */
    for (int x = 2; x < w->frame.w - 2; x++)
        surface_pixel_blend(s, x, 1, RGB(255, 255, 255), 16);
    rect_t sep = { 1, WM_TITLEBAR_H, w->frame.w - 2, 1 };
    surface_fill_rect(s, &sep, TH_BORDER);

    /* Traffic lights: macOS #FF5F57 / #FEBC2E / #28C840, neutral gray while
     * the window is unfocused. Hover lifts the fill and reveals the glyph;
     * pressed sinks it. State is tracked from mouse-move events, not
     * re-derived here, so a moved repaint stays consistent. */
    int by = tb.y + (tb.h - BTN_SIZE) / 2;
    int x_close = 1 + BTN_START_X;
    int x_min   = x_close + (BTN_SIZE + BTN_GAP);
    int x_max   = x_min + (BTN_SIZE + BTN_GAP);

    color_t c_off   = RGB(0x74, 0x78, 0x80);
    color_t c_close = w->focused ? RGB(0xFF, 0x5F, 0x57) : c_off;
    color_t c_min   = w->focused ? RGB(0xFE, 0xBC, 0x2E) : c_off;
    color_t c_max   = w->focused ? RGB(0x28, 0xC8, 0x40) : c_off;

    int hot = (w == hot_btn_win) ? hot_btn_slot : -1;
    int prs = (w == press_btn_win) ? press_btn_slot : -1;

    rect_t r_close = { x_close, by, BTN_SIZE, BTN_SIZE };
    rect_t r_min   = { x_min,   by, BTN_SIZE, BTN_SIZE };
    rect_t r_max   = { x_max,   by, BTN_SIZE, BTN_SIZE };
    draw_traffic_light(s, &r_close, c_close, 0,
                       hot == 0 ? (prs == 0 ? BTN_STATE_PRESSED : BTN_STATE_HOVER)
                                : BTN_STATE_IDLE);
    draw_traffic_light(s, &r_min,   c_min,   2,
                       hot == 2 ? (prs == 2 ? BTN_STATE_PRESSED : BTN_STATE_HOVER)
                                : BTN_STATE_IDLE);
    draw_traffic_light(s, &r_max,   c_max,   1,
                       hot == 1 ? (prs == 1 ? BTN_STATE_PRESSED : BTN_STATE_HOVER)
                                : BTN_STATE_IDLE);

    /* Centered title */
    int tw = text_width(font_bold(), w->title);
    int tx = (w->frame.w - tw) / 2;
    if (tx < x_max + BTN_SIZE + 16) tx = x_max + BTN_SIZE + 16;
    int ty = tb.y + (tb.h - 15) / 2;
    text_draw_n(s, font_bold(), tx, ty, w->title, w->frame.w - tx - 16, text);
}

/* Corner radius used when presenting: square for bare/maximized windows,
 * scaled down with the visual size so dock animations stay rounded. */
static int present_radius(const wm_window_t *w, const rect_t *vis) {
    if (w->flags & (WF_NO_DECOR | WF_MAXIMIZED)) return 0;
    if (w->frame.w <= 0) return WM_RADIUS;
    int r = (int)(((int64_t)WM_RADIUS * vis->w) / w->frame.w);
    if (r < 0) r = 0;
    if (r > WM_RADIUS) r = WM_RADIUS;
    return r;
}

/* Ambient shadow: stacked 2px AA rings with a linear falloff — the cheap
 * software equivalent of a gaussian blur. ~9 rings per window. */
static void draw_window_shadow(uint32_t *bb, int stride, const rect_t *r,
                               int radius, int alpha_scale) {
    const int blur = 18, step = 2, peak = 120;
    for (int e = 0; e < blur; e += step) {
        /* Band [e, e+step) outside the window: an outline of the rect
         * inflated by e+step, stroked `step` px inside its edge. */
        rect_t rr = { r->x - (e + step), r->y - (e + step),
                      r->w + 2 * (e + step), r->h + 2 * (e + step) };
        int a = (peak * (blur - e)) / blur;
        a = (a * alpha_scale) / 255;
        if (a <= 0) continue;
        ui_bb_ring(bb, stride, &rr, radius + e + step, RGB(0, 0, 0), step, a);
    }
}

/* ---- screen-space overlays (back buffer) ----------------------------------
 * Both overlays paint over every window, so they run after the window loop.
 * Neither is translucent: flat surface fill + 1px border + accent edge, the
 * same tokens the rest of the design system uses. */

/* Drag-to-snap preview: a flat accent-edged panel showing where the dragged
 * window would land. Repairs the previous footprint with damage so the panel
 * disappears cleanly when the drag ends. */
static void draw_snap_preview(uint32_t *bb, int stride) {
    if (!snap_preview_active) {
        if (snap_preview_painted_valid) {
            rect_t d = snap_preview_painted;
            rect_inset(&d, -WM_SHADOW_PAD, -WM_SHADOW_PAD);
            fb_add_damage(d.x, d.y, d.w, d.h);
            snap_preview_painted_valid = false;
        }
        return;
    }
    ui_render_panel(bb, stride, &snap_preview_rect);
    ui_bb_ring(bb, stride, &snap_preview_rect, RADIUS_WINDOW,
               TH_ACCENT_PRIMARY, 2, 255);
    rect_t d = snap_preview_rect;
    if (snap_preview_painted_valid)
        rect_union(&d, &snap_preview_painted, &d);
    rect_inset(&d, -WM_SHADOW_PAD, -WM_SHADOW_PAD);
    fb_add_damage(d.x, d.y, d.w, d.h);
    snap_preview_painted = snap_preview_rect;
    snap_preview_painted_valid = true;
}

/* Copy `src` into `out` so its rendered width stays under `budget`, marking a
 * truncation with an ellipsis. Returns the copied length. */
static int fit_prefix(const baked_font_t *f, const char *src, int budget,
                      char *out, int outsz) {
    int n = 0;
    while (src[n] && n < outsz - 1) n++;
    if (text_width(f, src) <= budget) {
        for (int k = 0; k <= n && k < outsz; k++) out[k] = src[k];
        out[n] = 0;
        return n;
    }
    /* Leave room for the "..." plus the terminator inside `out`. */
    int cap = outsz - 4;
    for (int keep = (n - 1 < cap ? n - 1 : cap); keep > 4; keep--) {
        int k = 0;
        for (; k < keep; k++) out[k] = src[k];
        out[k] = '.'; out[k + 1] = '.'; out[k + 2] = '.'; out[k + 3] = 0;
        if (text_width(f, out) <= budget) return k + 3;
    }
    out[0] = 0;
    return 0;
}

/* Alt+Tab switcher: flat cards with the window titles, accent edge on the
 * current selection. Laid out in rows centered in the work area so the top
 * bar and dock stay clear. */
static void draw_alt_tab_overlay(uint32_t *bb, int stride) {
    if (!alt_tab_active || alt_tab_count <= 0) {
        if (alt_tab_overlay_valid) {
            rect_t d = alt_tab_overlay_rect;
            rect_inset(&d, -WM_SHADOW_PAD, -WM_SHADOW_PAD);
            fb_add_damage(d.x, d.y, d.w, d.h);
            alt_tab_overlay_valid = false;
        }
        return;
    }
    const int cw = 208, ch = 104, gap = 16;
    int per_row = alt_tab_count;
    int maxw = screen_w - 80;
    if (per_row * cw + (per_row - 1) * gap > maxw) {
        per_row = maxw / (cw + gap);
        if (per_row < 1) per_row = 1;
    }
    int rows = (alt_tab_count + per_row - 1) / per_row;
    int total_w = per_row * cw + (per_row - 1) * gap;
    int total_h = rows * ch + (rows - 1) * gap;
    int x0 = (screen_w - total_w) / 2;
    int top = 56, bottom = screen_h - 76;
    int y0 = top + ((bottom - top) - total_h) / 2;
    if (y0 < top) y0 = top;

    /* Track the overlay's footprint: the next pass repairs this rect. */
    alt_tab_overlay_rect = rect_make(x0, y0, total_w, total_h);
    alt_tab_overlay_valid = true;

    for (int i = 0; i < alt_tab_count; i++) {
        int col = i % per_row, row = i / per_row;
        rect_t card = { x0 + col * (cw + gap), y0 + row * (ch + gap), cw, ch };
        bool sel = (i == alt_tab_index);
        ui_render_panel(bb, stride, &card);
        if (sel) {
            ui_bb_ring(bb, stride, &card, RADIUS_WINDOW, TH_ACCENT_PRIMARY, 2, 255);
            /* Flat selection bar so the highlight survives any border tuning. */
            rect_t bar = { card.x + 12, card.y + card.h - 12, cw - 24, 3 };
            blit_fill(bb, stride * 4, &bar, TH_ACCENT_PRIMARY);
        }
        const baked_font_t *f = font_ui();
        char label[WM_TITLE_MAX];
        fit_prefix(f, alt_tab_candidates[i]->title, cw - 24,
                   label, WM_TITLE_MAX);
        int tw = text_width(f, label);
        int tx = card.x + (cw - tw) / 2;
        int ty = card.y + (ch - f->line_height) / 2;
        text_draw_bb(bb, stride, f, tx, ty, label,
                     sel ? TH_TEXT_PRIMARY : TH_TEXT_SECONDARY);
    }
    rect_t d = alt_tab_overlay_rect;
    rect_inset(&d, -WM_SHADOW_PAD, -WM_SHADOW_PAD);
    fb_add_damage(d.x, d.y, d.w, d.h);
}

void wm_compose(void) {
    uint32_t now = timer_get_ms();
    for (int i = 0; i < win_count; i++) {
        wm_window_t *w = windows[i];
        /* anim_pending_destroy is set when the close animation *starts*, so
         * only skip presenting once the animation has fully finished. */
        if (!w->visible || (w->flags & WF_MINIMIZED) ||
            (w->anim_pending_destroy && w->anim == WM_ANIM_NONE)) {
            /* Hidden this frame: repair whatever the last present left. */
            damage_last_visual(w);
            continue;
        }

        if (w->dirty || !w->surf) {
            rect_t client;
            client_in_surface(w, &client);
            if (w->surf) {
                /* decor_only repaints chrome without touching client pixels
                 * (titlebar-button hover glyphs use this path). During the
                 * close animation the client's on_close already freed its
                 * state, so paint must not run — decorations are WM-owned
                 * and stay safe to redraw. */
                if (w->paint && !w->decor_only &&
                    w->anim != WM_ANIM_CLOSE && !w->anim_pending_destroy)
                    w->paint(w, w->surf, &client);
                draw_decorations(w);
            }
            w->dirty = false;
            w->decor_only = false;
        }

        /* Resolve the visual rect + alpha for this frame. */
        rect_t vis;
        int alpha;
        bool finished;
        bool anim_involved = (w->anim != WM_ANIM_NONE);
        anim_eval(w, now, &vis, &alpha, &finished);
        if (finished) {
            anim_involved = true;
            if (w->anim == WM_ANIM_CLOSE) {
                /* on_close already ran; the post-pass destroys the window. */
                w->anim = WM_ANIM_NONE;
                continue;
            }
            if (w->anim == WM_ANIM_MINIMIZE) {
                w->flags |= WF_MINIMIZED;
                w->anim = WM_ANIM_NONE;
                damage_last_visual(w);
                continue;
            }
            w->anim = WM_ANIM_NONE;
            vis = w->frame;
            alpha = 255;
        }
        if (alpha < 8) {          /* nearly invisible: skip the blit */
            damage_last_visual(w);
            w->last_visual = vis;
            w->last_visual_valid = true;
            continue;
        }

        /* Repair the previous frame's pixels when the window moved. */
        if (anim_involved && w->last_visual_valid) {
            rect_t u;
            rect_union(&w->last_visual, &vis, &u);
            rect_inset(&u, -WM_SHADOW_PAD, -WM_SHADOW_PAD);
            rect_t clip = { 0, 0, screen_w, screen_h };
            rect_t iv;
            if (rect_intersect(&u, &clip, &iv))
                fb_add_damage(iv.x, iv.y, iv.w, iv.h);
        }

        uint32_t *bb = fb_get_backbuffer();
        if (bb && !(w->flags & WF_MAXIMIZED)) {
            int rad = present_radius(w, &vis);
            draw_window_shadow(bb, fb_get_stride(), &vis, rad, alpha);
        }

        if (w->surf)
            surface_present_fx(w->surf, vis.x, vis.y, vis.w, vis.h,
                              alpha, present_radius(w, &vis));
        w->last_visual = vis;
        w->last_visual_valid = true;
    }

    /* Close animations that finished this pass get destroyed now. wm_destroy
     * compacts the windows[] array, so restart the scan after each one.
     * anim_pending_destroy is set when the animation *starts* — only destroy
     * once anim_eval has reported completion (anim back to NONE). */
    for (int i = 0; i < win_count; ) {
        if (windows[i]->anim_pending_destroy &&
            windows[i]->anim == WM_ANIM_NONE)
            wm_destroy(windows[i]);
        else
            i++;
    }

    /* Screen-space overlays sit above every window. Both repaint only while
     * they carry state, and repair their own footprint through fb damage. */
    if (snap_preview_active || snap_preview_painted_valid ||
        alt_tab_active || alt_tab_overlay_valid) {
        uint32_t *bb = fb_get_backbuffer();
        if (bb) {
            int stride = fb_get_stride();
            draw_snap_preview(bb, stride);
            draw_alt_tab_overlay(bb, stride);
        }
    }
}

bool wm_any_dirty(void) {
    if (alt_tab_active) return true;
    if (snap_preview_active) return true;
    /* An overlay's footprint still needs one repaint to leave the screen. */
    if (snap_preview_painted_valid || alt_tab_overlay_valid) return true;
    for (int i = 0; i < win_count; i++) {
        wm_window_t *w = windows[i];
        /* Any live animation must keep the frame gate open. */
        if (w->anim != WM_ANIM_NONE || w->anim_pending_destroy) return true;
        if (w->visible && (w->dirty || !w->surf)) return true;
        /* Drags/resizes move the window without repainting its surface. */
        if (w->flags & (WF_DRAGGING | WF_RESIZING)) return true;
    }
    return false;
}

/* ---- Enhanced WM features -------------------------------------------------- */

/* Build list of visible, non-minimized windows on current desktop for Alt+Tab */
static void build_alt_tab_list(void) {
    alt_tab_count = 0;
    for (int i = win_count - 1; i >= 0; i--) {
        wm_window_t *w = windows[i];
        if (w->visible && !(w->flags & WF_MINIMIZED) &&
            w->anim != WM_ANIM_CLOSE)
            alt_tab_candidates[alt_tab_count++] = w;
        if (alt_tab_count >= WM_MAX_WINDOWS) break;
    }
}

/* Alt+Tab: cycle to next window */
void wm_cycle_next(void) {
    if (!alt_tab_active) {
        build_alt_tab_list();
        if (alt_tab_count == 0) return;
        alt_tab_active = 1;
        /* The list is topmost-first, so the first press lands on the window
         * *under* the current one — the switch users expect from Alt+Tab. */
        alt_tab_index = alt_tab_count > 1 ? 1 : 0;
    } else {
        alt_tab_index = (alt_tab_index + 1) % alt_tab_count;
    }
    if (alt_tab_index < alt_tab_count) {
        wm_focus(alt_tab_candidates[alt_tab_index]);
        wm_raise(alt_tab_candidates[alt_tab_index]);
    }
}

/* Alt+Shift+Tab: cycle to previous window */
void wm_cycle_prev(void) {
    if (!alt_tab_active) {
        build_alt_tab_list();
        if (alt_tab_count == 0) return;
        alt_tab_active = 1;
        alt_tab_index = alt_tab_count > 1 ? alt_tab_count - 1 : 0;
    } else {
        alt_tab_index = (alt_tab_index - 1 + alt_tab_count) % alt_tab_count;
    }
    if (alt_tab_index < alt_tab_count) {
        wm_focus(alt_tab_candidates[alt_tab_index]);
        wm_raise(alt_tab_candidates[alt_tab_index]);
    }
}

/* End Alt+Tab mode (called on Alt release) */
void wm_alt_tab_end(void) {
    alt_tab_active = 0;
    alt_tab_count = 0;
    alt_tab_index = 0;
}

/* Snap window to screen edge (Win+Arrow) */
void wm_snap_window(wm_window_t *w, int edge) {
    if (!w || (w->flags & (WF_MAXIMIZED | WF_MINIMIZED))) return;
    rect_t target = snap_target_rect(edge);
    if (rect_is_empty(&target)) return;
    wm_window_damage(w);
    rect_t before;
    visual_now(w, timer_get_ms(), &before);
    w->frame = target;
    sync_surface(w);
    anim_begin(w, WM_ANIM_GEOMETRY, &before, &w->frame, 200, 255, 255);
    wm_invalidate(w);
    wm_window_damage(w);
    refresh_button_hover();
}

/* Toggle maximize state */
void wm_toggle_maximize(wm_window_t *w) {
    if (!w) return;
    wm_window_damage(w);
    rect_t before;
    visual_now(w, timer_get_ms(), &before);
    if (w->flags & WF_MAXIMIZED) {
        w->frame = w->restore;
        w->flags &= ~WF_MAXIMIZED;
    } else {
        w->restore = w->frame;
        w->frame.x = 0;
        w->frame.y = 0;
        w->frame.w = screen_w;
        w->frame.h = screen_h;
        w->flags |= WF_MAXIMIZED;
    }
    sync_surface(w);
    anim_begin(w, WM_ANIM_GEOMETRY, &before, &w->frame, 200, 255, 255);
    wm_invalidate(w);
    wm_window_damage(w);
    refresh_button_hover();
}

/* Minimize all windows (Win+D) */
void wm_minimize_all(void) {
    if (show_desktop_active) return;
    show_desktop_active = 1;
    show_desktop_prev_desktop = current_desktop;
    for (int i = 0; i < win_count; i++) {
        if (windows[i]->visible && !(windows[i]->flags & WF_MINIMIZED))
            wm_minimize(windows[i]);
    }
}

/* Restore all minimized windows */
void wm_restore_all(void) {
    if (!show_desktop_active) return;
    for (int i = 0; i < win_count; i++) {
        if (windows[i]->flags & WF_MINIMIZED)
            wm_restore(windows[i]);
    }
    show_desktop_active = 0;
    show_desktop_prev_desktop = -1;
}

/* Virtual desktop support */
void wm_switch_desktop(int idx) {
    if (idx < 0 || idx >= WM_MAX_DESKTOPS || idx == current_desktop) return;
    
    /* Save current desktop windows */
    desktop_win_count[current_desktop] = win_count;
    for (int i = 0; i < win_count; i++) {
        desktop_windows[current_desktop][i] = windows[i];
    }
    
    /* Load target desktop windows */
    current_desktop = idx;
    win_count = desktop_win_count[current_desktop];
    for (int i = 0; i < win_count; i++) {
        windows[i] = desktop_windows[current_desktop][i];
    }
    
    focus = NULL;
    for (int i = win_count - 1; i >= 0; i--) {
        if (windows[i]->visible && !(windows[i]->flags & WF_MINIMIZED)) {
            wm_focus(windows[i]);
            break;
        }
    }
    wm_invalidate_all();
    fb_add_damage(0, 0, screen_w, screen_h);
}

int wm_current_desktop(void) {
    return current_desktop;
}

void wm_move_to_desktop(wm_window_t *w, int idx) {
    if (!w || idx < 0 || idx >= WM_MAX_DESKTOPS || idx == current_desktop) return;
    
    /* Remove from current desktop */
    for (int i = 0; i < win_count; i++) {
        if (windows[i] == w) {
            for (int j = i; j < win_count - 1; j++) {
                windows[j] = windows[j + 1];
            }
            win_count--;
            break;
        }
    }
    
    /* Add to target desktop */
    if (desktop_win_count[idx] < WM_MAX_WINDOWS) {
        desktop_windows[idx][desktop_win_count[idx]++] = w;
    }
}

void wm_tile_all(void) {
    int vis[WM_MAX_WINDOWS];
    rect_t before[WM_MAX_WINDOWS];
    int count = 0;
    uint32_t now = timer_get_ms();
    for (int i = 0; i < win_count; i++) {
        if (windows[i]->visible && !(windows[i]->flags & WF_MINIMIZED)) {
            vis[count] = i;
            visual_now(windows[i], now, &before[count]);
            count++;
        }
    }
    if (count == 0) return;
    for (int i = 0; i < count; i++) wm_window_damage(windows[vis[i]]);
    int work_h = screen_h - 40;
    if (count == 1) {
        wm_window_t *w = windows[vis[0]];
        w->frame.x = 90;
        w->frame.y = 50;
        w->frame.w = screen_w - 180;
        w->frame.h = work_h - 60;
        sync_surface(w);
        wm_invalidate(w);
    } else if (count == 2) {
        wm_window_t *w1 = windows[vis[0]];
        wm_window_t *w2 = windows[vis[1]];
        int half_w = (screen_w - 130) / 2;
        w1->frame.x = 100;
        w1->frame.y = 50;
        w1->frame.w = half_w;
        w1->frame.h = work_h - 60;
        w2->frame.x = 100 + half_w + 14;
        w2->frame.y = 50;
        w2->frame.w = half_w;
        w2->frame.h = work_h - 60;
        sync_surface(w1);
        sync_surface(w2);
        wm_invalidate(w1);
        wm_invalidate(w2);
    } else {
        int half_w = (screen_w - 130) / 2;
        int half_h = (work_h - 70) / 2;
        for (int i = 0; i < count && i < 4; i++) {
            wm_window_t *w = windows[vis[i]];
            w->frame.x = (i % 2 == 0) ? 100 : (100 + half_w + 14);
            w->frame.y = (i < 2) ? 50 : (half_h + 60);
            w->frame.w = half_w;
            w->frame.h = half_h;
            sync_surface(w);
            wm_invalidate(w);
        }
    }
    for (int i = 0; i < count; i++) {
        anim_begin(windows[vis[i]], WM_ANIM_GEOMETRY, &before[i],
                   &windows[vis[i]]->frame, 200, 255, 255);
        wm_window_damage(windows[vis[i]]);
    }
}
