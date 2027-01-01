#include "game.h"
#include "games.h"
#include "theme.h"
#include "text.h"
#include "util.h"
#include "desktop.h"
#include "../kernel/heap.h"
#include "../lib/string.h"

/* =========================================================================
 * Snake
 *
 * A grid snake on a fixed 16x16 board. Arrows or WASD steer (a queued turn may
 * never reverse the snake by 180 degrees), food grows it by one segment and
 * shortens the step interval, and a wall or self hit ends the run. Score is
 * the length minus the three starting segments; a full board is a perfect run.
 *
 * The board is laid out fresh on every paint from the live client rect, so
 * resizing keeps the fixed grid and re-centres it. The framework draws the
 * 24px menu strip at the top and the 28px score strip at the bottom, so both
 * bands are reserved here and never drawn over.
 * ====================================================================== */

#define SNK_GRID     16
#define SNK_LEN0      3
#define SNK_MAXLEN   (SNK_GRID * SNK_GRID)

#define SNK_EDGE     16
#define SNK_TOP      (WM_MENUBAR_H + 34)
#define SNK_CELL_MIN  6
#define SNK_CELL_MAX 22

#define SNK_STEP_START 130   /* ms per cell at the start of a run */
#define SNK_STEP_MIN    55   /* pace once the snake is long       */
#define SNK_STEP_UP      4   /* ms shaved off per food            */

/* HID usage ids from drivers/keyboard.h. gui/input.h transposes GUIKEY_LEFT
 * and GUIKEY_RIGHT, so the cursor keys are spelled out to keep steering
 * correct: left=0x50, right=0x4F, down=0x51, up=0x52. */
#define SNK_KEY_LEFT   0x0050
#define SNK_KEY_RIGHT  0x004F
#define SNK_KEY_DOWN   0x0051
#define SNK_KEY_UP     0x0052

typedef struct {
    game_clock_t clk;
    int    cell[SNK_MAXLEN][2];   /* head at 0, tail last                */
    int    len;
    int    dir_x, dir_y;          /* committed heading                   */
    int    pend_x, pend_y;        /* queued turn, applied on the next step */
    bool   pend;
    int    food_x, food_y;        /* -1 when the board is full           */
    int    acc;                   /* ms towards the next step            */
    int    step_ms;
    int    cellpx;                /* pixel size of one grid cell         */
    rect_t board;                 /* client-local playfield              */
    uint32_t rng;
    bool   dead;                  /* state stale: reset on the next tick */
} snake_t;

/* ---- helpers ------------------------------------------------------------- */

/* surface_fill_rect() does not clip (blit_fill writes the rect as given), so
 * every rect handed to it goes through here first: a small window must not
 * paint past its own surface. */
static rect_t snk_clip(const rect_t *c, int x, int y, int w, int h) {
    rect_t r = rect_make(c->x + x, c->y + y, w, h);
    if (r.x < c->x) { r.w -= c->x - r.x; r.x = c->x; }
    if (r.y < c->y) { r.h -= c->y - r.y; r.y = c->y; }
    if (r.x + r.w > c->x + c->w) r.w = c->x + c->w - r.x;
    if (r.y + r.h > c->y + c->h) r.h = c->y + c->h - r.y;
    if (r.w < 0) r.w = 0;
    if (r.h < 0) r.h = 0;
    return r;
}

static uint32_t snk_rand(snake_t *s) {
    s->rng ^= s->rng << 13;
    s->rng ^= s->rng >> 17;
    s->rng ^= s->rng << 5;
    return s->rng;
}

/* Fixed 16x16 grid scaled to the space the client offers, centred between the
 * menu strip and the score strip (the bottom 28px never holds game art). */
static void snk_layout(snake_t *s, const rect_t *c) {
    int fit_w = (c->w - SNK_EDGE * 2) / SNK_GRID;
    int fit_h = (c->h - SNK_TOP - 28) / SNK_GRID;
    if (fit_w < 1) fit_w = 1;
    if (fit_h < 1) fit_h = 1;

    int cell = SNK_CELL_MAX;
    if (cell > fit_w) cell = fit_w;
    if (cell > fit_h) cell = fit_h;
    if (cell < SNK_CELL_MIN && fit_w >= SNK_CELL_MIN && fit_h >= SNK_CELL_MIN) {
        cell = SNK_CELL_MIN;
    }
    if (cell < 2) cell = 2;

    s->cellpx = cell;
    s->board.w = SNK_GRID * cell;
    s->board.h = SNK_GRID * cell;
    s->board.x = (c->w - s->board.w) / 2;
    s->board.y = SNK_TOP + (fit_h * SNK_GRID - s->board.h) / 2;
    if (s->board.x < 0) s->board.x = 0;
    if (s->board.y < SNK_TOP) s->board.y = SNK_TOP;
}

static void snk_place_food(snake_t *s) {
    int free_cells = SNK_GRID * SNK_GRID - s->len;
    if (free_cells <= 0) { s->food_x = -1; s->food_y = -1; return; }

    int skip = (int)(snk_rand(s) % (uint32_t)free_cells);
    for (int y = 0; y < SNK_GRID; y++) {
        for (int x = 0; x < SNK_GRID; x++) {
            bool hit = false;
            for (int i = 0; i < s->len; i++) {
                if (s->cell[i][0] == x && s->cell[i][1] == y) { hit = true; break; }
            }
            if (hit) continue;
            if (skip == 0) { s->food_x = x; s->food_y = y; return; }
            skip--;
        }
    }
    s->food_x = -1;   /* unreachable: free_cells counted the hole */
    s->food_y = -1;
}

static bool snk_occupied(const snake_t *s, int x, int y, int upto) {
    for (int i = 0; i < upto; i++) {
        if (s->cell[i][0] == x && s->cell[i][1] == y) return true;
    }
    return false;
}

/* ---- game logic ---------------------------------------------------------- */

static void snk_score(game_t *g, int value) {
    if (value == g->score) return;
    g->score = value;
    if (value > g->best) game_new_score(g, value);
}

static void snk_end(game_t *g, snake_t *s, bool win) {
    g->over = true;
    s->dead = true;
    if (win) game_sound_win(); else game_sound_die();
}

static void snk_step(game_t *g, snake_t *s) {
    if (s->pend) {
        if (!(s->pend_x == -s->dir_x && s->pend_y == -s->dir_y)) {
            s->dir_x = s->pend_x;
            s->dir_y = s->pend_y;
        }
        s->pend = false;
    }

    int hx = s->cell[0][0] + s->dir_x;
    int hy = s->cell[0][1] + s->dir_y;
    if (hx < 0 || hy < 0 || hx >= SNK_GRID || hy >= SNK_GRID) {
        snk_end(g, s, false);
        return;
    }

    bool grow = (hx == s->food_x && hy == s->food_y);
    int body = grow ? s->len : s->len - 1;
    if (snk_occupied(s, hx, hy, body)) {
        snk_end(g, s, false);
        return;
    }

    for (int i = s->len - 1; i > 0; i--) {
        s->cell[i][0] = s->cell[i - 1][0];
        s->cell[i][1] = s->cell[i - 1][1];
    }
    s->cell[0][0] = hx;
    s->cell[0][1] = hy;

    if (grow) {
        if (s->len < SNK_MAXLEN) s->len++;
        snk_score(g, s->len - SNK_LEN0);
        s->step_ms -= SNK_STEP_UP;
        if (s->step_ms < SNK_STEP_MIN) s->step_ms = SNK_STEP_MIN;
        game_sound_eat();
        snk_place_food(s);
        if (s->len >= SNK_MAXLEN) snk_end(g, s, true);
    }
}

static void snk_reset(game_t *g, snake_t *s) {
    s->len = SNK_LEN0;
    int cy = SNK_GRID / 2;
    for (int i = 0; i < SNK_LEN0; i++) {
        s->cell[i][0] = SNK_GRID / 2 - i;
        s->cell[i][1] = cy;
    }
    s->dir_x = 1;
    s->dir_y = 0;
    s->pend = false;
    s->pend_x = 1;
    s->pend_y = 0;
    s->acc = 0;
    s->step_ms = SNK_STEP_START;
    s->dead = false;
    s->rng ^= timer_get_ms() * 2654435761u + 0x9E3779B9u;
    if (s->rng == 0) s->rng = 0x2545F491u;
    snk_place_food(s);
    if (g) {
        g->score = 0;
        g->over = false;
        g->paused = false;
    }
}

static void snake_tick(game_t *g) {
    snake_t *s = (snake_t *)g->state;
    if (!s) return;

    /* Space/Enter (and the Game > New menu) clear g->over without touching our
     * state, so a stale `dead` run is rebuilt here. */
    if (!g->over && s->dead) snk_reset(g, s);
    if (g->over) return;

    int steps = game_clock_steps(&s->clk);
    for (int i = 0; i < steps && !g->over; i++) {
        s->acc += GAME_STEP_MS;
        int guard = 0;
        while (s->acc >= s->step_ms && guard++ < 4) {
            s->acc -= s->step_ms;
            snk_step(g, s);
        }
    }
}

static bool snake_event(game_t *g, const gui_event_t *e) {
    snake_t *s = (snake_t *)g->state;
    if (!s || e->type != EV_KEY_DOWN || g->over) return false;

    int dx = 0, dy = 0;
    char a = e->ascii;
    if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
    if (e->keycode == SNK_KEY_LEFT || a == 'a') dx = -1;
    else if (e->keycode == SNK_KEY_RIGHT || a == 'd') dx = 1;
    else if (e->keycode == SNK_KEY_UP || a == 'w') dy = -1;
    else if (e->keycode == SNK_KEY_DOWN || a == 's') dy = 1;
    else return false;

    /* A turn is only queued: it is validated against the live heading on the
     * next step, so two fast presses cannot fold the snake back on itself. */
    s->pend_x = dx;
    s->pend_y = dy;
    s->pend = true;
    return true;
}

static void snake_paint(game_t *g, surface_t *s, const rect_t *c) {
    snake_t *st = (snake_t *)g->state;
    if (!st) return;
    snk_layout(st, c);

    rect_t all = snk_clip(c, 0, 0, c->w, c->h);
    surface_fill_rect(s, &all, TH_SURFACE);

    int hx0 = c->x + SNK_EDGE;
    int head_y = c->y + WM_MENUBAR_H + 6;
    text_draw(s, font_bold(), hx0, head_y, "Snake", TH_TEXT_PRIMARY);
    const char *hint = "Arrows / WASD steer  -  P pause  -  Esc quit";
    text_draw(s, font_ui(), hx0 + text_width(font_bold(), "Snake") + 14,
              head_y + 4, hint, TH_TEXT_MUTED);

    char label[24];
    ui_strcpy(label, sizeof(label), "Length ");
    ui_cat_num(label, sizeof(label), (uint64_t)st->len, "");
    int lw = text_width(font_ui(), label);
    int lx = c->x + c->w - SNK_EDGE - lw;
    if (lx < hx0) lx = hx0;
    text_draw(s, font_ui(), lx, head_y + 4, label, TH_TEXT_SECONDARY);

    /* Playfield */
    rect_t panel = snk_clip(c, st->board.x, st->board.y, st->board.w, st->board.h);
    if (rect_is_empty(&panel)) return;
    surface_rounded_fill(s, &panel, 8, TH_BG_LOW);
    surface_rounded_outline(s, &panel, 8, TH_BORDER, 1);

    int cell = st->cellpx;
    int bx = c->x + st->board.x;
    int by = c->y + st->board.y;

    /* Faint checkerboard so the grid reads at a glance. */
    for (int gy = 0; gy < SNK_GRID; gy++) {
        for (int gx = 0; gx < SNK_GRID; gx++) {
            if (((gx + gy) & 1) == 0) continue;
            rect_t sq = snk_clip(c, st->board.x + gx * cell, st->board.y + gy * cell,
                                 cell, cell);
            if (!rect_is_empty(&sq)) surface_fill_rect(s, &sq, TH_SURFACE_ALT);
        }
    }

    /* Food */
    if (st->food_x >= 0) {
        int r = cell / 2;
        if (r < 2) r = 2;
        if (r * 2 > cell) r = cell / 2;
        rect_t food = snk_clip(c, st->board.x + st->food_x * cell + (cell - r * 2) / 2,
                               st->board.y + st->food_y * cell + (cell - r * 2) / 2,
                               r * 2, r * 2);
        if (!rect_is_empty(&food)) {
            surface_rounded_fill(s, &food, r, TH_BTN_CLOSE);
            int hr = r / 2;
            if (hr < 1) hr = 1;
            rect_t hl = snk_clip(c, st->board.x + st->food_x * cell + (cell - r * 2) / 2 + hr,
                                 st->board.y + st->food_y * cell + (cell - r * 2) / 2 + hr,
                                 hr, hr);
            if (!rect_is_empty(&hl)) surface_rounded_fill(s, &hl, hr, RGB(0xFF, 0xFF, 0xFF));
        }
    }

    /* Snake: head in the hover accent, body in the accent. */
    int rad = cell / 4;
    if (rad < 1) rad = 1;
    if (rad > 5) rad = 5;
    for (int i = st->len - 1; i >= 0; i--) {
        rect_t seg = snk_clip(c, st->board.x + st->cell[i][0] * cell + 1,
                              st->board.y + st->cell[i][1] * cell + 1,
                              cell - 2, cell - 2);
        if (rect_is_empty(&seg)) continue;
        surface_rounded_fill(s, &seg, rad, i == 0 ? TH_BTN_HOVER : TH_ACCENT_PRIMARY);
    }

    if (cell >= 12) {
        int pcx = st->cell[0][0] * cell + cell / 2;
        int pcy = st->cell[0][1] * cell + cell / 2;
        int fx = st->dir_x, fy = st->dir_y;
        int px = -fy, py = fx;
        int er = cell / 6;
        if (er < 1) er = 1;
        int off = cell / 3;
        for (int k = 0; k < 2; k++) {
            int side = (k == 0) ? -1 : 1;
            int ex = pcx + fx * off + px * side * off / 2;
            int ey = pcy + fy * off + py * side * off / 2;
            rect_t eye = snk_clip(c, st->board.x + ex - er, st->board.y + ey - er,
                                  er * 2, er * 2);
            if (!rect_is_empty(&eye)) surface_rounded_fill(s, &eye, er, RGB(0xFF, 0xFF, 0xFF));
            int pr = er / 2;
            if (pr < 1) pr = 1;
            rect_t pupil = snk_clip(c, st->board.x + ex - pr + fx, st->board.y + ey - pr + fy,
                                    pr * 2, pr * 2);
            if (!rect_is_empty(&pupil)) surface_rounded_fill(s, &pupil, pr, RGB(0x10, 0x14, 0x1C));
        }
    }

    if (g->over) {
        const char *msg = (st->len >= SNK_MAXLEN) ? "Perfect run!  Space" : "Game Over  -  Space";
        int tw = text_width(font_bold(), msg);
        int pw = tw + 32;
        int px = bx + (st->board.w - pw) / 2;
        int py = by + st->board.h / 2 - 16;
        if (px < c->x + 4) px = c->x + 4;
        if (px + pw > c->x + c->w - 4) px = c->x + c->w - 4 - pw;
        rect_t pill = snk_clip(c, px - c->x, py - c->y, pw, 32);
        if (!rect_is_empty(&pill)) {
            surface_rounded_fill(s, &pill, 12, TH_SURFACE);
            surface_rounded_outline(s, &pill, 12, TH_BORDER, 1);
            text_draw(s, font_bold(), pill.x + 16, pill.y + 8, msg, TH_TEXT_PRIMARY);
        }
    }
}

wm_window_t *game_open_snake(void) {
    wm_window_t *w = wm_create("Snake", 200, 40, 380, 450);
    if (!w) return NULL;

    game_t *g = (game_t *)kzalloc(sizeof(game_t));
    snake_t *st = (snake_t *)kzalloc(sizeof(snake_t));
    if (!g || !st) {
        if (g) kfree(g);
        if (st) kfree(st);
        return NULL;
    }

    st->rng = timer_get_ms() | 1u;
    st->food_x = -1;
    st->food_y = -1;
    snk_reset(NULL, st);

    g->name = "Snake";
    g->key = "snake";
    g->score = 0;
    g->paint = snake_paint;
    g->event = snake_event;
    g->tick = snake_tick;
    g->state = st;
    game_clock_init(&st->clk);
    game_bind(g, w);
    return w;
}
