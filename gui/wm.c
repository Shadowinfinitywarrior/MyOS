#include "wm.h"
#include "myos_icons_baked.h"
#include "theme.h"
#include "cursor.h"
#include "desktop.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../kernel/heap.h"
#include "../kernel/timer.h"
#include "../drivers/framebuffer.h"
#include "../graphics/graphics.h"

/* Optional damage suppression while wm_compose() re-blits unchanged windows
 * into a clean back buffer. */
extern void fb_set_damage_suppress(bool suppress);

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

/* Saved pre-snap rect so dragging a snapped window away restores its size. */
static struct {
    wm_window_t *win;
    rect_t       restore;
    bool         active;
} snap_saved[WM_MAX_WINDOWS];

/* Deferred un-maximize when grabbing a maximized window's titlebar: we wait
 * until the pointer actually moves >4px so double-clicks still toggle cleanly. */
static wm_window_t *drag_unmax_win;
static int          drag_unmax_px, drag_unmax_py;

/* Shared work area constants — synced dynamically via wm_set_work_margins(). */
static int g_wm_top_h    = 46;
static int g_wm_bottom_h = 74;
#define TOP_BAR_HEIGHT    (g_wm_top_h)
#define DOCK_RESERVE_H    (g_wm_bottom_h)

void wm_set_work_margins(int top_h, int bottom_h) {
    if (top_h < 24) top_h = 24;
    if (top_h > 80) top_h = 80;
    if (bottom_h < 0) bottom_h = 0;
    if (bottom_h > 120) bottom_h = 120;
    g_wm_top_h = top_h;
    g_wm_bottom_h = bottom_h;
}

static void compute_work_area(rect_t *out) {
    out->x = 0;
    out->y = TOP_BAR_HEIGHT;
    out->w = screen_w;
    out->h = screen_h - TOP_BAR_HEIGHT - DOCK_RESERVE_H;
    if (out->h < WM_MIN_H) out->h = WM_MIN_H;
}

static void snap_save_set(wm_window_t *w, const rect_t *r) {
    if (!w || !r) return;
    int free_i = -1;
    for (int i = 0; i < WM_MAX_WINDOWS; i++) {
        if (snap_saved[i].active && snap_saved[i].win == w) {
            snap_saved[i].restore = *r;
            return;
        }
        if (!snap_saved[i].active && free_i < 0) free_i = i;
    }
    if (free_i >= 0) {
        snap_saved[free_i].win = w;
        snap_saved[free_i].restore = *r;
        snap_saved[free_i].active = true;
    }
}

static bool snap_save_take(wm_window_t *w, rect_t *out) {
    if (!w) return false;
    for (int i = 0; i < WM_MAX_WINDOWS; i++) {
        if (snap_saved[i].active && snap_saved[i].win == w) {
            if (out) *out = snap_saved[i].restore;
            snap_saved[i].active = false;
            snap_saved[i].win = NULL;
            return true;
        }
    }
    return false;
}

static void snap_save_clear(wm_window_t *w) {
    snap_save_take(w, NULL);
}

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
    if (t <= 0) return 0;
    if (t >= 1024) return 1024;
    int64_t u = 1024 - t;
    return 1024 - (int)((u * u * u) >> 20);
}

static int ease_in_cubic(int t) {                    /* t: 0..1024 */
    if (t <= 0) return 0;
    if (t >= 1024) return 1024;
    int64_t x = t;
    return (int)((x * x * x) >> 20);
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
    rect_t work;
    compute_work_area(&work);
    /* Clamp every window back onto the resized work area. */
    for (int i = 0; i < win_count; i++) {
        wm_window_t *win = windows[i];
        if (!win) continue;
        win->anim = WM_ANIM_NONE;   /* mode change: drop in-flight anims */
        win->last_visual_valid = false;
        if (win->flags & WF_MAXIMIZED) {
            win->frame = work;
        } else {
            if (win->frame.w > screen_w) win->frame.w = screen_w;
            if (win->frame.h > work.h) win->frame.h = work.h;
            if (win->frame.x > screen_w - WM_MIN_W) win->frame.x = screen_w - WM_MIN_W;
            if (win->frame.y > work.y + work.h - WM_TITLEBAR_H) win->frame.y = work.y + work.h - WM_TITLEBAR_H;
            if (win->frame.y < work.y) win->frame.y = work.y;
        }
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
    rect_t work;
    compute_work_area(&work);
    if (w > work.w) w = work.w;
    if (h > work.h) h = work.h;
    if (y < work.y) y = work.y;
    if (y > work.y + work.h - WM_TITLEBAR_H - 8)
        y = work.y + work.h - WM_TITLEBAR_H - 8;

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
    if (drag_unmax_win == w) drag_unmax_win = NULL;
    snap_save_clear(w);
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

/* Snap zone the pointer currently picks out while dragging:
 *   left edge  (x <= 4)                  -> half-screen left
 *   right edge (x >= screen_w - 5)       -> half-screen right
 *   top edge   (y <= TOP_BAR_HEIGHT + 2) -> maximize to full work area
 */
static wm_edge_t snap_zone_at(int px, int py) {
    if (px <= 4) return EDGE_W;
    if (px >= screen_w - 5) return EDGE_E;
    if (py <= TOP_BAR_HEIGHT + 2) return EDGE_N;
    return EDGE_NONE;
}

/* Screen rect a snap edge lands on. An empty rect means "not a snap zone".
 * Uses shared work area to respect top bar and dock. */
static rect_t snap_target_rect(int edge) {
    rect_t work;
    compute_work_area(&work);
    int half_w = work.w / 2;
    int half_h = work.h / 2;
    rect_t r = { 0, 0, 0, 0 };
    switch (edge) {
        case EDGE_W:  r.x = work.x; r.y = work.y; r.w = half_w; r.h = work.h; break;
        case EDGE_E:  r.x = work.x + half_w; r.y = work.y; r.w = work.w - half_w; r.h = work.h; break;
        case EDGE_N:  r = work; break;
        case EDGE_S:  r.x = work.x; r.y = work.y + half_h; r.w = work.w; r.h = work.h - half_h; break;
        case EDGE_NW: r.x = work.x; r.y = work.y; r.w = half_w; r.h = half_h; break;
        case EDGE_NE: r.x = work.x + half_w; r.y = work.y; r.w = work.w - half_w; r.h = half_h; break;
        case EDGE_SW: r.x = work.x; r.y = work.y + half_h; r.w = half_w; r.h = work.h - half_h; break;
        case EDGE_SE: r.x = work.x + half_w; r.y = work.y + half_h; r.w = work.w - half_w; r.h = work.h - half_h; break;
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
    if (w->frame.h > screen_h - TOP_BAR_HEIGHT) w->frame.h = screen_h - TOP_BAR_HEIGHT;
    if (w->frame.x > screen_w - 60) w->frame.x = screen_w - 60;
    if (w->frame.y > screen_h - DOCK_RESERVE_H - WM_TITLEBAR_H)
        w->frame.y = screen_h - DOCK_RESERVE_H - WM_TITLEBAR_H;
    if (w->frame.x < -w->frame.w + 60) w->frame.x = -w->frame.w + 60;
    /* Keep the titlebar strictly below the top bar so it stays reachable. */
    if (w->frame.y < TOP_BAR_HEIGHT) w->frame.y = TOP_BAR_HEIGHT;
    client_on_screen(w, &w->client);
}

static void toggle_maximize(wm_window_t *w) {
    wm_window_damage(w);
    rect_t before;
    visual_now(w, timer_get_ms(), &before);
    if (w->flags & WF_MAXIMIZED) {
        w->frame = w->restore;
        w->flags &= ~WF_MAXIMIZED;
        snap_save_clear(w);
    } else {
        rect_t saved;
        if (snap_save_take(w, &saved))
            w->restore = saved;
        else
            w->restore = w->frame;
        /* Maximize to work area: respect top bar and dock */
        rect_t work;
        compute_work_area(&work);
        w->frame = work;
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
    if (hh > screen_h - TOP_BAR_HEIGHT) {
        if (e == EDGE_N || e == EDGE_NE || e == EDGE_NW) y -= (hh - (screen_h - TOP_BAR_HEIGHT));
        hh = screen_h - TOP_BAR_HEIGHT;
    }
    if (y < TOP_BAR_HEIGHT) {
        if (e == EDGE_N || e == EDGE_NE || e == EDGE_NW) {
            hh -= (TOP_BAR_HEIGHT - y);
            if (hh < WM_MIN_H + WM_TITLEBAR_H) hh = WM_MIN_H + WM_TITLEBAR_H;
        }
        y = TOP_BAR_HEIGHT;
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
                if (dbl) { drag_unmax_win = NULL; toggle_maximize(w); return true; }
                if (w->flags & WF_MAXIMIZED) {
                    /* Defer un-maximize until pointer moves > 4px so a
                     * second click can still toggle cleanly. */
                    drag_unmax_win = w;
                    drag_unmax_px = e->x;
                    drag_unmax_py = e->y;
                    return true;
                }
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
        /* If user grabs a maximized titlebar and drags past threshold,
         * restore its saved rect centered under the cursor and begin drag. */
        if (drag_unmax_win) {
            int mdx = e->x - drag_unmax_px;
            int mdy = e->y - drag_unmax_py;
            if (mdx * mdx + mdy * mdy > 16) {
                wm_window_t *uw = drag_unmax_win;
                drag_unmax_win = NULL;
                wm_window_damage(uw);
                rect_t rest = uw->restore;
                if (rest.w < WM_MIN_W) rest.w = WM_MIN_W;
                if (rest.h < WM_MIN_H + WM_TITLEBAR_H) rest.h = WM_MIN_H + WM_TITLEBAR_H;
                uw->flags &= ~WF_MAXIMIZED;
                uw->frame.w = rest.w;
                uw->frame.h = rest.h;
                uw->frame.x = e->x - rest.w / 2;
                uw->frame.y = e->y - WM_TITLEBAR_H / 2;
                clamp_to_screen(uw);
                sync_surface(uw);
                wm_invalidate(uw);
                uw->flags |= WF_DRAGGING;
                uw->grab_px = e->x;
                uw->grab_py = e->y;
                uw->orig_x = uw->frame.x;
                uw->orig_y = uw->frame.y;
                clear_snap_preview();
                wm_window_damage(uw);
                return true;
            }
            return true;
        }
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
            int mdx = e->x - w->grab_px;
            int mdy = e->y - w->grab_py;
            /* Dragging a snapped window away from its edge restores its
             * original pre-snap size so the user can move it freely. */
            if (mdx * mdx + mdy * mdy > 16) {
                rect_t rest;
                if (snap_save_take(w, &rest)) {
                    wm_window_damage(w);
                    if (rest.w >= WM_MIN_W && rest.h >= WM_MIN_H + WM_TITLEBAR_H) {
                        w->frame.w = rest.w;
                        w->frame.h = rest.h;
                        w->orig_x = e->x - rest.w / 2;
                        w->orig_y = e->y - WM_TITLEBAR_H / 2;
                        w->grab_px = e->x;
                        w->grab_py = e->y;
                        sync_surface(w);
                        wm_invalidate(w);
                    }
                }
            }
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
        drag_unmax_win = NULL;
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

/* Integer 4x-supersampled anti-aliased filled circle on a surface.
 * Produces crisp, stair-step-free macOS traffic lights with zero floats. */
static void draw_circle_aa(surface_t *s, int x0, int y0, int diam, color_t c) {
    if (!s || diam <= 0) return;
    /* Work in 4x subpixel units: center = (diam*2, diam*2), radius = diam*2 */
    int r4 = diam * 2;
    int r4_sq = r4 * r4;
    for (int dy = 0; dy < diam; dy++) {
        int py = y0 + dy;
        for (int dx = 0; dx < diam; dx++) {
            int px = x0 + dx;
            int sx = dx * 4 - r4;
            int sy = dy * 4 - r4;
            int cov = 0;
            int a1 = sx + 1, a2 = sx + 3;
            int b1 = sy + 1, b2 = sy + 3;
            if (a1 * a1 + b1 * b1 <= r4_sq) cov++;
            if (a2 * a2 + b1 * b1 <= r4_sq) cov++;
            if (a1 * a1 + b2 * b2 <= r4_sq) cov++;
            if (a2 * a2 + b2 * b2 <= r4_sq) cov++;
            if (cov == 4) surface_pixel(s, px, py, c);
            else if (cov > 0) surface_pixel_blend(s, px, py, c, (uint32_t)(cov * 64 - 1));
        }
    }
}

/* Crisp 1px integer-AA ring around a circle of diameter `diam`. */
static void draw_circle_rim_aa(surface_t *s, int x0, int y0, int diam,
                               color_t c, uint32_t alpha) {
    if (!s || diam <= 2 || alpha == 0) return;
    int ro = diam * 2;
    int ri = ro - 4;
    int ro_sq = ro * ro;
    int ri_sq = ri * ri;
    for (int dy = 0; dy < diam; dy++) {
        int py = y0 + dy;
        for (int dx = 0; dx < diam; dx++) {
            int px = x0 + dx;
            int sx = dx * 4 - ro;
            int sy = dy * 4 - ro;
            int cov = 0;
            int xs[2] = { sx + 1, sx + 3 };
            int ys[2] = { sy + 1, sy + 3 };
            for (int iy = 0; iy < 2; iy++) {
                for (int ix = 0; ix < 2; ix++) {
                    int d2 = xs[ix] * xs[ix] + ys[iy] * ys[iy];
                    if (d2 <= ro_sq && d2 >= ri_sq) cov++;
                }
            }
            if (cov > 0)
                surface_pixel_blend(s, px, py, c, (alpha * (uint32_t)cov) / 4U);
        }
    }
}

/* macOS traffic-light glyphs, revealed while the button is hovered or pressed.
 * Crisp integer-aligned ×, −, + centered inside the 12px dot. */
static void draw_button_glyph(surface_t *s, int bx, int by, int slot) {
    color_t c = (slot == 0) ? RGB(0x4D, 0x00, 0x00)
              : (slot == 2) ? RGB(0x6B, 0x44, 0x00)
                            : RGB(0x0A, 0x4A, 0x16);
    int cx = bx + BTN_SIZE / 2, cy = by + BTN_SIZE / 2;
    if (slot == 0) {                       /* close: × */
        for (int i = -3; i <= 2; i++) {
            int x1 = cx + i, y1 = cy + i;
            int x2 = cx - 1 - i, y2 = cy + i;
            glyph_px(s, x1, y1, c);
            glyph_px(s, x2, y2, c);
            surface_pixel_blend(s, x1, y1 + 1, c, 90);
            surface_pixel_blend(s, x2, y2 + 1, c, 90);
        }
    } else if (slot == 2) {                /* minimize: − */
        for (int i = -3; i <= 2; i++) {
            glyph_px(s, cx + i, cy - 1, c);
            surface_pixel_blend(s, cx + i, cy, c, 120);
        }
    } else {                               /* maximize: + */
        for (int i = -3; i <= 2; i++) {
            glyph_px(s, cx - 1, cy + i, c);
            glyph_px(s, cx + i, cy - 1, c);
        }
    }
}

/* Flat feedback for the traffic lights: hover lifts the fill one step toward
 * white, pressed sinks it toward black, and both reveal the glyph. */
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
    if (state == BTN_STATE_HOVER)        fill = color_shade(base, 26);
    else if (state == BTN_STATE_PRESSED) fill = color_shade(base, -34);
    draw_circle_aa(s, r->x, r->y, r->w, fill);
    draw_circle_rim_aa(s, r->x, r->y, r->w,
                       state == BTN_STATE_HOVER ? RGB(255, 255, 255)
                                                : RGB(0, 0, 0),
                       state == BTN_STATE_HOVER ? 96 : 56);
    if (state != BTN_STATE_IDLE)
        draw_button_glyph(s, r->x, r->y, slot);
}

static void draw_decorations(wm_window_t *w) {
    surface_t *s = w->surf;
    if (!s) return;

    color_t text = w->focused ? TH_TEXT_PRIMARY : TH_TEXT_SECONDARY;

    /* Clear active vs inactive contrast using live neutral theme tokens. */
    color_t border_col = w->focused ? TH_BORDER : (ui_theme_is_dark() ? color_shade(TH_BORDER, -12) : color_shade(TH_BORDER, 8));
    color_t titlebar_bg = w->focused ? TH_SURFACE
                                     : (ui_theme_is_dark() ? color_shade(TH_BG_DEEP, -4) : TH_SURFACE_ALT);
    bool rounded = !(w->flags & (WF_NO_DECOR | WF_MAXIMIZED));

    if (!(w->flags & WF_NO_DECOR)) {
        /* Title bar drawn FIRST so the outer rounded border stays razor-sharp
         * on all four corners instead of being overpainted at the top. */
        rect_t tb = { 1, 1, w->frame.w - 2, WM_TITLEBAR_H };
        if (rounded) {
            surface_rounded_fill(s, &tb, WM_RADIUS - 1, titlebar_bg);
            /* Square off bottom corners of titlebar so it meets the separator flush. */
            int sq_h = WM_RADIUS;
            if (sq_h > tb.h / 2) sq_h = tb.h / 2;
            rect_t tb_bot = { 1, tb.y + tb.h - sq_h, w->frame.w - 2, sq_h };
            surface_fill_rect(s, &tb_bot, titlebar_bg);
        } else {
            surface_fill_rect(s, &tb, titlebar_bg);
        }

        /* Subtle 1px inner highlight along top edge (brighter when focused). */
        uint32_t hi_alpha = w->focused ? 24 : 10;
        int hi_pad = rounded ? WM_RADIUS : 1;
        for (int x = hi_pad; x < w->frame.w - hi_pad; x++)
            surface_pixel_blend(s, x, 1, RGB(255, 255, 255), hi_alpha);

        /* Crisp 1px separator beneath the titlebar. */
        rect_t sep = { 1, WM_TITLEBAR_H, w->frame.w - 2, 1 };
        surface_fill_rect(s, &sep,
                          w->focused ? TH_BORDER : (ui_theme_is_dark() ? color_shade(TH_BORDER, -12) : color_shade(TH_BORDER, 8)));

        /* Traffic lights: macOS #FF5F57 / #FEBC2E / #28C840 when focused,
         * muted neutral gray when unfocused. */
        int by = tb.y + (tb.h - BTN_SIZE) / 2;
        int x_close = 1 + BTN_START_X;
        int x_min   = x_close + (BTN_SIZE + BTN_GAP);
        int x_max   = x_min + (BTN_SIZE + BTN_GAP);

        color_t c_off   = RGB(0x5B, 0x60, 0x6B);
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

        /* Centered title aligned to font line height. */
        const baked_font_t *bf = font_bold();
        int lh = bf ? bf->line_height : 15;
        int tw = text_width(bf, w->title);
        int tx = (w->frame.w - tw) / 2;
        if (tx < x_max + BTN_SIZE + 16) tx = x_max + BTN_SIZE + 16;
        int ty = tb.y + (tb.h - lh) / 2;
        text_draw_n(s, bf, tx, ty, w->title, w->frame.w - tx - 16, text);
    }

    /* Crisp 1px inner highlight side edges + outer rounded border drawn LAST. */
    rect_t r = { 0, 0, w->frame.w, w->frame.h };
    if (rounded) {
        if (w->focused && w->frame.w > 4 && w->frame.h > WM_RADIUS * 2) {
            for (int y = WM_RADIUS; y < w->frame.h - WM_RADIUS; y++) {
                surface_pixel_blend(s, 1, y, RGB(255, 255, 255), 10);
                surface_pixel_blend(s, w->frame.w - 2, y, RGB(255, 255, 255), 10);
            }
        }
        surface_rounded_outline(s, &r, WM_RADIUS, border_col, 1);
    } else {
        surface_rect_outline(s, &r, border_col, 1);
    }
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
        /* Band [e, e+step) outside the window, biased 3px downward for soft
         * top-lit elevation without inflating the shadow footprint. */
        int y_off = (e < 6) ? 2 : 3;
        rect_t rr = { r->x - (e + step), r->y - (e + step) + y_off,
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

/* Map a window title prefix to its crisp SDF vector icon ID. */
static int wm_icon_for_title(const char *title) {
    if (!title || !title[0]) return GFX_ICON_MYOS;
    if (strncmp(title, "Terminal", 8) == 0 || strncmp(title, "MyOS Terminal", 13) == 0 ||
        strncmp(title, "Shell", 5) == 0)       return GFX_ICON_TERMINAL;
    if (strncmp(title, "Browser", 7) == 0 || strncmp(title, "MyOS Browser", 12) == 0 ||
        strncmp(title, "NetSurf", 7) == 0)     return GFX_ICON_BROWSER;
    if (strncmp(title, "Files", 5) == 0)       return GFX_ICON_FILES;
    if (strncmp(title, "Editor", 6) == 0 || strncmp(title, "Text", 4) == 0)
                                               return GFX_ICON_EDITOR;
    if (strncmp(title, "Calculator", 10) == 0) return GFX_ICON_CALCULATOR;
    if (strncmp(title, "Music", 5) == 0 || strncmp(title, "Audio", 5) == 0)
                                               return GFX_ICON_MUSIC;
    if (strncmp(title, "Video", 5) == 0 || strncmp(title, "Image", 5) == 0 ||
        strncmp(title, "Picture", 7) == 0)     return GFX_ICON_IMAGES;
    if (strncmp(title, "Archive", 7) == 0 || strncmp(title, "Package", 7) == 0)
                                               return GFX_ICON_PACKAGES;
    if (strncmp(title, "Settings", 8) == 0 || strncmp(title, "Server", 6) == 0)
                                               return GFX_ICON_SETTINGS;
    if (strncmp(title, "System", 6) == 0)      return GFX_ICON_SYSINFO;
    if (strncmp(title, "Disk", 4) == 0)        return GFX_ICON_DISK;
    if (strncmp(title, "Notes", 5) == 0)       return GFX_ICON_NOTES;
    if (strncmp(title, "Calendar", 8) == 0)    return GFX_ICON_CALENDAR;
    if (strncmp(title, "Network", 7) == 0)     return GFX_ICON_BROWSER;
    if (strncmp(title, "Power", 5) == 0)       return GFX_ICON_POWER;
    if (strncmp(title, "Help", 4) == 0)        return GFX_ICON_HELP;
    if (strncmp(title, "About", 5) == 0)       return GFX_ICON_ABOUT;
    if (strncmp(title, "Screenshot", 10) == 0) return GFX_ICON_SCREENSHOT;
    return GFX_ICON_MYOS;
}

/* Alt+Tab switcher: centered neutral flat overlay panel containing tiles
 * with each window's SDF icon and title. Selected item wears a neutral lift
 * plus a crisp accent outline and bottom bar. */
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
    const int cw = 136, ch = 104, gap = 12, pad = 16;
    int per_row = alt_tab_count;
    int maxw = screen_w - 80 - pad * 2;
    if (per_row * cw + (per_row - 1) * gap > maxw) {
        per_row = maxw / (cw + gap);
        if (per_row < 1) per_row = 1;
    }
    int rows = (alt_tab_count + per_row - 1) / per_row;
    int grid_w = per_row * cw + (per_row - 1) * gap;
    int grid_h = rows * ch + (rows - 1) * gap;
    int total_w = grid_w + pad * 2;
    int total_h = grid_h + pad * 2;
    int x0 = (screen_w - total_w) / 2;
    int top = 56, bottom = screen_h - 76;
    int y0 = top + ((bottom - top) - total_h) / 2;
    if (y0 < top) y0 = top;

    /* Outer neutral flat container panel. */
    rect_t container = { x0, y0, total_w, total_h };
    alt_tab_overlay_rect = container;
    alt_tab_overlay_valid = true;
    ui_render_panel(bb, stride, &container);

    const baked_font_t *f = font_ui();
    const int icon_sz = 40;
    for (int i = 0; i < alt_tab_count; i++) {
        int col = i % per_row, row = i / per_row;
        rect_t card = { x0 + pad + col * (cw + gap), y0 + pad + row * (ch + gap), cw, ch };
        bool sel = (i == alt_tab_index);
        if (sel) {
            rect_t bg = { card.x, card.y, card.w, card.h };
            blit_fill(bb, stride * 4, &bg, TH_SURFACE_ALT);
            ui_bb_ring(bb, stride, &card, RADIUS_CARD, TH_ACCENT_PRIMARY, 2, 255);
            rect_t bar = { card.x + 18, card.y + card.h - 6, cw - 36, 2 };
            blit_fill(bb, stride * 4, &bar, TH_ACCENT_PRIMARY);
        } else {
            ui_bb_ring(bb, stride, &card, RADIUS_CARD, TH_BORDER, 1, 180);
        }
        int bid = myos_icon_for_name(alt_tab_candidates[i]->title);
        if (bid >= 0) {
            myos_icon_draw_scaled(bb, stride, screen_w, screen_h,
                                  card.x + (cw - icon_sz) / 2, card.y + 16, icon_sz, bid);
        } else {
            int icon_id = wm_icon_for_title(alt_tab_candidates[i]->title);
            gfx_draw_app_icon(bb, stride, screen_w, screen_h,
                              card.x + (cw - icon_sz) / 2, card.y + 16, icon_sz, icon_id);
        }
        char label[WM_TITLE_MAX];
        fit_prefix(f, alt_tab_candidates[i]->title, cw - 14,
                   label, WM_TITLE_MAX);
        int tw = text_width(f, label);
        int tx = card.x + (cw - tw) / 2;
        int ty = card.y + 66;
        text_draw_bb(bb, stride, f, tx, ty, label,
                     sel ? TH_TEXT_PRIMARY : TH_TEXT_SECONDARY);
    }
    rect_t d = alt_tab_overlay_rect;
    rect_inset(&d, -WM_SHADOW_PAD, -WM_SHADOW_PAD);
    fb_add_damage(d.x, d.y, d.w, d.h);
}

static bool rect_contains_rect(const rect_t *outer, const rect_t *inner) {
    return inner->x >= outer->x &&
           inner->y >= outer->y &&
           inner->x + inner->w <= outer->x + outer->w &&
           inner->y + inner->h <= outer->y + outer->h;
}

static bool window_opaque_core(const wm_window_t *w, rect_t *out) {
    if (!w || !w->visible || !w->surf || (w->flags & WF_MINIMIZED) ||
        w->anim != WM_ANIM_NONE || w->anim_pending_destroy)
        return false;
    if (w->flags & (WF_MAXIMIZED | WF_NO_DECOR)) {
        *out = w->frame;
        return out->w > 0 && out->h > 0;
    }
    int rad = WM_RADIUS;
    if (w->frame.h <= rad * 2 || w->frame.w <= 0) return false;
    out->x = w->frame.x;
    out->y = w->frame.y + rad;
    out->w = w->frame.w;
    out->h = w->frame.h - rad * 2;
    return true;
}

static bool is_occluded_by_higher(const wm_window_t *w, int idx, const wm_window_t *top) {
    if (!w || w->anim != WM_ANIM_NONE || w->anim_pending_destroy) return false;
    rect_t foot = w->frame;
    if (!(w->flags & WF_MAXIMIZED))
        rect_inset(&foot, -WM_SHADOW_PAD, -WM_SHADOW_PAD);

    rect_t oc;
    if (top && top != w && window_opaque_core(top, &oc) && rect_contains_rect(&oc, &foot))
        return true;
    for (int j = idx + 1; j < win_count; j++) {
        if (windows[j] == top) continue;
        if (window_opaque_core(windows[j], &oc) && rect_contains_rect(&oc, &foot))
            return true;
    }
    return false;
}

static void compose_one_window(wm_window_t *w, uint32_t now, bool occluded) {
    /* anim_pending_destroy is set when the close animation *starts*, so
     * only skip presenting once the animation has fully finished. */
    if (!w->visible || (w->flags & WF_MINIMIZED) ||
        (w->anim_pending_destroy && w->anim == WM_ANIM_NONE)) {
        /* Hidden this frame: repair whatever the last present left. */
        damage_last_visual(w);
        return;
    }

    bool win_changed = (w->dirty || !w->surf);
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
            return;
        }
        if (w->anim == WM_ANIM_MINIMIZE) {
            w->flags |= WF_MINIMIZED;
            w->anim = WM_ANIM_NONE;
            damage_last_visual(w);
            return;
        }
        w->anim = WM_ANIM_NONE;
        vis = w->frame;
        alpha = 255;
    }
    if (alpha < 8) {          /* nearly invisible: skip the blit */
        damage_last_visual(w);
        w->last_visual = vis;
        w->last_visual_valid = true;
        return;
    }

    bool vis_changed = !w->last_visual_valid ||
                       w->last_visual.x != vis.x ||
                       w->last_visual.y != vis.y ||
                       w->last_visual.w != vis.w ||
                       w->last_visual.h != vis.h;

    if (occluded) {
        w->last_visual = vis;
        w->last_visual_valid = true;
        return;
    }

    /* Repair the previous frame's pixels when the window moved. */
    if ((anim_involved || vis_changed) && w->last_visual_valid) {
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

    /* When nothing on this window changed, still paint it into `bb` for
     * strict painter's order, but suppress the redundant full-window damage
     * rect so clock ticks / dock hovers / unrelated drags only flush their
     * actual dirty regions to the LFB / VirtIO-GPU. */
    bool needs_damage = win_changed || vis_changed || anim_involved || alpha < 255;
    if (w->surf) {
        if (!needs_damage) fb_set_damage_suppress(true);
        surface_present_fx(w->surf, vis.x, vis.y, vis.w, vis.h,
                           alpha, present_radius(w, &vis));
        if (!needs_damage) fb_set_damage_suppress(false);
        if (needs_damage && !(w->flags & WF_MAXIMIZED))
            wm_window_damage(w);
    }
    w->last_visual = vis;
    w->last_visual_valid = true;
}

void wm_compose(void) {
    uint32_t now = timer_get_ms();
    /* Strict painter's order: unfocused windows (back->front), then focused. */
    wm_window_t *top = NULL;
    for (int i = 0; i < win_count; i++) {
        if (windows[i] == focus) {
            top = windows[i];
            break;
        }
    }
    for (int i = 0; i < win_count; i++) {
        if (windows[i] == top) continue;
        bool occluded = is_occluded_by_higher(windows[i], i, top);
        compose_one_window(windows[i], now, occluded);
    }
    if (top) compose_one_window(top, now, false);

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

/* Snap window to screen edge (drag-to-snap or Win+Arrow) */
void wm_snap_window(wm_window_t *w, int edge) {
    if (!w || (w->flags & WF_MINIMIZED)) return;
    if (edge == EDGE_N) {
        if (!(w->flags & WF_MAXIMIZED)) toggle_maximize(w);
        return;
    }
    if (w->flags & WF_MAXIMIZED) return;
    rect_t target = snap_target_rect(edge);
    if (rect_is_empty(&target)) return;
    /* Preserve original pre-snap rect if not already snapped. */
    rect_t prev_saved;
    if (!snap_save_take(w, &prev_saved))
        prev_saved = w->frame;
    snap_save_set(w, &prev_saved);
    w->restore = prev_saved;
    wm_window_damage(w);
    rect_t before;
    visual_now(w, timer_get_ms(), &before);
    w->frame = target;
    client_on_screen(w, &w->client);
    sync_surface(w);
    anim_begin(w, WM_ANIM_GEOMETRY, &before, &w->frame, 200, 255, 255);
    wm_invalidate(w);
    wm_window_damage(w);
    refresh_button_hover();
}

/* Toggle maximize state */
void wm_toggle_maximize(wm_window_t *w) {
    if (!w) return;
    toggle_maximize(w);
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

    /* Repair footprints of windows leaving the screen and cancel live drag/alt-tab. */
    for (int i = 0; i < win_count; i++) {
        if (windows[i]) {
            damage_last_visual(windows[i]);
            windows[i]->flags &= ~(WF_DRAGGING | WF_RESIZING);
            windows[i]->focused = false;
        }
    }
    drag_unmax_win = NULL;
    clear_snap_preview();
    wm_alt_tab_end();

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
        if (windows[i]) {
            windows[i]->focused = false;
            windows[i]->dirty = true;
            windows[i]->last_visual_valid = false;
        }
    }

    focus = NULL;
    for (int i = win_count - 1; i >= 0; i--) {
        if (windows[i]->visible && !(windows[i]->flags & WF_MINIMIZED)) {
            wm_focus(windows[i]);
            break;
        }
    }
    wm_invalidate_all();
    desktop_invalidate();
    fb_add_damage(0, 0, screen_w, screen_h);
}

int wm_current_desktop(void) {
    return current_desktop;
}

void wm_move_to_desktop(wm_window_t *w, int idx) {
    if (!w || idx < 0 || idx >= WM_MAX_DESKTOPS || idx == current_desktop) return;
    if (desktop_win_count[idx] >= WM_MAX_WINDOWS) return;

    damage_last_visual(w);
    wm_window_damage(w);
    int found = -1;
    for (int i = 0; i < win_count; i++) {
        if (windows[i] == w) {
            found = i;
            for (int j = i; j < win_count - 1; j++) {
                windows[j] = windows[j + 1];
            }
            win_count--;
            break;
        }
    }
    if (found < 0) return;

    if (focus == w) {
        w->focused = false;
        focus = (found > 0) ? windows[found - 1] : (win_count > 0 ? windows[win_count - 1] : NULL);
        if (focus) { focus->focused = true; focus->dirty = true; }
    }
    desktop_windows[idx][desktop_win_count[idx]++] = w;
    wm_invalidate_all();
    fb_add_damage(0, 0, screen_w, screen_h);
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
    rect_t work;
    compute_work_area(&work);
    const int gap = 8;
    if (count == 1) {
        wm_window_t *w = windows[vis[0]];
        w->flags &= ~WF_MAXIMIZED;
        w->frame.x = work.x + gap;
        w->frame.y = work.y + gap;
        w->frame.w = work.w - gap * 2;
        w->frame.h = work.h - gap * 2;
        client_on_screen(w, &w->client);
        sync_surface(w);
        wm_invalidate(w);
    } else if (count == 2) {
        wm_window_t *w1 = windows[vis[0]];
        wm_window_t *w2 = windows[vis[1]];
        int half_w = (work.w - gap * 3) / 2;
        w1->flags &= ~WF_MAXIMIZED;
        w2->flags &= ~WF_MAXIMIZED;
        w1->frame.x = work.x + gap;
        w1->frame.y = work.y + gap;
        w1->frame.w = half_w;
        w1->frame.h = work.h - gap * 2;
        w2->frame.x = work.x + gap * 2 + half_w;
        w2->frame.y = work.y + gap;
        w2->frame.w = work.w - gap * 3 - half_w;
        w2->frame.h = work.h - gap * 2;
        client_on_screen(w1, &w1->client);
        client_on_screen(w2, &w2->client);
        sync_surface(w1);
        sync_surface(w2);
        wm_invalidate(w1);
        wm_invalidate(w2);
    } else {
        int half_w = (work.w - gap * 3) / 2;
        int half_h = (work.h - gap * 3) / 2;
        for (int i = 0; i < count && i < 4; i++) {
            wm_window_t *w = windows[vis[i]];
            w->flags &= ~WF_MAXIMIZED;
            w->frame.x = (i % 2 == 0) ? (work.x + gap) : (work.x + gap * 2 + half_w);
            w->frame.y = (i < 2) ? (work.y + gap) : (work.y + gap * 2 + half_h);
            w->frame.w = (i % 2 == 0) ? half_w : (work.w - gap * 3 - half_w);
            w->frame.h = (i < 2) ? half_h : (work.h - gap * 3 - half_h);
            client_on_screen(w, &w->client);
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
