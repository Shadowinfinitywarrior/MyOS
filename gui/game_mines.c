#include "game.h"
#include "games.h"
#include "theme.h"
#include "text.h"
#include "util.h"
#include "desktop.h"
#include "../kernel/heap.h"
#include "../lib/string.h"

/* =========================================================================
 * Minesweeper
 *
 * 9x9 board, ten mines. Left click reveals; the first reveal places the mines
 * and keeps the clicked cell plus its neighbours safe, and an empty cell
 * flood-fills out to the numbered frontier. Right click toggles a flag.
 * Hitting a mine ends the run, revealing every mine is a win (the score is the
 * safe cells revealed, plus 100 for a cleared board, so a win always outranks
 * any unfinished run).
 * ====================================================================== */

#define MN_COLS    9
#define MN_ROWS    9
#define MN_MINES  10
#define MN_SAFE   (MN_COLS * MN_ROWS - MN_MINES)

#define MN_HIDDEN 0
#define MN_OPEN   1
#define MN_FLAG   2

#define MN_EDGE     16
#define MN_TOP      (WM_MENUBAR_H + 34)
#define MN_CELL_MIN  8
#define MN_CELL_MAX 36

typedef struct {
    uint8_t mine[MN_ROWS][MN_COLS];
    uint8_t adj[MN_ROWS][MN_COLS];
    uint8_t cell[MN_ROWS][MN_COLS];   /* MN_HIDDEN / MN_OPEN / MN_FLAG */
    uint8_t queued[MN_ROWS][MN_COLS]; /* flood-fill bookkeeping        */
    int     queue[MN_COLS * MN_ROWS][2];
    int     revealed;
    int     flags;
    bool    started;                  /* mines placed after the first reveal */
    bool    finished;                 /* run over: reset on the next tick    */
    bool    won;
    int     cellpx;
    rect_t  board;
    uint32_t rng;
} mines_t;

/* ---- helpers ------------------------------------------------------------- */

/* blit_fill() writes the rect it is given without clipping, so every rect a
 * game draws goes through here: a small window must not paint outside it. */
static rect_t mn_clip(const rect_t *c, int x, int y, int w, int h) {
    rect_t r = rect_make(c->x + x, c->y + y, w, h);
    if (r.x < c->x) { r.w -= c->x - r.x; r.x = c->x; }
    if (r.y < c->y) { r.h -= c->y - r.y; r.y = c->y; }
    if (r.x + r.w > c->x + c->w) r.w = c->x + c->w - r.x;
    if (r.y + r.h > c->y + c->h) r.h = c->y + c->h - r.y;
    if (r.w < 0) r.w = 0;
    if (r.h < 0) r.h = 0;
    return r;
}

static uint32_t mn_rand(mines_t *m) {
    m->rng ^= m->rng << 13;
    m->rng ^= m->rng >> 17;
    m->rng ^= m->rng << 5;
    return m->rng;
}

/* Fixed 9x9 grid, cell size adapted to the client, centred above the 28px
 * score strip the framework draws. */
static void mn_layout(mines_t *m, int cw, int ch) {
    int fit_w = (cw - MN_EDGE * 2) / MN_COLS;
    int fit_h = (ch - MN_TOP - 28) / MN_ROWS;
    if (fit_w < 1) fit_w = 1;
    if (fit_h < 1) fit_h = 1;

    int cell = MN_CELL_MAX;
    if (cell > fit_w) cell = fit_w;
    if (cell > fit_h) cell = fit_h;
    if (cell < MN_CELL_MIN && fit_w >= MN_CELL_MIN && fit_h >= MN_CELL_MIN) {
        cell = MN_CELL_MIN;
    }
    if (cell < 2) cell = 2;

    m->cellpx = cell;
    m->board.w = MN_COLS * cell;
    m->board.h = MN_ROWS * cell;
    m->board.x = (cw - m->board.w) / 2;
    m->board.y = MN_TOP + (fit_h * MN_ROWS - m->board.h) / 2;
    if (m->board.x < 0) m->board.x = 0;
    if (m->board.y < MN_TOP) m->board.y = MN_TOP;
}

/* Classic minesweeper digit colours, with the dark ones taken from the theme
 * so they stay legible on the light palette too. */
static color_t mn_digit_color(int n) {
    switch (n) {
        case 1: return RGB(0x3B, 0x82, 0xF6);
        case 2: return TH_TERM_OK;
        case 3: return TH_BTN_CLOSE;
        case 4: return RGB(0x8B, 0x5C, 0xF6);
        case 5: return RGB(0xB4, 0x53, 0x09);
        case 6: return RGB(0x0D, 0x94, 0x88);
        case 7: return TH_TEXT_PRIMARY;
        default: return TH_TEXT_MUTED;
    }
}

static void mn_counts(mines_t *m) {
    for (int y = 0; y < MN_ROWS; y++) {
        for (int x = 0; x < MN_COLS; x++) {
            int n = 0;
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    if (dx == 0 && dy == 0) continue;
                    int nx = x + dx, ny = y + dy;
                    if (nx < 0 || ny < 0 || nx >= MN_COLS || ny >= MN_ROWS) continue;
                    if (m->mine[ny][nx]) n++;
                }
            }
            m->adj[y][x] = (uint8_t)n;
        }
    }
}

/* Mines land only after the first reveal, and never on the clicked cell or
 * its neighbours, so the opening move always opens a little patch. */
static void mn_place(mines_t *m, int safe_x, int safe_y) {
    int idx[MN_COLS * MN_ROWS];
    int n = 0;
    for (int y = 0; y < MN_ROWS; y++) {
        for (int x = 0; x < MN_COLS; x++) {
            if (x >= safe_x - 1 && x <= safe_x + 1 && y >= safe_y - 1 && y <= safe_y + 1) continue;
            idx[n++] = y * MN_COLS + x;
        }
    }
    int place = MN_MINES;
    if (place > n) place = n;
    for (int i = 0; i < place; i++) {
        int span = n - i;
        int j = i + (span > 1 ? (int)(mn_rand(m) % (uint32_t)span) : 0);
        int t = idx[i]; idx[i] = idx[j]; idx[j] = t;
        m->mine[idx[i] / MN_COLS][idx[i] % MN_COLS] = 1;
    }
    mn_counts(m);
    m->started = true;
}

static void mn_reset(game_t *g, mines_t *m) {
    memset(m->mine, 0, sizeof(m->mine));
    memset(m->adj, 0, sizeof(m->adj));
    memset(m->cell, 0, sizeof(m->cell));
    memset(m->queued, 0, sizeof(m->queued));
    m->revealed = 0;
    m->flags = 0;
    m->started = false;
    m->finished = false;
    m->won = false;
    m->rng ^= timer_get_ms() * 2654435761u + 0x9E3779B9u;
    if (m->rng == 0) m->rng = 0x2545F491u;
    if (g) {
        g->score = 0;
        g->over = false;
        g->paused = false;
    }
}

static void mn_score(game_t *g, int value) {
    if (value == g->score) return;
    g->score = value;
    if (value > g->best) game_new_score(g, value);
}

static void mn_finish(game_t *g, mines_t *m, bool won) {
    m->finished = true;
    m->won = won;
    g->over = true;
    if (won) {
        for (int y = 0; y < MN_ROWS; y++) {
            for (int x = 0; x < MN_COLS; x++) {
                if (m->mine[y][x]) m->cell[y][x] = MN_FLAG;
            }
        }
        mn_score(g, m->revealed + 100);
        game_sound_win();
    } else {
        for (int y = 0; y < MN_ROWS; y++) {
            for (int x = 0; x < MN_COLS; x++) {
                if (m->mine[y][x]) m->cell[y][x] = MN_OPEN;
            }
        }
        mn_score(g, m->revealed);
        game_sound_die();
    }
}

/* Breadth-first flood from an empty cell; the queue holds each cell once. */
static void mn_flood(mines_t *m, int sx, int sy) {
    int head = 0, tail = 0;
    m->queue[tail][0] = sx;
    m->queue[tail][1] = sy;
    m->queued[sy][sx] = 1;
    tail++;

    while (head < tail) {
        int x = m->queue[head][0];
        int y = m->queue[head][1];
        head++;
        if (x < 0 || y < 0 || x >= MN_COLS || y >= MN_ROWS) continue;
        if (m->cell[y][x] != MN_HIDDEN) continue;
        if (m->mine[y][x]) continue;

        m->cell[y][x] = MN_OPEN;
        m->revealed++;
        if (m->adj[y][x] != 0) continue;

        for (int dy = -1; dy <= 1; dy++) {
            for (int dx = -1; dx <= 1; dx++) {
                if (dx == 0 && dy == 0) continue;
                int nx = x + dx, ny = y + dy;
                if (nx < 0 || ny < 0 || nx >= MN_COLS || ny >= MN_ROWS) continue;
                if (m->queued[ny][nx] || m->cell[ny][nx] != MN_HIDDEN) continue;
                if (tail >= MN_COLS * MN_ROWS) continue;
                m->queued[ny][nx] = 1;
                m->queue[tail][0] = nx;
                m->queue[tail][1] = ny;
                tail++;
            }
        }
    }
}

static void mn_reveal(game_t *g, mines_t *m, int x, int y) {
    if (x < 0 || y < 0 || x >= MN_COLS || y >= MN_ROWS) return;
    if (m->cell[y][x] != MN_HIDDEN) return;
    if (!m->started) mn_place(m, x, y);

    if (m->mine[y][x]) {
        m->cell[y][x] = MN_OPEN;
        m->revealed++;
        mn_finish(g, m, false);
        return;
    }
    mn_flood(m, x, y);
    mn_score(g, m->revealed);
    if (m->revealed >= MN_SAFE) mn_finish(g, m, true);
}

static void mn_flag(mines_t *m, int x, int y) {
    if (x < 0 || y < 0 || x >= MN_COLS || y >= MN_ROWS) return;
    if (m->cell[y][x] == MN_FLAG) {
        m->cell[y][x] = MN_HIDDEN;
        m->flags--;
        game_sound_hit();
    } else if (m->cell[y][x] == MN_HIDDEN) {
        m->cell[y][x] = MN_FLAG;
        m->flags++;
        game_sound_hit();
    }
}

/* ---- hooks --------------------------------------------------------------- */

static void mines_tick(game_t *g) {
    mines_t *m = (mines_t *)g->state;
    if (!m) return;
    /* Space/Enter and the New Game menu clear g->over outside our state. */
    if (!g->over && m->finished) mn_reset(g, m);
}

static bool mines_event(game_t *g, const gui_event_t *e) {
    mines_t *m = (mines_t *)g->state;
    if (!m || !g->win) return false;

    if (e->type == EV_KEY_DOWN && !g->over) {
        char a = e->ascii;
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (a == 'r' || a == 'n') {
            mn_reset(g, m);
            return true;
        }
        return false;
    }

    if (e->type != EV_MOUSE_DOWN) return false;
    if (e->button != 0 && e->button != 1) return false;

    rect_t sc;
    wm_client_screen_rect(g->win, &sc);
    /* Recompute in case this arrives before the first paint. */
    mn_layout(m, g->win->client.w, g->win->client.h);
    if (m->cellpx <= 0) return false;

    int lx = e->x - sc.x - m->board.x;
    int ly = e->y - sc.y - m->board.y;
    if (lx < 0 || ly < 0) return false;
    int cx = lx / m->cellpx;
    int cy = ly / m->cellpx;
    if (cx >= MN_COLS || cy >= MN_ROWS) return false;

    if (m->finished) {
        /* A click after the end starts a fresh board. */
        g->over = false;
        return true;
    }
    if (e->button == 0) mn_reveal(g, m, cx, cy);
    else mn_flag(m, cx, cy);
    return true;
}

static void mines_paint(game_t *g, surface_t *s, const rect_t *c) {
    mines_t *m = (mines_t *)g->state;
    if (!m) return;
    mn_layout(m, c->w, c->h);

    rect_t all = mn_clip(c, 0, 0, c->w, c->h);
    surface_fill_rect(s, &all, TH_SURFACE);

    int hx = c->x + MN_EDGE;
    int head_y = c->y + WM_MENUBAR_H + 6;
    text_draw(s, font_bold(), hx, head_y, "Minesweeper", TH_TEXT_PRIMARY);
    const char *hint = "Left reveal  -  Right flag  -  R new";
    text_draw(s, font_ui(), hx + text_width(font_bold(), "Minesweeper") + 14,
              head_y + 4, hint, TH_TEXT_MUTED);

    char label[32];
    ui_strcpy(label, sizeof(label), "Mines ");
    ui_cat_num(label, sizeof(label),
               (uint64_t)(MN_MINES - m->flags < 0 ? 0 : MN_MINES - m->flags), "");
    int lw = text_width(font_ui(), label);
    int lx = c->x + c->w - MN_EDGE - lw;
    if (lx < hx) lx = hx;
    text_draw(s, font_ui(), lx, head_y + 4, label, TH_TEXT_SECONDARY);

    rect_t panel = mn_clip(c, m->board.x, m->board.y, m->board.w, m->board.h);
    if (rect_is_empty(&panel)) return;
    surface_rounded_fill(s, &panel, 8, TH_BG_LOW);
    surface_rounded_outline(s, &panel, 8, TH_BORDER, 1);

    int cell = m->cellpx;
    for (int y = 0; y < MN_ROWS; y++) {
        for (int x = 0; x < MN_COLS; x++) {
            int px = m->board.x + x * cell + 1;
            int py = m->board.y + y * cell + 1;
            rect_t sq = mn_clip(c, px, py, cell - 2, cell - 2);
            if (rect_is_empty(&sq)) continue;
            int st = m->cell[y][x];

            if (st == MN_HIDDEN || st == MN_FLAG) {
                surface_rounded_fill(s, &sq, 4, TH_SURFACE_ALT);
                surface_rounded_outline(s, &sq, 4, TH_BORDER, 1);
            } else {
                surface_rounded_fill(s, &sq, 4, TH_SURFACE);
                surface_rounded_outline(s, &sq, 4, TH_BORDER, 1);
            }

            if (st == MN_FLAG) {
                /* Pole, triangular cloth, base. */
                int pw = (cell - 8) / 2;
                if (pw < 3) pw = 3;
                int cx0 = px + (cell - 2) / 2;
                int top = py + 5;
                rect_t pole = mn_clip(c, cx0 - 1, top, 2, cell - 12);
                if (!rect_is_empty(&pole)) surface_fill_rect(s, &pole, TH_TEXT_SECONDARY);
                for (int i = 0; i < 3; i++) {
                    int w = pw - (pw / 3) * i;
                    if (w < 2) w = 2;
                    rect_t band = mn_clip(c, cx0 + 1, top + 2 + i * 4, w, 4);
                    if (!rect_is_empty(&band)) surface_rounded_fill(s, &band, 2, TH_BTN_CLOSE);
                }
                rect_t base = mn_clip(c, cx0 - pw / 2, py + cell - 9, pw, 3);
                if (!rect_is_empty(&base)) surface_rounded_fill(s, &base, 2, TH_TEXT_SECONDARY);
                continue;
            }

            if (st != MN_OPEN) continue;

            if (m->mine[y][x]) {
                int r = cell / 4;
                if (r < 2) r = 2;
                int d = r * 2;
                rect_t bomb = mn_clip(c, px + (cell - 2 - d) / 2, py + (cell - 2 - d) / 2, d, d);
                if (!rect_is_empty(&bomb)) {
                    surface_rounded_fill(s, &bomb, r, RGB(0x2A, 0x2F, 0x3A));
                    int hr = r / 3;
                    if (hr < 1) hr = 1;
                    rect_t hl = mn_clip(c, bomb.x + r / 2, bomb.y + r / 2, hr, hr);
                    if (!rect_is_empty(&hl)) surface_rounded_fill(s, &hl, hr, RGB(0xFF, 0xFF, 0xFF));
                }
                continue;
            }

            int n = m->adj[y][x];
            if (n <= 0) continue;
            char digit[2] = { (char)('0' + n), 0 };
            const baked_font_t *f = (cell >= 24) ? font_bold() : font_ui();
            int dw = text_width(f, digit);
            text_draw(s, f, px + (cell - 2 - dw) / 2, py + (cell - 2 - 15) / 2 + 1,
                      digit, mn_digit_color(n));
        }
    }

    if (g->over) {
        const char *msg = m->won ? "Cleared!  Space" : "Boom!  Space";
        int tw = text_width(font_bold(), msg);
        int pw = tw + 32;
        int bx = c->x + m->board.x;
        int by = c->y + m->board.y;
        int px = bx + (m->board.w - pw) / 2;
        int py = by + m->board.h / 2 - 16;
        if (px < c->x + 4) px = c->x + 4;
        if (px + pw > c->x + c->w - 4) px = c->x + c->w - 4 - pw;
        rect_t pill = mn_clip(c, px - c->x, py - c->y, pw, 32);
        if (!rect_is_empty(&pill)) {
            surface_rounded_fill(s, &pill, 12, TH_SURFACE);
            surface_rounded_outline(s, &pill, 12, TH_BORDER, 1);
            text_draw(s, font_bold(), pill.x + 16, pill.y + 8, msg, TH_TEXT_PRIMARY);
        }
    }
}

wm_window_t *game_open_minesweeper(void) {
    wm_window_t *w = wm_create("Minesweeper", 220, 30, 400, 540);
    if (!w) return NULL;

    game_t *g = (game_t *)kzalloc(sizeof(game_t));
    mines_t *m = (mines_t *)kzalloc(sizeof(mines_t));
    if (!g || !m) {
        if (g) kfree(g);
        if (m) kfree(m);
        return NULL;
    }

    m->rng = timer_get_ms() | 1u;
    mn_reset(NULL, m);

    g->name = "Minesweeper";
    g->key = "mines";
    g->score = 0;
    g->paint = mines_paint;
    g->event = mines_event;
    g->tick = mines_tick;
    g->state = m;
    game_bind(g, w);
    return w;
}
