#include "game.h"
#include "games.h"
#include "theme.h"
#include "text.h"
#include "../lib/string.h"
#include "../kernel/heap.h"

/* =========================================================================
 * Tetris — 10x20 well, the seven tetrominoes, wall-kick-free rotation with
 * collision rejection, soft drop (Down), hard drop (Space), line clears
 * scored 1/2/3/4 = 100/300/500/800. Gravity starts at one row per 500ms at
 * level 1 and gets 45ms faster per level (level = 1 + lines/10). The shared
 * framework draws the score strip on the bottom 28px of the client, handles
 * P/Esc and the Space/Enter restart, so the board stays above that strip.
 * ====================================================================== */

#define TET_COLS   10
#define TET_ROWS   20
#define TET_PIECES 7
#define TET_HDR    26          /* header strip above the board */

/* Pieces as 4x4 row-major bitmasks. O is a fixed square: rotating it would
 * only translate the mask, so rotation is a no-op for that piece. */
static const uint16_t tet_masks[TET_PIECES] = {
    0x00F0,   /* I  .... #### ....  */
    0x0066,   /* O  .##. .##. ....  */
    0x0072,   /* T  .#.. ###. ....  */
    0x0036,   /* S  .##. ##.. ....  */
    0x0063,   /* Z  ##.. .##. ....  */
    0x00F1,   /* J  #... ###. ....  */
    0x00F8,   /* L  ..#. ###. ....  */
};

/* Per-piece colours, resolved from the theme at paint time (the tokens read
 * the live palette, so a baked table could not follow a theme switch). */
static color_t tet_color(int piece) {
    switch (piece) {
    case 0:  return TH_ACCENT_PRIMARY;       /* I */
    case 1:  return TH_TERM_WARN;            /* O */
    case 2:  return RGB(0x8B, 0x5C, 0xF6);   /* T */
    case 3:  return TH_TERM_OK;              /* S */
    case 4:  return TH_TERM_ERR;             /* Z */
    case 5:  return RGB(0x3B, 0x82, 0xF6);   /* J */
    default: return RGB(0xF5, 0x9E, 0x2B);   /* L */
    }
}

static const int tet_line_score[5] = { 0, 100, 300, 500, 800 };

static uint16_t tet_rots[TET_PIECES][4];
static bool     tet_rots_ready;

typedef struct {
    uint8_t      cell[TET_ROWS][TET_COLS];  /* 0 empty, else piece + 1 */
    game_clock_t clk;
    uint8_t      cur, next;
    int          rot, px, py;
    int          grav_ms;
    int          level, lines;
    uint32_t     rng;
    int          score;                    /* mirror of g->score */
    bool         dead;
    game_t      *g;
} tetris_t;

/* ---- helpers ------------------------------------------------------------ */

static uint16_t tet_rot_cw(uint16_t m) {
    uint16_t out = 0;
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            if (m & (uint16_t)(1u << ((3 - c) * 4 + r)))
                out |= (uint16_t)(1u << (r * 4 + c));
        }
    }
    return out;
}

static void tet_rots_init(void) {
    for (int p = 0; p < TET_PIECES; p++) {
        tet_rots[p][0] = tet_masks[p];
        for (int k = 1; k < 4; k++)
            tet_rots[p][k] = tet_rot_cw(tet_rots[p][k - 1]);
    }
    tet_rots_ready = true;
}

static uint32_t tet_rand(tetris_t *t) {
    t->rng = t->rng * 1103515245u + 12345u;
    return (t->rng >> 16) & 0x7fffu;
}

/* Piece (with rotation `rot`) placed at board cell (px,py): out of the well or
 * overlapping a locked cell?
 * Cells above the ceiling (py < 0) are accepted; locked pieces are clamped. */
static bool tet_hit(const tetris_t *t, int piece, int rot, int px, int py) {
    uint16_t m = tet_rots[piece][rot & 3];
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            if (!(m & (uint16_t)(1u << (r * 4 + c)))) continue;
            int bx = px + c, by = py + r;
            if (bx < 0 || bx >= TET_COLS || by >= TET_ROWS) return true;
            if (by >= 0 && t->cell[by][bx]) return true;
        }
    }
    return false;
}

static void tet_lock(tetris_t *t) {
    uint16_t m = tet_rots[t->cur][t->rot & 3];
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            if (!(m & (uint16_t)(1u << (r * 4 + c)))) continue;
            int bx = t->px + c, by = t->py + r;
            if (bx >= 0 && bx < TET_COLS && by >= 0 && by < TET_ROWS)
                t->cell[by][bx] = (uint8_t)(t->cur + 1);
        }
    }
}

static int tet_clear(tetris_t *t) {
    int cleared = 0;
    for (int r = TET_ROWS - 1; r >= 0; r--) {
        bool full = true;
        for (int c = 0; c < TET_COLS; c++) {
            if (!t->cell[r][c]) { full = false; break; }
        }
        if (!full) continue;
        for (int y = r; y > 0; y--) {
            for (int c = 0; c < TET_COLS; c++)
                t->cell[y][c] = t->cell[y - 1][c];
        }
        for (int c = 0; c < TET_COLS; c++) t->cell[0][c] = 0;
        cleared++;
        r++;                    /* the row pulled down may be full too */
    }
    if (cleared > 0) {
        t->lines += cleared;
        t->level = 1 + t->lines / 10;
    }
    return cleared;
}

static void tet_spawn(tetris_t *t) {
    t->cur = t->next;
    t->next = (uint8_t)(tet_rand(t) % TET_PIECES);
    t->rot = 0;
    t->px = (TET_COLS - 4) / 2;
    t->py = 0;
    t->grav_ms = 0;
    if (tet_hit(t, t->cur, 0, t->px, t->py)) {
        t->dead = true;
        t->g->over = true;
        game_sound_die();
    }
}

static void tet_place(tetris_t *t) {
    tet_lock(t);
    int cleared = tet_clear(t);
    if (cleared > 0) {
        game_new_score(t->g, t->g->score + tet_line_score[cleared]);
        t->score = t->g->score;
        game_sound_eat();
    } else {
        game_sound_hit();
    }
    tet_spawn(t);
}

static void tet_reset(tetris_t *t) {
    memset(t->cell, 0, sizeof(t->cell));
    t->lines = 0;
    t->level = 1;
    t->grav_ms = 0;
    t->dead = false;
    t->score = 0;
    t->g->score = 0;
    t->rng = timer_get_ms() * 2654435761u + 12345u;
    t->next = (uint8_t)(tet_rand(t) % TET_PIECES);
    tet_spawn(t);
}

/* The framework restarts (Space/Enter after over, Game > New) without telling
 * the game: a dead board whose `over` flag was cleared, or a score that was
 * rewound behind our mirror, both mean "start over". */
static void tet_tick(game_t *g) {
    tetris_t *t = (tetris_t *)g->state;
    if (!t) return;
    if (t->dead && !g->over) { tet_reset(t); return; }
    if (g->score != t->score) { tet_reset(t); return; }
    if (t->dead) return;

    int interval = 500 - (t->level - 1) * 45;
    if (interval < 80) interval = 80;
    t->grav_ms += game_clock_steps(&t->clk) * GAME_STEP_MS;
    while (t->grav_ms >= interval) {
        t->grav_ms -= interval;
        if (!tet_hit(t, t->cur, t->rot, t->px, t->py + 1)) {
            t->py++;
        } else {
            tet_place(t);
            break;
        }
    }
}

static bool tet_event(game_t *g, const gui_event_t *e) {
    tetris_t *t = (tetris_t *)g->state;
    if (!t || e->type != EV_KEY_DOWN) return false;
    if (g->paused || t->dead) return false;

    switch (e->keycode) {
    case GUIKEY_LEFT:
        if (!tet_hit(t, t->cur, t->rot, t->px - 1, t->py)) t->px--;
        return true;
    case GUIKEY_RIGHT:
        if (!tet_hit(t, t->cur, t->rot, t->px + 1, t->py)) t->px++;
        return true;
    case GUIKEY_DOWN:
        if (!tet_hit(t, t->cur, t->rot, t->px, t->py + 1)) t->py++;
        else tet_place(t);
        return true;
    case GUIKEY_UP:
        if (t->cur != 1) {
            int nr = (t->rot + 1) & 3;
            if (!tet_hit(t, t->cur, nr, t->px, t->py)) t->rot = nr;
        }
        return true;
    case GUIKEY_SPACE:
        while (!tet_hit(t, t->cur, t->rot, t->px, t->py + 1)) t->py++;
        tet_place(t);
        return true;
    default:
        return false;
    }
}

/* ---- painting ----------------------------------------------------------- */

static int tet_itoa(char *buf, int v) {
    char tmp[12];
    int n = 0, m = 0;
    if (v < 0) v = 0;
    if (v == 0) tmp[m++] = '0';
    while (v > 0 && m < 11) { tmp[m++] = (char)('0' + v % 10); v /= 10; }
    while (m > 0) buf[n++] = tmp[--m];
    buf[n] = '\0';
    return n;
}

static void tet_overlay(surface_t *s, int cx, int cy,
                        const char *title, const char *sub) {
    int w = text_width(font_bold(), title) + 40;
    if (sub) {
        int sw = text_width(font_ui(), sub) + 40;
        if (sw > w) w = sw;
    }
    if (w < 150) w = 150;
    int h = sub ? 62 : 44;
    rect_t pan = { cx - w / 2, cy - h / 2, w, h };
    surface_rounded_fill(s, &pan, 8, TH_SURFACE);
    surface_rounded_outline(s, &pan, 8, TH_BORDER, 2);
    int tw = text_width(font_bold(), title);
    text_draw(s, font_bold(), pan.x + (w - tw) / 2, pan.y + 10, title,
              TH_TEXT_PRIMARY);
    if (sub) {
        int sw = text_width(font_ui(), sub);
        text_draw(s, font_ui(), pan.x + (w - sw) / 2, pan.y + 34, sub,
                  TH_TEXT_MUTED);
    }
}

static void tet_paint(game_t *g, surface_t *s, const rect_t *c) {
    tetris_t *t = (tetris_t *)g->state;
    if (!t) return;

    int play_h = c->h - 28;
    if (play_h < 40) play_h = 40;
    rect_t view = { c->x, c->y, c->w, play_h };
    surface_fill_rect(s, &view, TH_SURFACE);

    int avail_h = play_h - TET_HDR;
    int cell = avail_h / TET_ROWS;
    if (c->w / TET_COLS < cell) cell = c->w / TET_COLS;
    if (cell < 6) {
        text_draw(s, font_ui(), c->x + 12, c->y + 12,
                  "Enlarge the window to play", TH_TEXT_MUTED);
        return;
    }

    int bw = cell * TET_COLS;
    int bh = cell * TET_ROWS;
    int inset = cell / 6 + 1;
    int cs = cell - inset * 2;
    int rad = cs / 3;

    /* Board plus next-piece panel, centered as one group. */
    int pw = cell * 4 + 12;
    int group_w = bw + 12 + pw;
    if (group_w > c->w) { pw = 0; group_w = bw; }
    int gx = c->x + (c->w - group_w) / 2;
    if (gx < c->x) gx = c->x;
    int board_y = c->y + TET_HDR + (avail_h - bh) / 2;

    char buf[32];
    int n = 6;
    memcpy(buf, "LEVEL ", 6);
    tet_itoa(buf + n, t->level);
    text_draw(s, font_ui(), c->x + 10, c->y + 6, buf, TH_TEXT_SECONDARY);
    memcpy(buf, "LINES ", 6);
    tet_itoa(buf + n, t->lines);
    int lw = text_width(font_ui(), buf);
    text_draw(s, font_ui(), c->x + c->w - 10 - lw, c->y + 6, buf,
              TH_TEXT_SECONDARY);

    rect_t board = { gx, board_y, bw, bh };
    surface_rounded_fill(s, &board, 5, TH_SURFACE_ALT);
    surface_rounded_outline(s, &board, 5, TH_BORDER, 1);

    /* Empty wells + locked cells. */
    for (int r = 0; r < TET_ROWS; r++) {
        for (int col = 0; col < TET_COLS; col++) {
            rect_t q = { gx + col * cell + inset, board_y + r * cell + inset,
                         cs, cs };
            uint8_t v = t->cell[r][col];
            surface_rounded_fill(s, &q, rad, v ? tet_color(v - 1) : TH_SURFACE);
        }
    }

    if (!t->dead) {
        uint16_t m = tet_rots[t->cur][t->rot & 3];

        /* Ghost of the landing position. */
        int gy = t->py;
        while (!tet_hit(t, t->cur, t->rot, t->px, gy + 1)) gy++;
        if (gy != t->py) {
            for (int r = 0; r < 4; r++) {
                for (int col = 0; col < 4; col++) {
                    if (!(m & (uint16_t)(1u << (r * 4 + col)))) continue;
                    rect_t q = { gx + (t->px + col) * cell + inset,
                                 board_y + (gy + r) * cell + inset, cs, cs };
                    surface_rounded_outline(s, &q, rad, TH_TEXT_MUTED, 1);
                }
            }
        }

        /* Active piece. */
        for (int r = 0; r < 4; r++) {
            for (int col = 0; col < 4; col++) {
                if (!(m & (uint16_t)(1u << (r * 4 + col)))) continue;
                rect_t q = { gx + (t->px + col) * cell + inset,
                             board_y + (t->py + r) * cell + inset, cs, cs };
                surface_rounded_fill(s, &q, rad, tet_color(t->cur));
            }
        }
    }

    if (pw > 0) {
        rect_t pan = { gx + bw + 12, board_y, pw, bh };
        surface_rounded_fill(s, &pan, 6, TH_SURFACE_ALT);
        surface_rounded_outline(s, &pan, 6, TH_BORDER, 1);
        int nw = text_width(font_ui(), "NEXT");
        text_draw(s, font_ui(), pan.x + (pw - nw) / 2, pan.y + 10, "NEXT",
                  TH_TEXT_MUTED);

        uint16_t m = tet_rots[t->next][0];
        int minc = 4, minr = 4, maxc = -1, maxr = -1;
        for (int r = 0; r < 4; r++) {
            for (int col = 0; col < 4; col++) {
                if (!(m & (uint16_t)(1u << (r * 4 + col)))) continue;
                if (col < minc) minc = col;
                if (col > maxc) maxc = col;
                if (r < minr) minr = r;
                if (r > maxr) maxr = r;
            }
        }
        int mcell = cs + 2;
        int mw = (maxc - minc + 1) * mcell;
        int mh = (maxr - minr + 1) * mcell;
        int mx = pan.x + (pw - mw) / 2;
        int my = pan.y + (pan.h - mh) / 2;
        for (int r = 0; r < 4; r++) {
            for (int col = 0; col < 4; col++) {
                if (!(m & (uint16_t)(1u << (r * 4 + col)))) continue;
                rect_t q = { mx + (col - minc) * mcell,
                             my + (r - minr) * mcell, cs, cs };
                surface_rounded_fill(s, &q, rad, tet_color(t->next));
            }
        }
    }

    if (g->over) {
        tet_overlay(s, gx + bw / 2, board_y + bh / 2, "GAME OVER",
                    "Space restarts");
    } else if (g->paused) {
        tet_overlay(s, gx + bw / 2, board_y + bh / 2, "PAUSED", NULL);
    }
}

wm_window_t *game_open_tetris(void) {
    wm_window_t *w = wm_create("Tetris", 160, 60, 360, 480);
    if (!w) return NULL;
    if (!tet_rots_ready) tet_rots_init();

    game_t *g = kzalloc(sizeof(game_t));
    if (!g) { wm_destroy(w); return NULL; }
    tetris_t *t = kzalloc(sizeof(tetris_t));
    if (!t) { kfree(g); wm_destroy(w); return NULL; }

    g->name = "Tetris";
    g->key  = "tetris";
    g->state = t;
    g->paint = tet_paint;
    g->event = tet_event;
    g->tick  = tet_tick;
    t->g = g;
    tet_reset(t);
    game_clock_init(&t->clk);

    game_bind(g, w);
    return w;
}
