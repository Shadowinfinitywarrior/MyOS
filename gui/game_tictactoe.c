#include "game.h"
#include "games.h"
#include "theme.h"
#include "text.h"
#include "util.h"
#include "rect.h"
#include "../kernel/heap.h"

/* =========================================================================
 * Tic-Tac-Toe
 *
 * 3x3 board, the player is X and a deterministic CPU is O. The CPU wins when
 * it can, blocks the player's immediate win, otherwise takes the centre, then
 * a corner, then a side. The session score is the number of rounds won.
 *
 * Controls: click a cell, or press 1-9 (1 = top left ... 9 = bottom right).
 * R / a fresh round restarts immediately; the framework restarts on Space
 * once the round is over (game_draw_status shows the GAME OVER hint).
 * ====================================================================== */

#define TTT_EMPTY 0
#define TTT_X     1
#define TTT_O     2
#define TTT_DRAW  3

static const int TTT_LINES[8][3] = {
    { 0, 1, 2 }, { 3, 4, 5 }, { 6, 7, 8 },
    { 0, 3, 6 }, { 1, 4, 7 }, { 2, 5, 8 },
    { 0, 4, 8 }, { 2, 4, 6 },
};

typedef struct {
    int    cells[9];        /* TTT_EMPTY / TTT_X / TTT_O                */
    int    turn;            /* 0 player, 1 CPU                          */
    int    winner;          /* 0 none, TTT_X, TTT_O, TTT_DRAW           */
    int    line[3];         /* winning line cell indices, -1 when none  */
    int    wins;            /* rounds won this session (the score)      */
    bool   finished;        /* round over; reset on the next tick       */
    bool   ai_pending;      /* CPU waits out its "thinking" delay       */
    int    ai_delay;        /* ticks left before the CPU answers        */
    int    hover;           /* cell under the pointer, -1 when none     */
    int    pulse;           /* free running animation counter           */
    int    header;          /* header height in use (see ttt_layout)    */
    rect_t cell[9];         /* surface-local cell rects                 */
} ttt_state_t;

/* A line drawn as a chain of small rounded squares: it keeps the AA helper's
 * soft edges instead of aliasing a per-pixel loop. */
static void ttt_stroke(surface_t *s, int x0, int y0, int x1, int y1,
                       int thick, color_t c) {
    if (!s || thick < 1) return;
    int dx = x1 - x0, dy = y1 - y0;
    int ax = dx < 0 ? -dx : dx;
    int ay = dy < 0 ? -dy : dy;
    int steps = (ax > ay ? ax : ay) / 2 + 1;
    if (steps > 480) steps = 480;
    int dot = thick * 2;
    if (dot < 2) dot = 2;
    int rad = dot / 2 + 1;
    for (int i = 0; i <= steps; i++) {
        int px = x0 + (int)((int64_t)dx * i / steps);
        int py = y0 + (int)((int64_t)dy * i / steps);
        rect_t d = { px - dot / 2, py - dot / 2, dot, dot };
        surface_rounded_fill(s, &d, rad, c);
    }
}

static void ttt_draw_x(surface_t *s, int cx, int cy, int r, color_t c) {
    ttt_stroke(s, cx - r, cy - r, cx + r, cy + r, 3, c);
    ttt_stroke(s, cx - r, cy + r, cx + r, cy - r, 3, c);
}

static void ttt_draw_o(surface_t *s, int cx, int cy, int r, color_t c) {
    rect_t ring = { cx - r, cy - r, r * 2, r * 2 };
    if (ring.w < 6 || ring.h < 6) return;
    int t = r / 6 + 2;
    if (t < 1) t = 1;
    surface_rounded_outline(s, &ring, r, c, t);
}

/* Cell rects, laid out in the caller's coordinate frame (origin + size).
 * The framework paints its window menu bar over the top 24px of the client
 * area and its status strip over the bottom 28px, so the board always starts
 * below the menu bar and stops above the strip. When the window is shrunk the
 * header collapses and the cells follow, down to empty rects that draw nothing
 * rather than painting over either bar. */
static void ttt_layout(ttt_state_t *st, int ox, int oy, int cw, int ch) {
    if (!st) return;
    int play_h = ch - 28;
    if (play_h < 0) play_h = 0;
    int header = (play_h >= 150) ? 72 : 26;
    int reserve = header + ((play_h >= 150) ? 20 : 8);
    int avail_h = play_h - reserve;
    if (avail_h < 0) avail_h = 0;
    int avail_w = cw - 24;
    if (avail_w < 0) avail_w = 0;
    int board = avail_w < avail_h ? avail_w : avail_h;
    int gap = board / 30;
    if (gap < 3) gap = 3;
    if (gap > 12) gap = 12;
    int cell = (board - gap * 2) / 3;
    if (cell < 0) cell = 0;
    int bw = cell * 3 + gap * 2;
    int bx = ox + (cw - bw) / 2;
    int by = oy + header;
    for (int i = 0; i < 9; i++) {
        st->cell[i].x = bx + (i % 3) * (cell + gap);
        st->cell[i].y = by + (i / 3) * (cell + gap);
        st->cell[i].w = cell;
        st->cell[i].h = cell;
    }
    st->header = header;
}

/* Recompute the hit rects for the live client size (events run in client
 * coordinates, so the frame origin is 0,0 there). */
static void ttt_refresh_rects(game_t *g, ttt_state_t *st) {
    if (!g || !st) return;
    rect_t c = rect_make(0, 0, 380, 460);
    if (g->win) { c.w = g->win->client.w; c.h = g->win->client.h; }
    ttt_layout(st, c.x, c.y, c.w, c.h);
}

static int ttt_cell_at(const ttt_state_t *st, int x, int y) {
    if (!st) return -1;
    for (int i = 0; i < 9; i++)
        if (rect_contains_point(&st->cell[i], x, y)) return i;
    return -1;
}

static int ttt_result(const int cells[9]) {
    if (!cells) return 0;
    for (int i = 0; i < 8; i++) {
        int a = TTT_LINES[i][0], b = TTT_LINES[i][1], d = TTT_LINES[i][2];
        if (cells[a] && cells[a] == cells[b] && cells[a] == cells[d])
            return cells[a];
    }
    for (int i = 0; i < 9; i++) if (!cells[i]) return 0;
    return TTT_DRAW;
}

static void ttt_reset(game_t *g, ttt_state_t *st) {
    if (!st) return;
    for (int i = 0; i < 9; i++) st->cells[i] = TTT_EMPTY;
    st->turn = 0;
    st->winner = 0;
    st->line[0] = st->line[1] = st->line[2] = -1;
    st->finished = false;
    st->ai_pending = false;
    st->ai_delay = 0;
    st->hover = -1;
    if (g) { g->over = false; wm_invalidate(g->win); }
}

static void ttt_end(game_t *g, ttt_state_t *st, int result) {
    if (!g || !st) return;
    st->winner = result;
    st->finished = true;
    st->ai_pending = false;
    g->over = true;
    st->line[0] = st->line[1] = st->line[2] = -1;
    if (result == TTT_X || result == TTT_O) {
        for (int i = 0; i < 8; i++) {
            int a = TTT_LINES[i][0], b = TTT_LINES[i][1], d = TTT_LINES[i][2];
            if (st->cells[a] && st->cells[a] == st->cells[b] &&
                st->cells[a] == st->cells[d]) {
                st->line[0] = a; st->line[1] = b; st->line[2] = d;
                break;
            }
        }
    }
    if (result == TTT_X) {
        st->wins++;
        game_new_score(g, st->wins);
        game_sound_win();
    } else if (result == TTT_O) {
        game_sound_die();
    } else {
        game_sound_hit();
    }
}

static void ttt_player_move(game_t *g, ttt_state_t *st, int idx) {
    if (!g || !st || idx < 0 || idx >= 9) return;
    if (st->finished || st->winner || st->turn != 0) return;
    if (st->cells[idx] != TTT_EMPTY) return;

    st->cells[idx] = TTT_X;
    game_sound_eat();
    int r = ttt_result(st->cells);
    if (r) { ttt_end(g, st, r); return; }
    st->turn = 1;
    st->ai_pending = true;
    st->ai_delay = 9;                 /* ~150 ms of CPU "thinking" */
    wm_invalidate(g->win);
}

static bool ttt_on_line(const ttt_state_t *st, int idx) {
    return st && (st->line[0] == idx || st->line[1] == idx || st->line[2] == idx);
}

/* Win, block, centre, corner, side - deterministic, in that order. */
static int ttt_pick(const int cells[9], int who) {
    if (!cells) return -1;
    int board[9];
    for (int i = 0; i < 9; i++) board[i] = cells[i];
    for (int i = 0; i < 9; i++) {
        if (board[i]) continue;
        board[i] = who;
        bool wins = ttt_result(board) == who;
        board[i] = 0;
        if (wins) return i;
    }
    return -1;
}

static void ttt_ai_move(game_t *g, ttt_state_t *st) {
    if (!g || !st || st->finished) return;
    int move = ttt_pick(st->cells, TTT_O);
    if (move < 0) move = ttt_pick(st->cells, TTT_X);   /* block */
    if (move < 0 && !st->cells[4]) move = 4;        /* centre */
    if (move < 0) {
        for (int i = 0; i < 9; i++) {
            if (st->cells[i] || i == 4) continue;
            if (i == 0 || i == 2 || i == 6 || i == 8) { move = i; break; }
        }
    }
    if (move < 0) {
        for (int i = 0; i < 9; i++) if (!st->cells[i]) { move = i; break; }
    }
    if (move < 0) return;

    st->cells[move] = TTT_O;
    int r = ttt_result(st->cells);
    if (r) { ttt_end(g, st, r); return; }
    st->turn = 0;
    wm_invalidate(g->win);
}

static void ttt_tick(game_t *g) {
    ttt_state_t *st = (ttt_state_t *)(g ? g->state : NULL);
    if (!g || !st) return;
    st->pulse++;
    if (!g->over && st->finished) { ttt_reset(g, st); return; }
    if (st->ai_pending) {
        st->ai_delay--;
        if (st->ai_delay <= 0) {
            st->ai_pending = false;
            ttt_ai_move(g, st);
        }
    }
}

static void ttt_paint(game_t *g, surface_t *s, const rect_t *c) {
    ttt_state_t *st = (ttt_state_t *)(g ? g->state : NULL);
    if (!g || !st || !s || !c) return;

    surface_fill_rect(s, c, TH_SURFACE);
    ttt_layout(st, c->x, c->y, c->w, c->h);

    /* The window menu bar owns the top 24px, so a full header starts at 30;
     * when it collapses there is no room for the title and the state moves to
     * the hint line below the board. */
    char hint[64];
    if (st->header >= 40) {
        text_draw(s, font_bold(), c->x + 16, c->y + 30, "Tic-Tac-Toe", TH_TEXT_PRIMARY);

        char wins[24];
        ui_strcpy(wins, sizeof(wins), "Wins: ");
        ui_cat_num(wins, sizeof(wins), (uint64_t)st->wins, "");
        text_draw(s, font_ui(), c->x + c->w - 16 - text_width(font_ui(), wins), c->y + 33,
                  wins, TH_TEXT_SECONDARY);

        const char *state = "Your turn (X)";
        if (st->winner == TTT_X)      state = "You win!";
        else if (st->winner == TTT_O) state = "CPU wins";
        else if (st->winner == TTT_DRAW) state = "Draw";
        else if (st->turn == 1)       state = "CPU thinking";
        text_draw(s, font_ui(), c->x + 16, c->y + 50, state, TH_TEXT_SECONDARY);

        ui_strcpy(hint, sizeof(hint), "Click a cell or press 1-9 - R redeals");
    } else {
        ui_strcpy(hint, sizeof(hint), "Tic-Tac-Toe - press 1-9");
    }

    int thick = 2 + ((st->pulse / 8) & 1);
    if ((st->winner == TTT_X || st->winner == TTT_O) &&
        st->line[0] >= 0 && st->line[2] >= 0) {
        rect_t f = st->cell[st->line[0]];
        rect_t l = st->cell[st->line[2]];
        ttt_stroke(s, f.x + f.w / 2, f.y + f.h / 2,
                   l.x + l.w / 2, l.y + l.h / 2, thick + 1,
                   st->winner == TTT_X ? TH_TERM_OK : TH_BTN_CLOSE);
    }

    for (int i = 0; i < 9; i++) {
        rect_t r = st->cell[i];
        color_t fill = TH_SURFACE_ALT;
        color_t edge = TH_BORDER;
        if (ttt_on_line(st, i)) {
            fill = TH_SELECTION;
            edge = TH_ACCENT_PRIMARY;
        } else if (!st->winner && !st->cells[i] && st->turn == 0 && i == st->hover) {
            edge = TH_ACCENT_PRIMARY;
        }
        surface_rounded_fill(s, &r, 8, fill);
        surface_rounded_outline(s, &r, 8, edge, 1);

        int cx = r.x + r.w / 2, cy = r.y + r.h / 2;
        int rr = (r.w < r.h ? r.w : r.h) / 2 - 8;
        if (rr < 3) rr = 0;                /* too small for a readable mark */
        if (rr && st->cells[i] == TTT_X)      ttt_draw_x(s, cx, cy, rr, TH_ACCENT_PRIMARY);
        else if (rr && st->cells[i] == TTT_O) ttt_draw_o(s, cx, cy, rr, TH_TERM_OK);
    }

    int hy = c->y + c->h - 44;
    if (hy < c->y + 4) hy = c->y + 4;
    text_draw(s, font_ui(), c->x + 16, hy, hint, TH_TEXT_MUTED);
}

static bool ttt_event(game_t *g, const gui_event_t *e) {
    ttt_state_t *st = (ttt_state_t *)(g ? g->state : NULL);
    if (!g || !st || !e) return false;

    if (e->type == EV_MOUSE_MOVE) {
        rect_t sc;
        wm_client_screen_rect(g->win, &sc);
        ttt_refresh_rects(g, st);
        int h = ttt_cell_at(st, e->x - sc.x, e->y - sc.y);
        if (h != st->hover) { st->hover = h; wm_invalidate(g->win); }
        return false;
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        rect_t sc;
        wm_client_screen_rect(g->win, &sc);
        ttt_refresh_rects(g, st);
        int idx = ttt_cell_at(st, e->x - sc.x, e->y - sc.y);
        if (idx >= 0) { ttt_player_move(g, st, idx); return true; }
        return false;
    }

    if (e->type == EV_KEY_DOWN) {
        if (e->ascii >= '1' && e->ascii <= '9') {
            ttt_player_move(g, st, e->ascii - '1');
            return true;
        }
        if (e->ascii == 'r' || e->ascii == 'R') { ttt_reset(g, st); return true; }
    }
    return false;
}

wm_window_t *game_open_tictactoe(void) {
    wm_window_t *w = wm_create("Tic-Tac-Toe", 160, 60, 380, 460);
    if (!w) return NULL;

    game_t *g = (game_t *)kzalloc(sizeof(game_t));
    if (!g) { wm_destroy(w); return NULL; }
    ttt_state_t *st = (ttt_state_t *)kzalloc(sizeof(ttt_state_t));
    if (!st) { kfree(g); wm_destroy(w); return NULL; }

    st->turn = 0;
    st->hover = -1;
    st->line[0] = st->line[1] = st->line[2] = -1;

    g->name  = "Tic-Tac-Toe";
    g->key   = "tictactoe";
    g->score = 0;
    g->state = st;
    g->paint = ttt_paint;
    g->event = ttt_event;
    g->tick  = ttt_tick;

    game_bind(g, w);
    return w;
}
