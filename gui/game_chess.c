#include "game.h"
#include "games.h"
#include "desktop.h"
#include "theme.h"
#include "text.h"
#include "rect.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../kernel/heap.h"

/* =========================================================================
 * Chess - 8x8 chess on the Phase 5 game framework
 *
 * The player is White, the CPU is Black. A full legal-move engine (pseudo
 * legal generation + king-safety filter, no castling and no en passant) sits
 * under a depth-2 alpha-beta search with a material + piece-square eval, so
 * the CPU defends, captures and mates when it can. Pawns auto-promote to
 * queens. The session score is the material captured; the best score is
 * persisted by the framework under /nova/games/chess.hi.
 *
 * Controls: arrows move the cursor, Enter/Space picks a piece up and drops it
 * on a highlighted square, U undoes the last exchange, N starts a new game,
 * P pauses and Esc quits (framework keys).
 * ====================================================================== */

#define CHS_WHITE 0
#define CHS_BLACK 1

#define CHS_INF   1000000
#define CHS_MATE  100000
#define CHS_DEPTH 2

typedef struct chess chess_t;

/* piece values, indexed by 'P','N','B','R','Q','K' offsets via chs_value() */
static const int chs_val_piece[6] = { 100, 320, 330, 500, 900, 0 };

typedef struct {
    uint8_t from, to;
    char    promo;      /* 0, or the promoted-to piece letter          */
    char    piece;      /* the moving piece (for undo)                 */
    char    captured;   /* 0, or the piece taken on `to`               */
} chs_move_t;

static void chs_reset(game_t *g, chess_t *st);

typedef struct chess {
    char    board[64];           /* index = rank*8 + file, rank 0 at top   */
    int     cursor;              /* square under the cursor                */
    int     sel;                 /* selected square, -1 when none          */
    chs_move_t legal[128];
    int     legal_n;             /* legal moves from `sel` (0 when none)   */
    int     turn;                /* CHS_WHITE = player                     */
    int     status;              /* CHS_ST_* below                         */
    bool    ai_pending;
    int     ai_delay;            /* ticks of CPU "thinking" left           */
    int     score;               /* material captured by the player        */
    int     last_from, last_to;  /* last move highlight, -1 when none      */
    chs_move_t history[160];
    int     hist_n;
    int     cell, bx, by;        /* cached board geometry (client-local)   */
    int     pulse;
} chess_t;

#define CHS_ST_PLAY     0
#define CHS_ST_CHECK    1
#define CHS_ST_MATE     2
#define CHS_ST_STALE    3

/* ---- board helpers ------------------------------------------------------ */

static bool chs_white(char p) { return p >= 'A' && p <= 'Z'; }
static bool chs_black(char p) { return p >= 'a' && p <= 'z'; }
static bool chs_own(char p, int side) { return p && (side == CHS_WHITE ? chs_white(p) : chs_black(p)); }
static bool chs_foe(char p, int side) { return p && (side == CHS_WHITE ? chs_black(p) : chs_white(p)); }

static char chs_upper(char p) { return (p >= 'a' && p <= 'z') ? (char)(p - 'a' + 'A') : p; }

static int chs_value(char p) {
    switch (chs_upper(p)) {
    case 'P': return chs_val_piece[0];
    case 'N': return chs_val_piece[1];
    case 'B': return chs_val_piece[2];
    case 'R': return chs_val_piece[3];
    case 'Q': return chs_val_piece[4];
    default:  return 0;
    }
}

static int chs_king_sq(const char *b, int side) {
    char k = (side == CHS_WHITE) ? 'K' : 'k';
    for (int i = 0; i < 64; i++) if (b[i] == k) return i;
    return -1;
}

static bool chs_attacked(const char *b, int sq, int by) {
    int r = sq / 8, c = sq % 8;
    /* pawns: a white pawn on (r+1,c+-1) attacks upward; black on (r-1,..) */
    int pr = (by == CHS_WHITE) ? r + 1 : r - 1;
    char pawn = (by == CHS_WHITE) ? 'P' : 'p';
    if (pr >= 0 && pr < 8) {
        if (c > 0 && b[pr * 8 + c - 1] == pawn) return true;
        if (c < 7 && b[pr * 8 + c + 1] == pawn) return true;
    }
    /* knights */
    static const int kn[8][2] = {
        { -2, -1 }, { -2, 1 }, { -1, -2 }, { -1, 2 },
        {  1, -2 }, {  1, 2 }, {  2, -1 }, {  2, 1 },
    };
    char knight = (by == CHS_WHITE) ? 'N' : 'n';
    for (int i = 0; i < 8; i++) {
        int rr = r + kn[i][0], cc = c + kn[i][1];
        if (rr < 0 || rr > 7 || cc < 0 || cc > 7) continue;
        if (b[rr * 8 + cc] == knight) return true;
    }
    /* king */
    for (int dr = -1; dr <= 1; dr++) {
        for (int dc = -1; dc <= 1; dc++) {
            if (!dr && !dc) continue;
            int rr = r + dr, cc = c + dc;
            if (rr < 0 || rr > 7 || cc < 0 || cc > 7) continue;
            char q = b[rr * 8 + cc];
            if (q && chs_own(q, by) && chs_upper(q) == 'K') return true;
        }
    }
    /* sliders */
    static const int diag[4][2] = { { -1, -1 }, { -1, 1 }, { 1, -1 }, { 1, 1 } };
    static const int orth[4][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } };
    char bishop = (by == CHS_WHITE) ? 'B' : 'b';
    char rook   = (by == CHS_WHITE) ? 'R' : 'r';
    char queen  = (by == CHS_WHITE) ? 'Q' : 'q';
    for (int i = 0; i < 4; i++) {
        for (int d = 1; d < 8; d++) {
            int rr = r + diag[i][0] * d, cc = c + diag[i][1] * d;
            if (rr < 0 || rr > 7 || cc < 0 || cc > 7) break;
            char q = b[rr * 8 + cc];
            if (!q) continue;
            if (q == bishop || q == queen) return true;
            break;
        }
    }
    for (int i = 0; i < 4; i++) {
        for (int d = 1; d < 8; d++) {
            int rr = r + orth[i][0] * d, cc = c + orth[i][1] * d;
            if (rr < 0 || rr > 7 || cc < 0 || cc > 7) break;
            char q = b[rr * 8 + cc];
            if (!q) continue;
            if (q == rook || q == queen) return true;
            break;
        }
    }
    return false;
}

static bool chs_in_check(const char *b, int side) {
    int k = chs_king_sq(b, side);
    if (k < 0) return false;
    return chs_attacked(b, k, side == CHS_WHITE ? CHS_BLACK : CHS_WHITE);
}

static void chs_make(char *b, const chs_move_t *m) {
    b[m->to] = m->promo ? m->promo : b[m->from];
    b[m->from] = 0;
}

static void chs_unmake(char *b, const chs_move_t *m) {
    b[m->from] = m->piece;
    b[m->to]   = m->captured;
}

/* Pseudo-legal move generation for `side`; `cap` limits the list. */
static void chs_gen(const char *b, int side, chs_move_t *out, int *n, int cap) {
    int count = 0;
    for (int i = 0; i < 64 && count < cap; i++) {
        char p = b[i];
        if (!chs_own(p, side)) continue;
        int r = i / 8, c = i % 8;
        char up = chs_upper(p);

        if (up == 'P') {
            int dir  = (side == CHS_WHITE) ? -1 : 1;
            int home = (side == CHS_WHITE) ? 6 : 1;
            int last = (side == CHS_WHITE) ? 0 : 7;
            char promo = (side == CHS_WHITE) ? 'Q' : 'q';
            int r1 = r + dir;
            if (r1 >= 0 && r1 < 8 && !b[r1 * 8 + c]) {
                if (count < cap) {
                    out[count].from = (uint8_t)i; out[count].to = (uint8_t)(r1 * 8 + c);
                    out[count].promo = (r1 == last) ? promo : 0;
                    out[count].piece = p; out[count].captured = 0;
                    count++;
                }
                if (r == home) {
                    int r2 = r + dir * 2;
                    if (r2 >= 0 && r2 < 8 && !b[r2 * 8 + c] && count < cap) {
                        out[count].from = (uint8_t)i; out[count].to = (uint8_t)(r2 * 8 + c);
                        out[count].promo = 0;
                        out[count].piece = p; out[count].captured = 0;
                        count++;
                    }
                }
            }
            for (int dc = -1; dc <= 1; dc += 2) {
                int cc = c + dc;
                if (r1 < 0 || r1 > 7 || cc < 0 || cc > 7) continue;
                int to = r1 * 8 + cc;
                if (chs_foe(b[to], side) && count < cap) {
                    out[count].from = (uint8_t)i; out[count].to = (uint8_t)to;
                    out[count].promo = (r1 == last) ? promo : 0;
                    out[count].piece = p; out[count].captured = b[to];
                    count++;
                }
            }
            continue;
        }

        static const int king_d[8][2] = {
            { -1, -1 }, { -1, 0 }, { -1, 1 }, { 0, -1 },
            {  0,  1 }, {  1, -1 }, {  1, 0 }, {  1, 1 },
        };
        if (up == 'N' || up == 'K') {
            if (up == 'N') {
                static const int kn[8][2] = {
                    { -2, -1 }, { -2, 1 }, { -1, -2 }, { -1, 2 },
                    {  1, -2 }, {  1, 2 }, {  2, -1 }, {  2, 1 },
                };
                for (int k = 0; k < 8 && count < cap; k++) {
                    int rr = r + kn[k][0], cc = c + kn[k][1];
                    if (rr < 0 || rr > 7 || cc < 0 || cc > 7) continue;
                    int to = rr * 8 + cc;
                    if (chs_own(b[to], side)) continue;
                    out[count].from = (uint8_t)i; out[count].to = (uint8_t)to;
                    out[count].promo = 0; out[count].piece = p;
                    out[count].captured = b[to];
                    count++;
                }
            } else {
                for (int k = 0; k < 8 && count < cap; k++) {
                    int rr = r + king_d[k][0], cc = c + king_d[k][1];
                    if (rr < 0 || rr > 7 || cc < 0 || cc > 7) continue;
                    int to = rr * 8 + cc;
                    if (chs_own(b[to], side)) continue;
                    out[count].from = (uint8_t)i; out[count].to = (uint8_t)to;
                    out[count].promo = 0; out[count].piece = p;
                    out[count].captured = b[to];
                    count++;
                }
            }
            continue;
        }

        static const int diag[4][2] = { { -1, -1 }, { -1, 1 }, { 1, -1 }, { 1, 1 } };
        static const int orth[4][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } };
        if (up == 'B' || up == 'R' || up == 'Q') {
            int nd = (up == 'Q') ? 8 : 4;
            const int (*dirs)[2] = (up == 'R') ? orth : diag;
            for (int k = 0; k < nd && count < cap; k++) {
                for (int d = 1; d < 8; d++) {
                    int rr = r + dirs[k][0] * d, cc = c + dirs[k][1] * d;
                    if (rr < 0 || rr > 7 || cc < 0 || cc > 7) break;
                    int to = rr * 8 + cc;
                    if (b[to]) {
                        if (chs_foe(b[to], side) && count < cap) {
                            out[count].from = (uint8_t)i; out[count].to = (uint8_t)to;
                            out[count].promo = 0; out[count].piece = p;
                            out[count].captured = b[to];
                            count++;
                        }
                        break;
                    }
                    if (count < cap) {
                        out[count].from = (uint8_t)i; out[count].to = (uint8_t)to;
                        out[count].promo = 0; out[count].piece = p;
                        out[count].captured = 0;
                        count++;
                    }
                }
            }
            continue;
        }
    }
    *n = count;
}

/* Legal moves only: generated pseudo-legally, filtered by king safety. The
 * board is temporarily made/unmade for the safety test, so it is mutable. */
static void chs_gen_legal(char *b, int side, chs_move_t *out, int *n, int cap) {
    chs_move_t tmp[128];
    int total = 0;
    chs_gen(b, side, tmp, &total, 128);
    int k = 0;
    for (int i = 0; i < total && k < cap; i++) {
        chs_make(b, &tmp[i]);
        bool safe = !chs_in_check(b, side);
        chs_unmake(b, &tmp[i]);
        if (!safe) continue;
        out[k++] = tmp[i];
    }
    *n = k;
}

static void chs_legal_from(char *b, int side, int from,
                           chs_move_t *out, int *n, int cap) {
    chs_move_t all[128];
    int total = 0;
    chs_gen_legal(b, side, all, &total, 128);
    int k = 0;
    for (int i = 0; i < total && k < cap; i++)
        if (all[i].from == from) out[k++] = all[i];
    *n = k;
}

/* ---- evaluation --------------------------------------------------------- */

static int chs_pst(char p, int sq) {
    int r = sq / 8, c = sq % 8;
    int center = 3 - (r < 4 ? r : 7 - r) + 3 - (c < 4 ? c : 7 - c);
    if (center < 0) center = 0;
    switch (chs_upper(p)) {
    case 'N': return center * 4;
    case 'B': return center * 3;
    case 'P': {
        int adv = (chs_white(p)) ? (6 - r) : (r - 1);
        return adv * 2 + center;
    }
    default:  return 0;
    }
}

/* Material + position from White's point of view. */
static int chs_eval(const char *b) {
    int s = 0;
    for (int i = 0; i < 64; i++) {
        char p = b[i];
        if (!p) continue;
        int v = chs_value(p) + chs_pst(p, i);
        s += chs_white(p) ? v : -v;
    }
    return s;
}

/* Negamax + alpha-beta. Returns the score for the side to move. */
static int chs_search(char *b, int side, int depth, int alpha, int beta, int ply) {
    chs_move_t list[128];
    int n = 0;
    chs_gen_legal(b, side, list, &n, 128);
    if (n == 0) {
        if (chs_in_check(b, side)) return -(CHS_MATE - ply);
        return 0;                                  /* stalemate */
    }
    if (depth <= 0) {
        int e = chs_eval(b);
        return (side == CHS_WHITE) ? e : -e;
    }
    /* captures first: cheap ordering that prunes hard in alpha-beta */
    for (int i = 1; i < n; i++) {
        chs_move_t key = list[i];
        int j = i - 1;
        while (j >= 0 && chs_value(list[j].captured) < chs_value(key.captured)) {
            list[j + 1] = list[j];
            j--;
        }
        list[j + 1] = key;
    }
    int best = -CHS_INF;
    for (int i = 0; i < n; i++) {
        chs_make(b, &list[i]);
        int v = -chs_search(b, side == CHS_WHITE ? CHS_BLACK : CHS_WHITE,
                            depth - 1, -beta, -alpha, ply + 1);
        chs_unmake(b, &list[i]);
        if (v > best) best = v;
        if (best > alpha) alpha = best;
        if (alpha >= beta) break;
    }
    return best;
}

static void chs_ai_move(game_t *g, chess_t *st);

/* Game > New / F2 hook: rebuild the board and zero the session score. */
static void chess_reset_hook(game_t *g) {
    chess_t *st = g ? g->state : NULL;
    if (!st) return;
    chs_reset(g, st);
    g->score = 0;
}

/* ---- status ------------------------------------------------------------- */

static void chs_update_status(chess_t *st) {
    chs_move_t list[128];
    int n = 0;
    chs_gen_legal(st->board, st->turn, list, &n, 128);
    bool check = chs_in_check(st->board, st->turn);
    if (n == 0) st->status = check ? CHS_ST_MATE : CHS_ST_STALE;
    else        st->status = check ? CHS_ST_CHECK : CHS_ST_PLAY;
}

/* ---- moves -------------------------------------------------------------- */

static void chs_start_pos(char *b) {
    const char *back = "RNBQKBNR";
    const char *pawn = "PPPPPPPP";
    for (int c = 0; c < 8; c++) {
        b[c]          = back[c];
        b[8 + c]      = pawn[c];
        b[48 + c]     = (char)(pawn[c] + ('a' - 'A'));
        b[56 + c]     = (char)(back[c] + ('a' - 'A'));
    }
    for (int r = 2; r < 6; r++)
        for (int c = 0; c < 8; c++) b[r * 8 + c] = 0;
}

static void chs_reset(game_t *g, chess_t *st) {
    chs_start_pos(st->board);
    st->cursor   = 8 * 6 + 4;         /* e2 */
    st->sel      = -1;
    st->legal_n  = 0;
    st->turn     = CHS_WHITE;
    st->status   = CHS_ST_PLAY;
    st->ai_pending = false;
    st->score    = 0;
    st->last_from = st->last_to = -1;
    st->hist_n   = 0;
    if (g) { g->over = false; g->paused = false; wm_invalidate(g->win); }
}

static void chs_undo(game_t *g, chess_t *st) {
    if (!st->hist_n) return;
    /* rewind until it is the player's turn again (pop the CPU reply too) */
    do {
        st->hist_n--;
        chs_unmake(st->board, &st->history[st->hist_n]);
        if (st->history[st->hist_n].captured)
            st->score -= chs_value(st->history[st->hist_n].captured);
        st->turn = (st->turn == CHS_WHITE) ? CHS_BLACK : CHS_WHITE;
    } while (st->turn != CHS_WHITE && st->hist_n);
    st->sel = -1;
    st->legal_n = 0;
    st->last_from = st->last_to = -1;
    st->ai_pending = false;
    if (g) { g->over = false; wm_invalidate(g->win); }
    chs_update_status(st);
}

static void chs_apply(game_t *g, chess_t *st, const chs_move_t *m) {
    if (st->hist_n < (int)(sizeof(st->history) / sizeof(st->history[0])))
        st->history[st->hist_n++] = *m;
    if (m->captured && chs_white(m->piece)) st->score += chs_value(m->captured);

    chs_make(st->board, m);
    st->last_from = m->from;
    st->last_to   = m->to;
    st->sel = -1;
    st->legal_n = 0;
    st->turn = (st->turn == CHS_WHITE) ? CHS_BLACK : CHS_WHITE;

    bool was_player = chs_white(m->piece);
    if (was_player) game_sound_eat();
    else             game_sound_die();

    chs_update_status(st);
    if (st->status == CHS_ST_MATE) {
        g->over = true;
        game_new_score(g, st->score);
        game_sound_win();
    } else if (st->status == CHS_ST_STALE) {
        g->over = true;
        game_new_score(g, st->score);
        game_sound_hit();
    } else if (st->turn == CHS_BLACK) {
        st->ai_pending = true;
        st->ai_delay = 12;            /* ~200 ms of CPU "thinking" */
    }
    wm_invalidate(g->win);
}

static const chs_move_t *chs_find_move(const chess_t *st, int from, int to) {
    for (int i = 0; i < st->legal_n; i++)
        if (st->legal[i].from == from && st->legal[i].to == to) return &st->legal[i];
    return NULL;
}

/* Player picks up / drops a piece. */
static void chs_select(game_t *g, chess_t *st, int sq) {
    if (g->over) return;
    if (st->sel >= 0) {
        if (sq == st->sel) { st->sel = -1; st->legal_n = 0; wm_invalidate(g->win); return; }
        const chs_move_t *m = chs_find_move(st, st->sel, sq);
        if (m) {
            chs_move_t mv = *m;
            chs_apply(g, st, &mv);
            return;
        }
        if (chs_own(st->board[sq], CHS_WHITE)) {
            st->sel = sq;
            chs_legal_from(st->board, CHS_WHITE, sq, st->legal, &st->legal_n, 128);
            wm_invalidate(g->win);
            return;
        }
        st->sel = -1;
        st->legal_n = 0;
        wm_invalidate(g->win);
        return;
    }
    if (chs_own(st->board[sq], CHS_WHITE)) {
        st->sel = sq;
        chs_legal_from(st->board, CHS_WHITE, sq, st->legal, &st->legal_n, 128);
        kprintf("[GAME] chess: selected %d legal=%d\n", sq, st->legal_n);
        wm_invalidate(g->win);
    }
}

static void chs_ai_move(game_t *g, chess_t *st) {
    chs_move_t list[128];
    int n = 0;
    chs_gen_legal(st->board, CHS_BLACK, list, &n, 128);
    if (!n) return;

    int best_i = 0, best_v = -CHS_INF;
    for (int i = 0; i < n; i++) {
        chs_make(st->board, &list[i]);
        int v = -chs_search(st->board, CHS_WHITE, CHS_DEPTH - 1, -CHS_INF, CHS_INF, 1);
        chs_unmake(st->board, &list[i]);
        if (v > best_v) { best_v = v; best_i = i; }
    }
    chs_move_t mv = list[best_i];
    chs_apply(g, st, &mv);
}

/* ---- geometry ----------------------------------------------------------- */

static void chs_geom(const rect_t *c, chess_t *st) {
    int top    = WM_MENUBAR_H + 34;
    int bottom = c->h - 28;
    int avail_h = bottom - top - 30;    /* hint row under the board */
    int avail_w = c->w - 24;
    if (avail_h < 0) avail_h = 0;
    if (avail_w < 0) avail_w = 0;
    int cell = avail_w < avail_h ? avail_w : avail_h;
    cell /= 8;
    if (cell < 12) cell = 12;
    if (cell > 64) cell = 64;
    st->cell = cell;
    st->bx   = c->x + (c->w - cell * 8) / 2;
    st->by   = c->y + top + (avail_h - cell * 8) / 2;
}

static rect_t chs_sq_rect(const chess_t *st, int sq) {
    int r = sq / 8, c = sq % 8;
    return rect_make(st->bx + c * st->cell, st->by + r * st->cell,
                     st->cell, st->cell);
}

static rect_t chs_clip(const rect_t *c, rect_t r) {
    int right = c->x + c->w, bottom = c->y + c->h;
    if (r.x < c->x) { r.w += r.x - c->x; r.x = c->x; }
    if (r.y < c->y) { r.h += r.y - c->y; r.y = c->y; }
    if (r.x + r.w > right)  r.w = right - r.x;
    if (r.y + r.h > bottom) r.h = bottom - r.y;
    if (r.w <= 0 || r.h <= 0) return rect_make(0, 0, 0, 0);
    return r;
}

static void chs_fill(surface_t *s, const rect_t *c, rect_t r, color_t col) {
    r = chs_clip(c, r);
    if (r.w > 0 && r.h > 0) surface_fill_rect(s, &r, col);
}

static void chs_round(surface_t *s, const rect_t *c, rect_t r, int rad, color_t col) {
    r = chs_clip(c, r);
    if (r.w > 0 && r.h > 0) surface_rounded_fill(s, &r, rad, col);
}

static void chs_ring(surface_t *s, const rect_t *c, rect_t r, int rad, color_t col, int t) {
    r = chs_clip(c, r);
    if (r.w > 0 && r.h > 0) surface_rounded_outline(s, &r, rad, col, t);
}

/* ---- paint -------------------------------------------------------------- */

static const color_t CHS_LIGHT_SQ = RGB(0xB9, 0xC3, 0xD1);
static const color_t CHS_DARK_SQ  = RGB(0x4C, 0x58, 0x68);
static const color_t CHS_WHITE_PC = RGB(0xF4, 0xF6, 0xF9);
static const color_t CHS_BLACK_PC = RGB(0x1E, 0x23, 0x2B);

static void chess_paint(game_t *g, surface_t *s, const rect_t *c) {
    chess_t *st = g ? g->state : NULL;
    if (!st || !s || !c) return;
    kprintf("[GAME] chess: paint %dx%d\n", c->w, c->h);
    if (st->status == CHS_ST_MATE || st->status == CHS_ST_STALE) {
        if (!g->over) chs_reset(g, st);
    }

    chs_geom(c, st);
    surface_fill_rect(s, c, TH_SURFACE);

    /* header */
    text_draw(s, font_bold(), c->x + 16, c->y + WM_MENUBAR_H + 6, "Chess",
              TH_TEXT_PRIMARY);
    const char *state;
    switch (st->status) {
    case CHS_ST_CHECK: state = (st->turn == CHS_WHITE) ? "Check - your move"
                                                       : "Check - CPU is in check";
        break;
    case CHS_ST_MATE:  state = (st->turn == CHS_WHITE) ? "Checkmate - you lose"
                                                       : "Checkmate - you win!";
        break;
    case CHS_ST_STALE: state = "Stalemate - draw"; break;
    default:           state = (st->turn == CHS_WHITE) ? "White to move"
                                                       : "Black thinking";
        break;
    }
    color_t scol = (st->status == CHS_ST_MATE && st->turn == CHS_BLACK) ? TH_BTN_MAX
                 : (st->status == CHS_ST_MATE) ? TH_BTN_CLOSE
                 : (st->status == CHS_ST_CHECK) ? TH_BTN_MIN
                 : TH_TEXT_SECONDARY;
    text_draw(s, font_ui(), c->x + 16, c->y + WM_MENUBAR_H + 6, "       ",
              TH_TEXT_SECONDARY);
    text_draw(s, font_ui(), c->x + 16, c->y + WM_MENUBAR_H + 6, state, scol);

    /* board panel */
    rect_t panel = rect_make(st->bx - 6, st->by - 6, st->cell * 8 + 12,
                             st->cell * 8 + 12);
    chs_round(s, c, panel, 10, TH_SURFACE_ALT);
    chs_ring(s, c, panel, 10, TH_BORDER, 1);

    for (int sq = 0; sq < 64; sq++) {
        int r = sq / 8, col = sq % 8;
        rect_t q = chs_sq_rect(st, sq);
        color_t base = ((r + col) & 1) ? CHS_DARK_SQ : CHS_LIGHT_SQ;
        chs_fill(s, c, q, base);

        if (sq == st->last_from || sq == st->last_to)
            chs_ring(s, c, q, 4, TH_BTN_MIN, 1);
        if (st->sel >= 0 && sq == st->sel)
            chs_fill(s, c, q, TH_SELECTION);
        if (sq == st->cursor && !g->over)
            chs_ring(s, c, q, 4, TH_ACCENT_PRIMARY, 2);
        if (st->status == CHS_ST_CHECK || st->status == CHS_ST_MATE) {
            int ks = chs_king_sq(st->board, st->turn);
            if (ks == sq) chs_fill(s, c, q, TH_BTN_CLOSE);
        }
    }

    /* legal-move markers for the selected piece */
    for (int i = 0; i < st->legal_n; i++) {
        rect_t q = chs_sq_rect(st, st->legal[i].to);
        if (st->legal[i].captured) {
            chs_ring(s, c, q, 4, TH_BTN_MIN, 3);
        } else {
            int d = st->cell / 5;
            if (d < 4) d = 4;
            if (d > 12) d = 12;
            rect_t dot = rect_make(q.x + q.w / 2 - d / 2, q.y + q.h / 2 - d / 2, d, d);
            chs_round(s, c, dot, d / 2, TH_BTN_MAX);
        }
    }

    /* pieces as letter chips */
    for (int sq = 0; sq < 64; sq++) {
        char p = st->board[sq];
        if (!p) continue;
        rect_t q = chs_sq_rect(st, sq);
        int inset = st->cell / 8;
        if (inset < 2) inset = 2;
        rect_t chip = rect_make(q.x + inset, q.y + inset,
                                q.w - inset * 2, q.h - inset * 2);
        bool white = chs_white(p);
        int rad = (q.w < q.h ? q.w : q.h) / 5;
        if (rad < 3) rad = 3;
        chs_round(s, c, chip, rad, white ? CHS_WHITE_PC : CHS_BLACK_PC);
        chs_ring(s, c, chip, rad, white ? TH_BORDER : TH_TEXT_PRIMARY, 1);

        char label[2] = { chs_upper(p), 0 };
        const baked_font_t *f = font_bold();
        if (chip.w > 12 && chip.h > 12) {
            text_draw(s, f,
                      chip.x + (chip.w - text_width(f, label)) / 2,
                      chip.y + (chip.h - text_height(f)) / 2,
                      label, white ? TH_SHADOW : TH_TEXT_PRIMARY);
        }
    }

    /* hint line */
    const char *hint;
    if (g->over) hint = "Game over - Space for a new game";
    else if (st->sel >= 0) hint = "Enter drops, arrows move, Enter again cancels";
    else hint = "Arrows move - Enter picks up - U undo - N new";
    text_draw(s, font_ui(), c->x + 16, c->y + c->h - 44, hint, TH_TEXT_MUTED);
}

/* ---- events ------------------------------------------------------------- */

static bool chess_event(game_t *g, const gui_event_t *e) {
    chess_t *st = g ? g->state : NULL;
    if (!st || !g->win || !e) return false;
    if (e->type == EV_KEY_DOWN)
        kprintf("[GAME] chess: key kc=0x%x ascii=%d cur=%d sel=%d\n",
                e->keycode, (int)e->ascii, st->cursor, st->sel);

    if (e->type == EV_KEY_DOWN) {
        if (g->over) return false;      /* framework restarts on Space */
        int cur = st->cursor, r = cur / 8, c = cur % 8;
        bool moved = false;
        if (e->keycode == GUIKEY_LEFT  && c > 0) { st->cursor--; moved = true; }
        if (e->keycode == GUIKEY_RIGHT && c < 7) { st->cursor++; moved = true; }
        if (e->keycode == GUIKEY_UP    && r > 0) { st->cursor -= 8; moved = true; }
        if (e->keycode == GUIKEY_DOWN  && r < 7) { st->cursor += 8; moved = true; }
        if (moved) { wm_invalidate(g->win); return true; }

        if (e->keycode == GUIKEY_ENTER || e->ascii == ' ' ||
            e->keycode == GUIKEY_SPACE) {
            chs_select(g, st, st->cursor);
            return true;
        }
        if (e->ascii == 'u' || e->ascii == 'U') { chs_undo(g, st); return true; }
        if (e->ascii == 'n' || e->ascii == 'N') {
            chs_reset(g, st);
            g->score = 0;
            wm_invalidate(g->win);
            return true;
        }
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        rect_t sc;
        wm_client_screen_rect(g->win, &sc);
        int lx = e->x - sc.x, ly = e->y - sc.y;
        rect_t local = rect_make(0, 0, sc.w, sc.h);
        chess_t tmp = *st;
        chs_geom(&local, &tmp);
        int sq = -1;
        if (lx >= tmp.bx && ly >= tmp.by) {
            int c = (lx - tmp.bx) / tmp.cell, r = (ly - tmp.by) / tmp.cell;
            if (c >= 0 && c < 8 && r >= 0 && r < 8) sq = r * 8 + c;
        }
        if (sq >= 0 && !g->over) {
            st->cursor = sq;
            chs_select(g, st, sq);
            return true;
        }
    }
    return false;
}

/* ---- tick --------------------------------------------------------------- */

static void chess_tick(game_t *g) {
    chess_t *st = g ? g->state : NULL;
    if (!g || !st) return;
    st->pulse++;
    if (st->ai_pending) {
        st->ai_delay--;
        if (st->ai_delay <= 0) {
            st->ai_pending = false;
            chs_ai_move(g, st);
        }
    }
}

/* ---- opener ------------------------------------------------------------- */

wm_window_t *game_open_chess(void) {
    kprintf("[GAME] chess: opening\n");
    wm_window_t *w = wm_create("Chess", 210, 40, 460, 580);
    if (!w) { kprintf("[GAME] chess: wm_create failed\n"); return NULL; }
    kprintf("[GAME] chess: window created\n");

    game_t  *g  = (game_t *)kzalloc(sizeof(game_t));
    chess_t *st = (chess_t *)kzalloc(sizeof(chess_t));
    if (!g || !st) {
        kfree(g);
        kfree(st);
        wm_destroy(w);
        return NULL;
    }

    chs_start_pos(st->board);
    st->cursor   = 8 * 6 + 4;
    st->sel      = -1;
    st->last_from = st->last_to = -1;
    kprintf("[GAME] chess: state ready\n");

    g->name  = "Chess";
    g->key   = "chess";
    g->state = st;
    g->paint = chess_paint;
    g->event = chess_event;
    g->tick  = chess_tick;
    g->reset = chess_reset_hook;

    game_bind(g, w);
    kprintf("[GAME] chess: bound, opening done\n");
    return w;
}