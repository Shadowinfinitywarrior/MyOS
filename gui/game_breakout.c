#include "game.h"
#include "games.h"
#include "theme.h"
#include "text.h"
#include "../kernel/heap.h"
#include "../kernel/timer.h"
#include "../drivers/keyboard.h"

/* Breakout — paddle, ball and rows of bricks. Three lives; clear every level
 * to advance (the ball gets faster). Score counts bricks broken. */

#define BRK_BALL        10
#define BRK_BR          5       /* ball radius                        */
#define BRK_MARGIN      8       /* court inset inside the client      */
#define BRK_PAD_H       12
#define BRK_PAD_SPEED   6       /* paddle px/step                     */
#define BRK_SPEED0      4       /* ball px/step on level 1            */
#define BRK_SPEED_MAX   9
#define BRK_MAX_COLS    12
#define BRK_MAX_ROWS     8
#define BRK_MAX_BRICKS  (BRK_MAX_COLS * BRK_MAX_ROWS)
#define BRK_LIVES       3
#define BRK_FLASH       100     /* steps of "LEVEL CLEAR" text        */

/* Bounce geometry: cos/sin * 10 for 60, 45, 30, 0, 30, 45, 60 degrees. */
static const int8_t ang_cos10[7] = { 5, 7, 9, 10, 9, 7, 5 };
static const int8_t ang_sin10[7] = { 9, 7, 5,  0, 5, 7, 9 };

/* Brick colour per row, cycling through theme tokens. */
static color_t brk_row_color(int row) {
    switch (row & 7) {
        case 0:  return TH_ACCENT_PRIMARY;
        case 1:  return TH_TERM_OK;
        case 2:  return TH_TERM_WARN;
        case 3:  return TH_TERM_ERR;
        case 4:  return TH_BTN_MIN;
        case 5:  return TH_BTN_CLOSE;
        case 6:  return TH_TEXT_MUTED;
        default: return TH_SELECTION;
    }
}

typedef struct {
    int x, y, w, h;
    bool alive;
} brk_brick_t;

typedef struct {
    game_clock_t clk;
    brk_brick_t bricks[BRK_MAX_BRICKS];
    int  cols, rows, left;       /* grid size and bricks remaining      */
    int  cw, ch;                 /* court size (client minus margins)  */
    int  pw, ph, px, py;         /* paddle: size, center x, top y      */
    int  bx, by, vx, vy;         /* ball center + velocity px/step     */
    int  speed;                  /* ball speed px/step                  */
    int  level, lives;
    bool launched;               /* ball left the paddle?              */
    bool reset_pending;
    bool live;                   /* a brick broke: Game > New resets   */
    int  flash;                  /* level-clear banner countdown       */
    unsigned rng;
} brk_t;

/* ---- helpers ------------------------------------------------------------- */

static int iclamp(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int iabs(int v) { return v < 0 ? -v : v; }

/* Playfield size in client-local coordinates (status strip excluded). */
static void field_size(const game_t *g, int *fw, int *fh) {
    if (!g || !g->win) { *fw = 0; *fh = 0; return; }
    *fw = g->win->frame.w - WM_BORDER_W * 2;
    *fh = g->win->frame.h - WM_BORDER_W * 2 - WM_TITLEBAR_H - 28;
}

static unsigned brk_rand(brk_t *st) {
    st->rng = st->rng * 1103515245u + 12345u;
    return st->rng;
}

/* ---- level setup --------------------------------------------------------- */

static void brk_build_level(brk_t *st) {
    int cw = st->cw;
    int cols = (cw - 20) / 44;
    cols = iclamp(cols, 4, BRK_MAX_COLS);
    int rows = 4 + st->level;
    rows = iclamp(rows, 4, BRK_MAX_ROWS);
    int bw = (cw - 20 - (cols - 1) * 6) / cols;
    if (bw < 8) bw = 8;
    st->cols = cols;
    st->rows = rows;
    st->left = cols * rows;
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            brk_brick_t *b = &st->bricks[r * cols + c];
            b->x = 10 + c * (bw + 6);
            b->y = 34 + r * 24;
            b->w = bw;
            b->h = 18;
            b->alive = true;
        }
    }
    st->speed = 4 + st->level;
    if (st->speed > BRK_SPEED_MAX) st->speed = BRK_SPEED_MAX;
    st->launched = false;
    st->vx = st->vy = 0;
    st->bx = st->px;
    st->by = st->py - BRK_BR - 2;
    st->flash = 0;
}

static void brk_reset(game_t *g, bool fresh) {
    brk_t *st = (brk_t *)g->state;
    if (!st) return;
    int fw, fh;
    field_size(g, &fw, &fh);
    int cw = fw - BRK_MARGIN * 2;
    int ch = fh - BRK_MARGIN * 2;
    if (cw < 60) cw = 60;
    if (ch < 180) ch = 180;
    st->cw = cw;
    st->ch = ch;
    st->ph = BRK_PAD_H;
    st->pw = iclamp(cw / 5, 70, 120);
    if (st->pw > cw - 4) st->pw = cw - 4;
    if (st->pw < 20) st->pw = 20;
    st->px = cw / 2;
    st->py = ch - 30;
    st->level = 1;
    st->lives = BRK_LIVES;
    st->live = false;
    st->flash = 0;
    if (fresh) {
        st->rng = (unsigned)timer_get_ticks();
        if (st->rng == 0) st->rng = 0x12345u;
    }
    g->score = 0;
    brk_build_level(st);
    game_clock_init(&st->clk);
}

/* ---- simulation ---------------------------------------------------------- */

static void brk_launch(brk_t *st) {
    st->launched = true;
    int dir = (brk_rand(st) & 1u) ? 1 : -1;
    st->vx = dir * (ang_cos10[2] * st->speed / 10);
    if (st->vx == 0) st->vx = dir;
    st->vy = -(ang_sin10[2] * st->speed / 10);
    if (st->vy == 0) st->vy = -st->speed;
    if (st->vy > -2) st->vy = -2;
}

/* Bounce off the paddle: the angle follows where the ball landed. */
static void brk_paddle_bounce(brk_t *st) {
    int hh = st->pw / 2;
    if (hh < 1) hh = 1;
    int idx = 3 + (st->bx - st->px) * 3 / hh;
    idx = iclamp(idx, 0, 6);
    int nvx = ang_cos10[idx] * st->speed / 10;
    if (nvx < 2) nvx = 2;
    int nvy = ang_sin10[idx] * st->speed / 10;
    if (nvy < 2) nvy = 2;
    int dir;
    if (idx == 3) dir = (st->vx >= 0) ? 1 : -1;
    else dir = (idx < 3) ? -1 : 1;
    st->vx = dir * nvx;
    st->vy = -nvy;
    st->by = st->py - BRK_BR - 1;
    game_sound_hit();
}

static void brk_miss(game_t *g) {
    brk_t *st = (brk_t *)g->state;
    st->lives--;
    game_sound_die();
    if (st->lives <= 0) {
        g->over = true;
        st->reset_pending = true;
    }
    if (g->score > g->best) game_new_score(g, g->score);
    /* Park the ball back on the paddle either way. */
    st->launched = false;
    st->vx = st->vy = 0;
    st->bx = st->px;
    st->by = st->py - BRK_BR - 2;
}

static void brk_level_clear(game_t *g) {
    brk_t *st = (brk_t *)g->state;
    st->level++;
    game_sound_win();
    if (g->score > g->best) game_new_score(g, g->score);
    brk_build_level(st);
    st->flash = BRK_FLASH;
}

static void brk_step(game_t *g) {
    brk_t *st = (brk_t *)g->state;
    int cw = st->cw;
    int ch = st->ch;
    if (cw < 60 || ch < 180) return;          /* window too small: freeze */

    /* Paddle: arrows or A/D, only while the window has focus. */
    if (g->win->focused) {
        int mv = 0;
        if (keyboard_is_key_pressed(KEY_LEFT) || keyboard_is_key_pressed(KEY_A))
            mv -= BRK_PAD_SPEED;
        if (keyboard_is_key_pressed(KEY_RIGHT) || keyboard_is_key_pressed(KEY_D))
            mv += BRK_PAD_SPEED;
        st->px += mv;
    }
    st->px = iclamp(st->px, st->pw / 2, cw - st->pw / 2);

    if (st->flash > 0) st->flash--;

    if (!st->launched) {
        st->bx = st->px;
        st->by = st->py - BRK_BR - 2;
        return;
    }

    st->bx += st->vx;
    st->by += st->vy;

    /* Walls */
    if (st->bx < BRK_BR) { st->bx = BRK_BR; st->vx = -st->vx; }
    if (st->bx > cw - BRK_BR) { st->bx = cw - BRK_BR; st->vx = -st->vx; }
    if (st->by < BRK_BR) { st->by = BRK_BR; st->vy = -st->vy; }

    /* Paddle */
    if (st->vy > 0 && st->by + BRK_BR >= st->py &&
        st->by - BRK_BR <= st->py + st->ph &&
        st->bx + BRK_BR >= st->px - st->pw / 2 &&
        st->bx - BRK_BR <= st->px + st->pw / 2) {
        brk_paddle_bounce(st);
    }

    /* Bricks: at most one per step keeps the resolution stable. */
    for (int i = 0; i < st->cols * st->rows && i < BRK_MAX_BRICKS; i++) {
        brk_brick_t *b = &st->bricks[i];
        if (!b->alive) continue;
        if (st->bx + BRK_BR < b->x || st->bx - BRK_BR > b->x + b->w ||
            st->by + BRK_BR < b->y || st->by - BRK_BR > b->y + b->h)
            continue;
        b->alive = false;
        st->left--;
        st->live = true;
        {
            int dx = st->bx - (b->x + b->w / 2);
            int dy = st->by - (b->y + b->h / 2);
            int ox = (BRK_BR + b->w / 2) - iabs(dx);
            int oy = (BRK_BR + b->h / 2) - iabs(dy);
            if (ox < oy) {
                st->vx = -st->vx;
                st->bx = (dx > 0) ? (b->x + b->w + BRK_BR) : (b->x - BRK_BR);
            } else {
                st->vy = -st->vy;
                st->by = (dy > 0) ? (b->y + b->h + BRK_BR) : (b->y - BRK_BR);
            }
        }
        g->score++;
        game_sound_hit();
        if (st->left <= 0) {
            brk_level_clear(g);
            return;
        }
        break;
    }

    /* Out the bottom */
    if (st->by - BRK_BR > ch) { brk_miss(g); return; }
}

static void brk_tick(game_t *g) {
    brk_t *st = (brk_t *)g->state;
    if (!st || !g->win) return;
    if (g->over) { st->reset_pending = true; return; }
    if (st->reset_pending) {
        st->reset_pending = false;
        brk_reset(g, false);
        return;
    }
    if (st->live && g->score == 0) { brk_reset(g, false); return; }  /* Game > New */
    int steps = game_clock_steps(&st->clk);
    for (int i = 0; i < steps; i++) {
        brk_step(g);
        if (g->over) break;
    }
}

/* ---- input --------------------------------------------------------------- */

static bool brk_event(game_t *g, const gui_event_t *e) {
    brk_t *st = (brk_t *)g->state;
    if (!st || !g->win) return false;
    if (e->type == EV_KEY_DOWN && (e->ascii == ' ' || e->keycode == GUIKEY_SPACE)) {
        if (!g->over && !g->paused && !st->launched) {
            brk_launch(st);
            return true;
        }
    }
    if (e->type == EV_MOUSE_MOVE || e->type == EV_MOUSE_DOWN) {
        rect_t cs;
        wm_client_screen_rect(g->win, &cs);
        int mx = e->x - cs.x - BRK_MARGIN;     /* client-local -> court */
        int cw = st->cw > 0 ? st->cw : (cs.w - BRK_MARGIN * 2);
        st->px = iclamp(mx, st->pw / 2, cw - st->pw / 2);
        if (e->type == EV_MOUSE_DOWN && !g->over && !g->paused && !st->launched &&
            e->x >= cs.x && e->x < cs.x + cs.w &&
            e->y >= cs.y && e->y < cs.y + cs.h - 28) {
            brk_launch(st);
            return true;
        }
        return true;
    }
    return false;
}

/* ---- rendering ----------------------------------------------------------- */

static void brk_paint(game_t *g, surface_t *s, const rect_t *c) {
    brk_t *st = (brk_t *)g->state;
    if (!st) return;

    int play_h = c->h - 28;
    if (play_h < 8) play_h = 8;
    /* Playfield background; the framework paints the 28px status strip. */
    rect_t field = { c->x, c->y, c->w, play_h };
    surface_fill_rect(s, &field, TH_SURFACE);

    rect_t court;
    court.x = c->x + BRK_MARGIN;
    court.y = c->y + BRK_MARGIN;
    court.w = c->w - BRK_MARGIN * 2;
    court.h = play_h - BRK_MARGIN * 2;
    if (court.w < 120 || court.h < 180) {
        text_draw(s, font_ui(), c->x + 12, c->y + 12, "Window too small",
                  TH_TEXT_MUTED);
        return;
    }
    if (st->cw != court.w || st->ch != court.h) {
        /* Client was resized: rebuild the field at the new size. */
        st->cw = court.w;
        st->ch = court.h;
        st->pw = iclamp(court.w / 5, 70, 120);
        if (st->pw > court.w - 4) st->pw = court.w - 4;
        if (st->pw < 20) st->pw = 20;
        st->py = court.h - 30;
        brk_build_level(st);
    }

    surface_rounded_fill(s, &court, 8, TH_BG_DEEP);
    surface_rounded_outline(s, &court, 8, TH_BORDER, 1);

    /* Bricks */
    int total = st->cols * st->rows;
    if (total > BRK_MAX_BRICKS) total = BRK_MAX_BRICKS;
    for (int i = 0; i < total; i++) {
        brk_brick_t *b = &st->bricks[i];
        if (!b->alive) continue;
        int row = i / (st->cols > 0 ? st->cols : 1);
        color_t col = brk_row_color(row);
        rect_t r = { court.x + b->x, court.y + b->y, b->w, b->h };
        surface_rounded_fill(s, &r, 4, col);
        surface_rounded_outline(s, &r, 4, TH_BORDER, 1);
    }

    /* HUD: lives + level (kept clear of the brick field) */
    for (int i = 0; i < st->lives && i < BRK_LIVES; i++) {
        surface_rounded_fill(s, &(rect_t){ court.x + 12 + i * 16, court.y + 12,
                                           10, 10 }, 3, TH_ACCENT_PRIMARY);
    }
    {
        const char *lv = "LEVEL";
        text_draw(s, font_ui(), court.x + court.w - 12 - text_width(font_ui(), lv),
                  court.y + 11, lv, TH_TEXT_MUTED);
        char buf[8];
        int n = 0, v = st->level;
        char rev[8];
        int r = 0;
        if (v == 0) rev[r++] = '0';
        while (v > 0 && r < 7) { rev[r++] = (char)('0' + v % 10); v /= 10; }
        while (r > 0) buf[n++] = rev[--r];
        buf[n] = '\0';
        text_draw(s, font_bold(), court.x + court.w - 12 - text_width(font_bold(), buf),
                  court.y + 9, buf, TH_TEXT_PRIMARY);
    }

    /* Paddle */
    int pw = st->pw;
    if (pw > court.w - 4) pw = court.w - 4;
    int ph = st->ph;
    if (ph > court.h - 4) ph = court.h - 4;
    int px = iclamp(st->px, pw / 2, court.w - pw / 2);
    int py = iclamp(st->py, 0, court.h - ph);
    surface_rounded_fill(s, &(rect_t){ court.x + px - pw / 2,
                                       court.y + py, pw, ph },
                         ph / 2, TH_ACCENT_PRIMARY);
    surface_rounded_outline(s, &(rect_t){ court.x + px - pw / 2,
                                          court.y + py, pw, ph },
                            ph / 2, TH_BORDER, 1);

    /* Ball */
    int bx = iclamp(st->bx, 0, court.w);
    int by = iclamp(st->by, 0, court.h);
    surface_rounded_fill(s, &(rect_t){ court.x + bx - BRK_BR,
                                       court.y + by - BRK_BR,
                                       BRK_BALL, BRK_BALL },
                         BRK_BALL / 2, TH_TEXT_PRIMARY);

    /* Hints */
    if (!st->launched && !g->paused && !g->over) {
        const char *hint = "Space to launch";
        int w = text_width(font_ui(), hint);
        text_draw(s, font_ui(), court.x + court.w / 2 - w / 2,
                  court.y + court.h / 2 + 24, hint, TH_TEXT_MUTED);
    }
    if (st->flash > 0 && !g->over) {
        const char *msg = "LEVEL CLEAR";
        int w = text_width(font_bold_sized(18), msg);
        text_draw(s, font_bold_sized(18), court.x + court.w / 2 - w / 2,
                  court.y + court.h / 2 - 8, msg, TH_TERM_OK);
    }
    if (g->paused) {
        const char *p = "Paused";
        int w = text_width(font_bold_sized(18), p);
        text_draw(s, font_bold_sized(18), court.x + court.w / 2 - w / 2,
                  court.y + court.h / 2 - 12, p, TH_TEXT_PRIMARY);
    }
    if (g->over) {
        int cx = court.x + court.w / 2;
        int cy = court.y + court.h / 2;
        rect_t panel = { cx - 130, cy - 46, 260, 92 };
        if (panel.x < court.x + 6) panel.x = court.x + 6;
        if (panel.y < court.y + 6) panel.y = court.y + 6;
        surface_rounded_fill(s, &panel, 8, TH_SURFACE);
        surface_rounded_outline(s, &panel, 8, TH_BORDER, 1);
        const char *msg = "GAME OVER";
        color_t mc = TH_BTN_CLOSE;
        int w = text_width(font_bold_sized(24), msg);
        text_draw(s, font_bold_sized(24), cx - w / 2, panel.y + 14, msg, mc);
        char line[24];
        int n = 0;
        const char *lbl = "Score ";
        for (int i = 0; lbl[i]; i++) line[n++] = lbl[i];
        char rev[10];
        int r = 0, v = g->score;
        if (v == 0) rev[r++] = '0';
        while (v > 0 && r < 9) { rev[r++] = (char)('0' + v % 10); v /= 10; }
        while (r > 0) line[n++] = rev[--r];
        line[n] = '\0';
        w = text_width(font_ui(), line);
        text_draw(s, font_ui(), cx - w / 2, panel.y + 48, line, TH_TEXT_SECONDARY);
        const char *sub = "Space to play again";
        w = text_width(font_ui(), sub);
        text_draw(s, font_ui(), cx - w / 2, panel.y + 68, sub, TH_TEXT_MUTED);
    }
}

/* ---- lifecycle ----------------------------------------------------------- */

static void brk_close(game_t *g) {
    if (!g) return;
    if (g->score > g->best) game_new_score(g, g->score);
}

wm_window_t *game_open_breakout(void) {
    wm_window_t *w = wm_create("Breakout", 220, 30, 440, 480);
    if (!w) return NULL;
    game_t *g = kzalloc(sizeof(game_t));
    if (!g) { wm_destroy(w); return NULL; }
    brk_t *st = kzalloc(sizeof(brk_t));
    if (!st) { kfree(g); wm_destroy(w); return NULL; }
    g->name = "Breakout";
    g->key = "breakout";
    g->state = st;
    g->paint = brk_paint;
    g->event = brk_event;
    g->tick = brk_tick;
    g->on_close = brk_close;
    g->win = w;                 /* so the first reset sees the real size */
    brk_reset(g, true);
    game_bind(g, w);
    return w;
}
