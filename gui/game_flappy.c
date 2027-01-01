#include "game.h"
#include "games.h"
#include "theme.h"
#include "text.h"
#include "util.h"
#include "desktop.h"
#include "../kernel/heap.h"
#include "../lib/string.h"

/* =========================================================================
 * Flappy
 *
 * A bird falls under gravity and flaps on Space, Up/W or a click while pipes
 * scroll right-to-left. Touching a pipe or the ground ends the run; every gap
 * passed scores a point. Physics runs on the framework's fixed 60Hz step in
 * 1/64px fixed point, so the feel does not depend on frame rate and nothing
 * needs floating point.
 *
 * The board is laid out from the live client rect on every frame: the logical
 * world keeps its proportions, the pixel size adapts, and the board stays
 * centred between the 24px menu strip and the 28px score strip.
 * ====================================================================== */

#define FLP_FP      6
#define FLP_ONE     (1 << FLP_FP)   /* 64 units = 1px */

#define FLP_GRAVITY  22             /* 0.34 px per step^2                */
#define FLP_FLAP  (-420)            /* -6.5 px per step                  */
#define FLP_VMAX    640             /* 10 px per step terminal fall      */
#define FLP_SPEED   108             /* 1.7 px per step, about 100 px/s   */

#define FLP_PIPES    4
#define FLP_EDGE    16
#define FLP_TOP     (WM_MENUBAR_H + 34)
#define FLP_MIN_W   180
#define FLP_MIN_H   200

/* HID usage ids (drivers/keyboard.h); gui/input.h transposes GUIKEY_LEFT and
 * GUIKEY_RIGHT, so the cursor keys are spelled out here. */
#define FLP_KEY_UP   0x0052

typedef struct {
    int  x;           /* left edge in 1/64 px                     */
    int  gap_y;       /* gap centre, board pixels                 */
    bool scored;
    bool alive;
} flp_pipe_t;

typedef struct {
    game_clock_t clk;
    flp_pipe_t pipe[FLP_PIPES];
    int   next;               /* round-robin slot for the next pipe  */
    int   alive_count;
    int   dist;               /* world distance scrolled, 1/64 px     */
    int   next_spawn;         /* world distance of the next pipe      */
    int   bird_y;             /* 1/64 px                              */
    int   vy;                 /* 1/64 px per step                     */
    int   bob;                /* idle hover phase                     */
    bool  started;            /* first flap taken                     */
    bool  dead;               /* run over: reset on the next tick     */
    int   board_w, board_h;
    int   pipe_w, spacing, gap, ground, bird_x, radius;
    rect_t board;             /* client-local playfield               */
    uint32_t rng;
} flappy_t;

/* ---- helpers ------------------------------------------------------------- */

/* blit_fill() writes the rect it is given without clipping, so every rect a
 * game draws goes through here: a small window must not paint outside it. */
static rect_t flp_clip(const rect_t *c, int x, int y, int w, int h) {
    rect_t r = rect_make(c->x + x, c->y + y, w, h);
    if (r.x < c->x) { r.w -= c->x - r.x; r.x = c->x; }
    if (r.y < c->y) { r.h -= c->y - r.y; r.y = c->y; }
    if (r.x + r.w > c->x + c->w) r.w = c->x + c->w - r.x;
    if (r.y + r.h > c->y + c->h) r.h = c->y + c->h - r.y;
    if (r.w < 0) r.w = 0;
    if (r.h < 0) r.h = 0;
    return r;
}

/* Clip to the playfield: pipes scroll in from beyond the board's right edge,
 * so their art must not spill into the margin around the board. */
static rect_t flp_board_clip(const rect_t *c, const flappy_t *f,
                             int x, int y, int w, int h) {
    rect_t r = flp_clip(c, x, y, w, h);
    int bx0 = c->x + f->board.x, by0 = c->y + f->board.y;
    int bx1 = bx0 + f->board.w, by1 = by0 + f->board.h;
    if (r.x < bx0) { r.w -= bx0 - r.x; r.x = bx0; }
    if (r.y < by0) { r.h -= by0 - r.y; r.y = by0; }
    if (r.x + r.w > bx1) r.w = bx1 - r.x;
    if (r.y + r.h > by1) r.h = by1 - r.y;
    if (r.w < 0) r.w = 0;
    if (r.h < 0) r.h = 0;
    return r;
}

static uint32_t flp_rand(flappy_t *f) {
    f->rng ^= f->rng << 13;
    f->rng ^= f->rng >> 17;
    f->rng ^= f->rng << 5;
    return f->rng;
}

/* World geometry from the live client size; the board never dips into the
 * menu strip above or the score strip below. */
static void flp_layout(flappy_t *f, int cw, int ch) {
    int w = cw - FLP_EDGE * 2;
    int h = ch - FLP_TOP - 28;
    if (w < FLP_MIN_W) w = FLP_MIN_W;
    if (h < FLP_MIN_H) h = FLP_MIN_H;

    f->board_w = w;
    f->board_h = h;
    f->board.w = w;
    f->board.h = h;
    f->board.x = (cw - w) / 2;
    f->board.y = FLP_TOP;
    if (f->board.x < 0) f->board.x = 0;

    f->pipe_w = w * 16 / 100;
    if (f->pipe_w < 24) f->pipe_w = 24;
    f->spacing = w * 62 / 100;
    if (f->spacing < f->pipe_w + 70) f->spacing = f->pipe_w + 70;
    f->ground = h / 12;
    if (f->ground < 20) f->ground = 20;
    if (f->ground > h / 4) f->ground = h / 4;
    f->gap = h * 34 / 100;
    if (f->gap < 72) f->gap = 72;
    if (f->gap > h - f->ground - 24) f->gap = h - f->ground - 24;
    if (f->gap < 40) f->gap = 40;
    f->bird_x = w * 28 / 100;
    f->radius = h / 22;
    if (f->radius < 5) f->radius = 5;
    if (f->radius > 16) f->radius = 16;
}

/* One pipe enters at the right edge; `lag` is how far it would already have
 * travelled if the spawn had not been caught up on this very step. */
static void flp_spawn(flappy_t *f, int lag) {
    flp_pipe_t *p = &f->pipe[f->next];
    int lo = f->gap / 2 + 12;
    int hi = f->board_h - f->ground - f->gap / 2 - 12;
    if (hi < lo) hi = lo;
    int span = hi - lo;
    p->gap_y = lo + (span > 0 ? (int)(flp_rand(f) % (uint32_t)span) : 0);
    p->x = f->board_w * FLP_ONE - lag;
    p->scored = false;
    p->alive = true;
    f->next = (f->next + 1) % FLP_PIPES;
    f->alive_count++;
    f->next_spawn += f->spacing * FLP_ONE;
}

static void flp_reset(game_t *g, flappy_t *f) {
    for (int i = 0; i < FLP_PIPES; i++) {
        f->pipe[i].alive = false;
        f->pipe[i].scored = false;
        f->pipe[i].x = f->board_w * FLP_ONE;
        f->pipe[i].gap_y = f->board_h / 2;
    }
    f->next = 0;
    f->alive_count = 0;
    f->dist = 0;
    f->next_spawn = f->spacing * FLP_ONE;   /* one spacing of clear sky */
    f->bird_y = (f->board_h - f->ground) / 2 * FLP_ONE;
    f->vy = 0;
    f->bob = 0;
    f->started = false;
    f->dead = false;
    f->rng ^= timer_get_ms() * 2654435761u + 0x9E3779B9u;
    if (f->rng == 0) f->rng = 0x2545F491u;
    if (g) {
        g->score = 0;
        g->over = false;
        g->paused = false;
    }
}

static void flp_score(game_t *g, int value) {
    if (value == g->score) return;
    g->score = value;
    if (value > g->best) game_new_score(g, value);
}

static void flp_flap(flappy_t *f) {
    f->started = true;
    f->vy = FLP_FLAP;
    game_sound_hit();
}

/* AABB against the bird's (slightly forgiving) box. */
static bool flp_hits_pipe(const flappy_t *f, const flp_pipe_t *p) {
    int r = f->radius * 8 / 10;
    int px = p->x / FLP_ONE;
    int bx0 = f->bird_x - r, bx1 = f->bird_x + r;
    int by0 = f->bird_y / FLP_ONE - r, by1 = f->bird_y / FLP_ONE + r;
    if (bx1 < px || bx0 > px + f->pipe_w) return false;

    int gap0 = p->gap_y - f->gap / 2;
    int gap1 = p->gap_y + f->gap / 2;
    if (by0 < gap0) return true;
    if (by1 > gap1) return true;
    return false;
}

static void flp_end(game_t *g, flappy_t *f) {
    g->over = true;
    f->dead = true;
    game_sound_die();
}

static void flp_step(game_t *g, flappy_t *f) {
    if (!f->started) {
        /* Hover in place until the first flap. */
        f->bob = (f->bob + 1) & 63;
        int lift = (f->bob < 32) ? f->bob : (64 - f->bob);
        f->bird_y = (f->board_h - f->ground) / 2 * FLP_ONE + (lift - 32) * 24;
        return;
    }

    f->vy += FLP_GRAVITY;
    if (f->vy > FLP_VMAX) f->vy = FLP_VMAX;
    f->bird_y += f->vy;

    int floor_y = (f->board_h - f->ground - f->radius) * FLP_ONE;
    if (f->bird_y > floor_y) {
        flp_end(g, f);
        return;
    }
    if (f->bird_y < f->radius * FLP_ONE) {
        f->bird_y = f->radius * FLP_ONE;
        if (f->vy < 0) f->vy = 0;
    }

    f->dist += FLP_SPEED;
    /* Pipes stay exactly `spacing` apart in world space; at most one spawn
     * per step keeps this loop bounded. */
    if (f->dist >= f->next_spawn) {
        int lag = f->dist - f->next_spawn;
        flp_spawn(f, lag);
    }

    for (int i = 0; i < FLP_PIPES && !g->over; i++) {
        flp_pipe_t *p = &f->pipe[i];
        if (!p->alive) continue;
        p->x -= FLP_SPEED;
        if (p->x + f->pipe_w * FLP_ONE < 0) {
            p->alive = false;
            f->alive_count--;
            continue;
        }
        if (!p->scored && p->x + f->pipe_w * FLP_ONE < f->bird_x * FLP_ONE) {
            p->scored = true;
            flp_score(g, g->score + 1);
            game_sound_eat();
        }
        if (flp_hits_pipe(f, p)) {
            flp_end(g, f);
            return;
        }
    }
}

static void flappy_tick(game_t *g) {
    flappy_t *f = (flappy_t *)g->state;
    if (!f) return;

    /* Space/Enter and the New Game menu clear g->over outside our state. */
    if (!g->over && f->dead) flp_reset(g, f);
    if (g->over) return;

    if (g->win) flp_layout(f, g->win->client.w, g->win->client.h);

    int steps = game_clock_steps(&f->clk);
    for (int i = 0; i < steps && !g->over; i++) flp_step(g, f);
}

static bool flappy_event(game_t *g, const gui_event_t *e) {
    flappy_t *f = (flappy_t *)g->state;
    if (!f || !g->win) return false;

    if (e->type == EV_KEY_DOWN) {
        if (g->over) return false;      /* the framework restarts on Space */
        char a = e->ascii;
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (e->keycode == GUIKEY_SPACE || e->keycode == FLP_KEY_UP ||
            a == 'w' || a == ' ') {
            flp_flap(f);
            return true;
        }
        return false;
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0 && !g->over) {
        flp_flap(f);
        return true;
    }
    return false;
}

static void flappy_paint(game_t *g, surface_t *s, const rect_t *c) {
    flappy_t *f = (flappy_t *)g->state;
    if (!f) return;
    flp_layout(f, c->w, c->h);

    rect_t all = flp_clip(c, 0, 0, c->w, c->h);
    surface_fill_rect(s, &all, TH_SURFACE);

    int hx = c->x + FLP_EDGE;
    int head_y = c->y + WM_MENUBAR_H + 6;
    text_draw(s, font_bold(), hx, head_y, "Flappy", TH_TEXT_PRIMARY);
    const char *hint = "Space / Up / click flaps  -  P pause";
    text_draw(s, font_ui(), hx + text_width(font_bold(), "Flappy") + 14,
              head_y + 4, hint, TH_TEXT_MUTED);

    rect_t board = flp_clip(c, f->board.x, f->board.y, f->board.w, f->board.h);
    if (rect_is_empty(&board)) return;

    /* Sky */
    surface_gradient_v(s, &board, RGB(0x14, 0x1B, 0x2E), RGB(0x27, 0x38, 0x5C));

    /* Two lazy clouds in the top band, where the pipes never reach. */
    for (int i = 0; i < 2; i++) {
        int cw2 = f->board_w / 7;
        if (cw2 < 12) cw2 = 12;
        int cxp = f->board.x + f->board_w * (i == 0 ? 10 : 66) / 100;
        int cyp = f->board.y + f->board_h / 9 + i * f->board_h / 14;
        rect_t puff = flp_clip(c, cxp - c->x, cyp - c->y, cw2, cw2 / 2);
        if (!rect_is_empty(&puff)) {
            surface_rounded_fill(s, &puff, cw2 / 4, RGB(0x2E, 0x3F, 0x66));
        }
        rect_t puff2 = flp_clip(c, cxp + cw2 / 3 - c->x, cyp - c->y - 6, cw2 / 2, cw2 / 2);
        if (!rect_is_empty(&puff2)) {
            surface_rounded_fill(s, &puff2, cw2 / 4, RGB(0x2E, 0x3F, 0x66));
        }
    }

    /* Pipes, ground and bird all live inside the board: every y below is a
     * board-local coordinate offset by the board origin. */
    int by0 = f->board.y;
    int lip = f->pipe_w + 8;
    for (int i = 0; i < FLP_PIPES; i++) {
        flp_pipe_t *p = &f->pipe[i];
        if (!p->alive) continue;
        int px = p->x / FLP_ONE;
        int gap0 = by0 + p->gap_y - f->gap / 2;
        int gap1 = by0 + p->gap_y + f->gap / 2;

        rect_t top = flp_board_clip(c, f, px, by0, f->pipe_w, gap0 - by0);
        if (!rect_is_empty(&top)) {
            surface_rounded_fill(s, &top, 6, TH_BTN_MAX);
            rect_t shine = flp_board_clip(c, f, px + 3, by0, 5, top.h);
            if (!rect_is_empty(&shine)) {
                surface_rounded_fill(s, &shine, 2, RGB(0x77, 0xE3, 0xA0));
            }
            rect_t lipr = flp_board_clip(c, f, px - 4, gap0 - 14, lip, 14);
            if (!rect_is_empty(&lipr)) {
                surface_rounded_fill(s, &lipr, 4, RGB(0x24, 0x9E, 0x57));
                surface_rounded_outline(s, &lipr, 4, TH_BORDER, 1);
            }
        }
        rect_t bot = flp_board_clip(c, f, px, gap1, f->pipe_w,
                                    by0 + f->board_h - f->ground - gap1);
        if (!rect_is_empty(&bot)) {
            surface_rounded_fill(s, &bot, 6, TH_BTN_MAX);
            rect_t shine = flp_board_clip(c, f, px + 3, gap1, 5, bot.h);
            if (!rect_is_empty(&shine)) {
                surface_rounded_fill(s, &shine, 2, RGB(0x77, 0xE3, 0xA0));
            }
            rect_t lipr = flp_board_clip(c, f, px - 4, gap1, lip, 14);
            if (!rect_is_empty(&lipr)) {
                surface_rounded_fill(s, &lipr, 4, RGB(0x24, 0x9E, 0x57));
                surface_rounded_outline(s, &lipr, 4, TH_BORDER, 1);
            }
        }
    }

    /* Ground strip along the bottom of the board. */
    int gy0 = by0 + f->board_h - f->ground;
    rect_t ground = flp_clip(c, f->board.x, gy0, f->board.w, f->ground);
    if (!rect_is_empty(&ground)) {
        surface_rounded_fill(s, &ground, 4, TH_SURFACE_ALT);
        rect_t edge = flp_clip(c, f->board.x, gy0, f->board.w, 4);
        if (!rect_is_empty(&edge)) surface_fill_rect(s, &edge, TH_TERM_OK);
        for (int i = 0; i * 24 < f->board_w; i++) {
            rect_t dash = flp_clip(c, f->board.x + i * 24, gy0 + f->ground / 2, 12, 3);
            if (!rect_is_empty(&dash)) {
                surface_rounded_fill(s, &dash, 2, TH_BORDER);
            }
        }
    }

    /* Bird */
    int r = f->radius;
    int by_px = by0 + f->bird_y / FLP_ONE;
    rect_t body = flp_clip(c, f->bird_x - r, by_px - r, r * 2, r * 2);
    if (!rect_is_empty(&body)) {
        surface_rounded_fill(s, &body, r, TH_BTN_MIN);
        surface_rounded_outline(s, &body, r, RGB(0xB8, 0x86, 0x0B), 1);
        int wr = r * 3 / 4;
        rect_t wing = flp_clip(c, f->bird_x - wr, by_px - wr / 2, wr * 2, wr);
        if (!rect_is_empty(&wing)) {
            surface_rounded_fill(s, &wing, wr / 2, RGB(0xF3, 0xD0, 0x4A));
        }
        int er = r / 3;
        if (er < 1) er = 1;
        rect_t eye = flp_clip(c, f->bird_x + r / 3, by_px - r / 2, er * 2, er * 2);
        if (!rect_is_empty(&eye)) {
            surface_rounded_fill(s, &eye, er, RGB(0xFF, 0xFF, 0xFF));
            int pr = er / 2;
            if (pr < 1) pr = 1;
            rect_t pupil = flp_clip(c, f->bird_x + r / 3 + er / 2,
                                    by_px - r / 2 + er / 2, pr * 2, pr * 2);
            if (!rect_is_empty(&pupil)) {
                surface_rounded_fill(s, &pupil, pr, RGB(0x14, 0x18, 0x22));
            }
        }
        int br = r / 2;
        if (br < 2) br = 2;
        rect_t beak = flp_clip(c, f->bird_x + r - 1, by_px - br / 2, br * 2, br);
        if (!rect_is_empty(&beak)) {
            surface_rounded_fill(s, &beak, br / 2, TH_BTN_CLOSE);
        }
    }

    /* Score, large, centred along the top of the board. */
    char num[12];
    ui_strcpy(num, sizeof(num), "");
    ui_cat_num(num, sizeof(num), (uint64_t)g->score, "");
    const baked_font_t *big = font_bold_sized(18);
    int nw = text_width(big, num);
    int nx = f->board.x + (f->board.w - nw) / 2;
    if (nx < 2) nx = 2;
    text_draw_shadow(s, big, nx, f->board.y + 10, num, TH_TEXT_PRIMARY,
                     RGB(0x00, 0x00, 0x00));

    if (g->over) {
        const char *msg = f->started ? "Game Over  -  Space" : "Space to flap";
        int tw = text_width(font_bold(), msg);
        int pw = tw + 32;
        int px = f->board.x + (f->board.w - pw) / 2;
        int py = f->board.y + f->board.h / 2 - 16;
        if (px < 2) px = 2;
        if (px + pw > f->board.w - 2) px = f->board.w - 2 - pw;
        rect_t pill = flp_clip(c, px, py, pw, 32);
        if (!rect_is_empty(&pill)) {
            surface_rounded_fill(s, &pill, 12, TH_SURFACE);
            surface_rounded_outline(s, &pill, 12, TH_BORDER, 1);
            text_draw(s, font_bold(), pill.x + 16, pill.y + 8, msg, TH_TEXT_PRIMARY);
        }
    }
}

wm_window_t *game_open_flappy(void) {
    wm_window_t *w = wm_create("Flappy", 240, 20, 400, 540);
    if (!w) return NULL;

    game_t *g = (game_t *)kzalloc(sizeof(game_t));
    flappy_t *f = (flappy_t *)kzalloc(sizeof(flappy_t));
    if (!g || !f) {
        if (g) kfree(g);
        if (f) kfree(f);
        return NULL;
    }

    f->rng = timer_get_ms() | 1u;
    flp_layout(f, w->client.w, w->client.h);
    flp_reset(NULL, f);

    g->name = "Flappy";
    g->key = "flappy";
    g->score = 0;
    g->paint = flappy_paint;
    g->event = flappy_event;
    g->tick = flappy_tick;
    g->state = f;
    game_clock_init(&f->clk);
    game_bind(g, w);
    return w;
}
