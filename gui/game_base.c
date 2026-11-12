#include "game.h"
#include "theme.h"
#include "text.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../kernel/heap.h"
#include "../fs/vfs.h"
#include "../fs/ramfs.h"
#include "desktop.h"
#include "widgets/widget.h"
#include "../drivers/speaker.h"

/* ---- fixed timestep ------------------------------------------------------ */

void game_clock_init(game_clock_t *c) {
    if (!c) return;
    c->last_ms = timer_get_ms();
    c->acc = 0;
}

int game_clock_steps(game_clock_t *c) {
    if (!c) return 0;
    uint32_t now = timer_get_ms();
    uint32_t dt = now - c->last_ms;
    c->last_ms = now;
    c->acc += dt;
    int steps = 0;
    while (c->acc >= GAME_STEP_MS) {
        c->acc -= GAME_STEP_MS;
        steps++;
        if (steps >= 3) { c->acc = 0; break; }   /* no fast-forward after stalls */
    }
    return steps;
}

/* ---- high scores --------------------------------------------------------- */

/* "<key>" -> "/nova/games/<key>.hi" with a ramfs fallback. */
static void hi_path(char *out, int cap, const char *key) {
    int n = 0;
    const char *a = "/nova/games/";
    while (a[n] && n < cap - 1) { out[n] = a[n]; n++; }
    for (int i = 0; key[i] && n < cap - 8; i++) out[n++] = key[i];
    const char *b = ".hi";
    for (int i = 0; b[i] && n < cap - 1; i++) out[n++] = b[i];
    out[n] = '\0';
}

static void hi_mkdirs(void) {
    vfs_node_t *root = vfs_resolve_path("/");
    if (!root) return;
    vfs_node_t *nova = root->finddir ? root->finddir(root, "nova") : NULL;
    vfs_node_t *dir = nova;
    if (!dir) return;
    vfs_node_t *games = dir->finddir ? dir->finddir(dir, "games") : NULL;
    if (!games && dir->mkdir) {
        if (dir->mkdir(dir, "games", 0) == 0)
            games = dir->finddir ? dir->finddir(dir, "games") : NULL;
    }
    (void)games;
}

int game_high_load(const char *key) {
    char path[80];
    hi_path(path, sizeof(path), key);
    vfs_node_t *f = vfs_resolve_path(path);
    if (!f || !f->read) return 0;
    char buf[24];
    int n = f->read(f, 0, sizeof(buf) - 1, buf);
    if (n <= 0) return 0;
    buf[n] = '\0';
    int v = 0;
    for (int i = 0; buf[i]; i++) {
        if (buf[i] < '0' || buf[i] > '9') break;
        v = v * 10 + (buf[i] - '0');
    }
    return v;
}

void game_high_save(const char *key, int best) {
    if (best < 0) best = 0;
    char path[80];
    hi_path(path, sizeof(path), key);
    vfs_node_t *root = vfs_resolve_path("/nova");
    if (!root) root = vfs_resolve_path("/");
    if (!root) return;
    hi_mkdirs();
    vfs_node_t *games = vfs_resolve_path("/nova/games");
    vfs_node_t *dir = games ? games : root;
    vfs_node_t *f = dir->finddir ? dir->finddir(dir, path + 12) : NULL;
    if (!f) {
        if (dir->create && dir->create(dir, path + 12, 0) == 0 && dir->finddir)
            f = dir->finddir(dir, path + 12);
        else if (!dir->create)
            f = ramfs_create_file(dir, path + 12);
    }
    if (!f || !f->write) return;
    char buf[24];
    int n = 0;
    if (best == 0) buf[n++] = '0';
    char tmp[12];
    int t = 0;
    while (best > 0 && t < 11) { tmp[t++] = (char)('0' + best % 10); best /= 10; }
    for (int i = t - 1; i >= 0; i--) buf[n++] = tmp[i];
    buf[n++] = '\n';
    vfs_write(f, 0, (uint32_t)n, (const uint8_t *)buf);
}

/* ---- menu bar ------------------------------------------------------------ */

static game_t *g_self;   /* menu callbacks are parameterless */

static void gm_new(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    game_t *g = g_self;
    if (!g) return;
    g->score = 0;
    g->paused = false;
    g->over = false;
    if (g->tick) { /* reset happens in the game's own event for Space */ }
    wm_invalidate(g->win);
}

static void gm_pause(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    game_t *g = g_self;
    if (!g) return;
    g->paused = !g->paused;
    wm_invalidate(g->win);
}

static void gm_scores(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    game_t *g = g_self;
    if (g) kprintf("[GAME] %s high score: %d\n", g->name, g->best);
}

static void gm_quit(wg_widget_t *w, void *user) {
    (void)w; (void)user;
    game_t *g = g_self;
    if (g) game_request_quit(g);
}

static wg_menubar_t g_menu_bar;
static wg_menu_t    g_menu_game;
static wg_menu_t    g_menu_help;

bool game_menu_build(game_t *g) {
    if (!g || !g->win) return false;
    g_self = g;

    wg_menubar_init(&g_menu_bar, rect_make(0, 0, g->win->client.w, WM_MENUBAR_H));

    memset(&g_menu_game, 0, sizeof(g_menu_game));
    g_menu_game.title = "Game";
    g_menu_game.items[0].label = "New Game";
    g_menu_game.items[0].shortcut = "F2";
    g_menu_game.items[0].on_click = gm_new;
    g_menu_game.items[1].label = "Pause";
    g_menu_game.items[1].shortcut = "P";
    g_menu_game.items[1].on_click = gm_pause;
    g_menu_game.items[2].separator = true;
    g_menu_game.items[3].label = "High Scores";
    g_menu_game.items[3].on_click = gm_scores;
    g_menu_game.items[4].separator = true;
    g_menu_game.items[5].label = "Quit";
    g_menu_game.items[5].shortcut = "Esc";
    g_menu_game.items[5].on_click = gm_quit;
    g_menu_game.item_count = 6;

    memset(&g_menu_help, 0, sizeof(g_menu_help));
    g_menu_help.title = "Help";
    g_menu_help.items[0].label = "Controls";
    g_menu_help.items[0].on_click = gm_scores;   /* logs to serial */
    g_menu_help.item_count = 1;

    wg_menubar_add(&g_menu_bar, "Game", &g_menu_game);
    wg_menubar_add(&g_menu_bar, "Help", &g_menu_help);
    desktop_set_menu_bar(g->win, &g_menu_bar);
    return true;
}

/* ---- common window hooks ------------------------------------------------- */

void game_common_event_forward(wm_window_t *w, const gui_event_t *e);

static void game_paint_thunk(wm_window_t *w, surface_t *s, const rect_t *client) {
    game_t *g = (game_t *)w->user;
    if (!g) return;
    if (g->paint) g->paint(g, s, client);
    game_draw_status(g, s, client);
}

static bool game_event_thunk(wm_window_t *w, const gui_event_t *e) {
    game_t *g = (game_t *)w->user;
    if (!g) return false;

    /* Global keys first: P pauses, Esc quits, Space/Enter restart when over. */
    if (e->type == EV_KEY_DOWN) {
        if (e->ascii == 'p' || e->ascii == 'P') {
            g->paused = !g->paused;
            wm_invalidate(w);
            return true;
        }
        if (e->keycode == GUIKEY_ESCAPE) {
            game_request_quit(g);
            return true;
        }
        if (g->over && (e->ascii == ' ' || e->ascii == '\r')) {
            g->score = 0;
            g->over = false;
            g->paused = false;
            wm_invalidate(w);
            return true;
        }
    }
    if (g->event && g->event(g, e)) return true;
    return false;
}

static void game_close_thunk(wm_window_t *w) {
    game_t *g = (game_t *)w->user;
    if (!g) return;
    if (g->on_close) g->on_close(g);
    if (g->state) { kfree(g->state); g->state = NULL; }
    kfree(g);
    w->user = NULL;
}

/* Games call this from their opener once the state is ready. */
void game_bind(game_t *g, wm_window_t *w) {
    if (!g || !w) return;
    g->win = w;
    g->best = game_high_load(g->key);
    w->user = g;
    w->paint = game_paint_thunk;
    w->event = game_event_thunk;
    w->on_close = game_close_thunk;
    game_menu_build(g);
}

void game_request_quit(game_t *g) {
    if (!g || !g->win) return;
    g->quit = true;
    wm_destroy(g->win);
}

/* One frame of simulation + repaint for a live window. */
void game_tick(game_t *g) {
    if (!g || !g->win) return;
    if (!g->paused && !g->quit && g->tick) g->tick(g);
    wm_invalidate(g->win);
}

void game_new_score(game_t *g, int s) {
    if (!g) return;
    g->score = s;
    if (s > g->best) {
        g->best = s;
        game_high_save(g->key, s);
        kprintf("[GAME] %s new high score: %d\n", g->name, s);
    }
}

/* ---- status strip -------------------------------------------------------- */

void game_draw_status(game_t *g, surface_t *s, const rect_t *c) {
    if (!g) return;
    rect_t bar = { c->x, c->y + c->h - 28, c->w, 28 };
    surface_fill_rect(s, &bar, TH_SURFACE);
    surface_fill_rect(s, &(rect_t){ c->x, c->y + c->h - 29, c->w, 1 }, TH_BORDER);

    char line[96];
    int n = 0;
    const char *pre = g->name;
    for (int i = 0; pre[i] && n < 80; i++) line[n++] = pre[i];
    const char *sc = "  Score: ";
    for (int i = 0; sc[i]; i++) line[n++] = sc[i];
    int sc2 = g->score;
    char t[12];
    int tn = 0;
    if (sc2 == 0) t[tn++] = '0';
    while (sc2 > 0 && tn < 11) { t[tn++] = (char)('0' + sc2 % 10); sc2 /= 10; }
    for (int i = tn - 1; i >= 0; i--) line[n++] = t[i];
    const char *bs = "  Best: ";
    for (int i = 0; bs[i]; i++) line[n++] = bs[i];
    int b2 = g->best;
    tn = 0;
    if (b2 == 0) t[tn++] = '0';
    while (b2 > 0 && tn < 11) { t[tn++] = (char)('0' + b2 % 10); b2 /= 10; }
    for (int i = tn - 1; i >= 0; i--) line[n++] = t[i];
    if (g->paused) { const char *p = "  PAUSED"; for (int i = 0; p[i]; i++) line[n++] = p[i]; }
    if (g->over)   { const char *p = "  GAME OVER (Space)"; for (int i = 0; p[i]; i++) line[n++] = p[i]; }
    line[n] = '\0';
    text_draw(s, font_ui(), c->x + 10, c->y + c->h - 22, line, TH_TEXT_SECONDARY);
}

/* ---- sound --------------------------------------------------------------- */

void game_sound_eat(void) { speaker_play_click(); }
void game_sound_hit(void) { speaker_beep_async(220, 40); }
void game_sound_die(void) { speaker_beep_async(110, 250); }
void game_sound_win(void) { speaker_play_chime(); }
