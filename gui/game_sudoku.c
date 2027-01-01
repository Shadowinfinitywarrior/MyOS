#include "game.h"
#include "games.h"
#include "desktop.h"
#include "theme.h"
#include "text.h"
#include "../lib/string.h"
#include "../kernel/heap.h"

/* Sudoku — 9x9 number puzzle on the Phase 5 game framework.
 *
 * Click a cell to select it, then press 1-9 to fill it (0/Backspace erases).
 * Givens are bold, player entries are accent-coloured and turn red when they
 * clash with another entry in the same row, column or 3x3 box. The selected
 * cell's row, column and box are tinted, as are all cells holding the same
 * digit. Filling the grid with a valid solution wins the game: the solve time
 * in seconds is reported as the score. */

#define SUD_CELLS 81

typedef struct {
    uint8_t val[SUD_CELLS];
    uint8_t given[SUD_CELLS];   /* 1 = fixed clue, 0 = player editable  */
    int     sel;                /* selected cell, -1 = none             */
    int     hover;              /* hovered number-pad key, -1 = none    */
    bool    won;
    uint32_t start_ms;
    int     elapsed_s;
} sudoku_t;

/* The classic 30-clue grid: valid, and exactly one solution. */
static const uint8_t sud_puzzle[SUD_CELLS] = {
    5,3,0, 0,7,0, 0,0,0,
    6,0,0, 1,9,5, 0,0,0,
    0,9,8, 0,0,0, 0,6,0,

    8,0,0, 0,6,0, 0,0,3,
    4,0,0, 8,0,3, 0,0,1,
    7,0,0, 0,2,0, 0,0,6,

    0,6,0, 0,0,0, 2,8,0,
    0,0,0, 4,1,9, 0,0,5,
    0,0,0, 0,8,0, 0,7,9,
};

typedef struct {
    int pitch, gap;             /* cell pitch and the gap between cells   */
    int board;                  /* board edge length                      */
    int bx, by;                 /* board origin, client-local             */
    int pad_x, pad_y, pad_w, pad_h;   /* number pad row                    */
    int hint_y;                 /* hint text row                          */
} sud_geom_t;

static uint8_t sud_at(const sudoku_t *s, int i) {
    return (i >= 0 && i < SUD_CELLS) ? s->val[i] : 0;
}

/* True when the entry at i duplicates another entry in its row/column/box. */
static bool sud_dupe(const sudoku_t *s, int i) {
    uint8_t v = sud_at(s, i);
    if (!v) return false;
    int r = i / 9, c = i % 9;
    for (int k = 0; k < 9; k++) {
        if (k != c && sud_at(s, r * 9 + k) == v) return true;
        if (k != r && sud_at(s, k * 9 + c) == v) return true;
    }
    int br = (r / 3) * 3, bc = (c / 3) * 3;
    for (int a = 0; a < 3; a++) {
        for (int b = 0; b < 3; b++) {
            int j = (br + a) * 9 + bc + b;
            if (j != i && sud_at(s, j) == v) return true;
        }
    }
    return false;
}

static bool sud_solved(const sudoku_t *s) {
    for (int i = 0; i < SUD_CELLS; i++) {
        if (!s->val[i]) return false;
        if (sud_dupe(s, i)) return false;
    }
    return true;
}

static void sud_reset(sudoku_t *s) {
    for (int i = 0; i < SUD_CELLS; i++) {
        s->val[i]   = sud_puzzle[i];
        s->given[i] = sud_puzzle[i] ? 1 : 0;
    }
    s->sel       = -1;
    s->hover     = -1;
    s->won       = false;
    s->start_ms  = timer_get_ms();
    s->elapsed_s = 0;
}

/* ---- geometry ----------------------------------------------------------- */

/* blit_fill() does not clip, so every rect is clipped to the client first. */
static rect_t sud_clip(const rect_t *c, rect_t r) {
    int right = c->x + c->w, bottom = c->y + c->h;
    if (r.x < c->x) { r.w += r.x - c->x; r.x = c->x; }
    if (r.y < c->y) { r.h += r.y - c->y; r.y = c->y; }
    if (r.x + r.w > right)  r.w = right - r.x;
    if (r.y + r.h > bottom) r.h = bottom - r.y;
    if (r.w <= 0 || r.h <= 0) return rect_make(0, 0, 0, 0);
    return r;
}

static void sud_fill(surface_t *s, const rect_t *c, rect_t r, color_t col) {
    r = sud_clip(c, r);
    if (r.w > 0 && r.h > 0) surface_fill_rect(s, &r, col);
}

static void sud_outline(surface_t *s, const rect_t *c, rect_t r, int radius,
                        color_t col, int thick) {
    r = sud_clip(c, r);
    if (r.w > 0 && r.h > 0) surface_rounded_outline(s, &r, radius, col, thick);
}

static rect_t sud_cell_rect(const sud_geom_t *g, int i) {
    int r = i / 9, c = i % 9;
    int len = g->pitch - g->gap;
    return rect_make(g->bx + c * g->pitch, g->by + r * g->pitch, len, len);
}

static rect_t sud_pad_rect(const sud_geom_t *g, int k) {
    return rect_make(g->pad_x + k * (g->pad_w + 4), g->pad_y, g->pad_w, g->pad_h);
}

/* Board reserved between the menu bar (top) and the status strip (bottom). */
static void sud_geom(const rect_t *c, sud_geom_t *o) {
    int top    = WM_MENUBAR_H + 6;
    int bottom = c->h - 28;
    int avail_h = bottom - top - 58;      /* hint row + number pad + gaps    */
    int avail_w = c->w - 20;
    int pw = (avail_w > 20) ? (avail_w / 9 - 3) : 13;
    int ph = (avail_h > 40) ? (avail_h / 9 - 3) : 13;
    int p = (pw < ph) ? pw : ph;
    if (p < 13) p = 13;
    if (p > 44) p = 44;

    o->pitch = p;
    o->gap   = (p >= 30) ? 4 : 2;
    o->board = p * 9 - o->gap;
    o->bx    = c->x + (c->w - o->board) / 2;
    o->by    = c->y + top;
    o->hint_y = o->by + o->board + 8;
    o->pad_y  = o->hint_y + 22;
    o->pad_h  = 28;
    o->pad_w  = (c->w - 20 - 32) / 9;
    if (o->pad_w < 14) o->pad_w = 14;
    o->pad_x  = c->x + (c->w - (o->pad_w * 9 + 32)) / 2;
}

/* ---- game logic --------------------------------------------------------- */

static void sud_place(game_t *g, sudoku_t *st, int v) {
    if (!g || !st || st->won || st->sel < 0 || st->sel >= SUD_CELLS) return;
    int i = st->sel;
    if (st->given[i]) return;

    if (v <= 0) {
        if (st->val[i]) { st->val[i] = 0; game_sound_eat(); }
        return;
    }
    if (st->val[i] == (uint8_t)v) {          /* same digit again erases */
        st->val[i] = 0;
        game_sound_eat();
        return;
    }
    st->val[i] = (uint8_t)v;
    if (sud_dupe(st, i)) game_sound_hit();
    else                  game_sound_eat();

    if (sud_solved(st)) {
        st->won = true;
        st->elapsed_s = (int)((timer_get_ms() - st->start_ms) / 1000u);
        g->over = true;
        game_sound_win();
        game_new_score(g, st->elapsed_s);
    }
}

/* ---- paint -------------------------------------------------------------- */

static void sudoku_paint(game_t *g, surface_t *s, const rect_t *c) {
    sudoku_t *st = g ? g->state : NULL;
    if (!st || !s || !c) return;
    if (st->won && !g->over) sud_reset(st);    /* framework restarted us */

    sud_geom_t gm;
    sud_geom(c, &gm);
    sud_fill(s, c, *c, TH_SURFACE);

    /* Board panel: the gaps between cells become the grid lines. */
    rect_t panel = rect_make(gm.bx - gm.gap, gm.by - gm.gap,
                             gm.board + gm.gap * 2, gm.board + gm.gap * 2);
    sud_fill(s, c, panel, TH_SURFACE_ALT);
    sud_outline(s, c, panel, 8, TH_BORDER, 1);
    for (int k = 1; k <= 2; k++) {
        int x = gm.bx + k * 3 * gm.pitch - gm.gap / 2 - 1;
        sud_fill(s, c, rect_make(x, gm.by, 2, gm.board), TH_BORDER);
        int y = gm.by + k * 3 * gm.pitch - gm.gap / 2 - 1;
        sud_fill(s, c, rect_make(gm.bx, y, gm.board, 2), TH_BORDER);
    }
    for (int i = 0; i < SUD_CELLS; i++)
        sud_fill(s, c, sud_cell_rect(&gm, i), TH_SURFACE);

    /* Row / column / box and same-digit highlight. */
    if (st->sel >= 0) {
        int sr = st->sel / 9, sc = st->sel % 9;
        uint8_t sv = st->val[st->sel];
        for (int i = 0; i < SUD_CELLS; i++) {
            if (i == st->sel) continue;
            bool peer = (i / 9 == sr) || (i % 9 == sc) ||
                        (i / 9 / 3 == sr / 3 && i % 9 / 3 == sc / 3);
            bool same = (sv != 0 && st->val[i] == sv);
            if (peer || same) sud_fill(s, c, sud_cell_rect(&gm, i), TH_SELECTION);
        }
    }

    /* Cells and digits. */
    for (int i = 0; i < SUD_CELLS; i++) {
        rect_t q = sud_cell_rect(&gm, i);
        if (i == st->sel) {
            sud_fill(s, c, q, TH_SELECTION);
            sud_outline(s, c, q, 5, TH_ACCENT_PRIMARY, 2);
        }
        uint8_t v = st->val[i];
        if (!v) continue;
        const baked_font_t *f = st->given[i] ? font_bold() : font_ui();
        color_t col;
        if (st->given[i])        col = TH_TEXT_PRIMARY;
        else if (sud_dupe(st, i)) col = TH_BTN_CLOSE;
        else if (st->won)         col = TH_BTN_MAX;
        else                      col = TH_ACCENT_PRIMARY;
        char one[2] = { (char)('0' + v), 0 };
        text_draw(s, f, q.x + (q.w - text_width(f, one)) / 2,
                  q.y + (q.h - text_height(f)) / 2, one, col);
    }

    /* Number pad. */
    for (int k = 0; k < 9; k++) {
        rect_t q = sud_pad_rect(&gm, k);
        bool hot = (st->hover == k);
        const baked_font_t *f = font_ui();
        sud_fill(s, c, q, hot ? TH_SELECTION : TH_SURFACE_ALT);
        sud_outline(s, c, q, 5, hot ? TH_ACCENT_PRIMARY : TH_BORDER, 1);
        char one[2] = { (char)('1' + k), 0 };
        text_draw(s, f, q.x + (q.w - text_width(f, one)) / 2,
                  q.y + (q.h - text_height(f)) / 2, one, TH_TEXT_PRIMARY);
    }

    /* Hint / status line, including the live solve clock. */
    const baked_font_t *hf = font_ui();
    char line[80];
    if (st->won) {
        snprintf(line, sizeof(line), "Solved in %ds - press Space for a new puzzle",
                 st->elapsed_s);
    } else {
        uint32_t secs = (timer_get_ms() - st->start_ms) / 1000u;
        snprintf(line, sizeof(line), "Time %d:%02d   click a cell, press 1-9 (0 erases)",
                 (int)(secs / 60), (int)(secs % 60));
    }
    text_draw(s, hf, c->x + (c->w - text_width(hf, line)) / 2, gm.hint_y, line,
              st->won ? TH_BTN_MAX : TH_TEXT_MUTED);
}

/* ---- events ------------------------------------------------------------- */

static bool sudoku_event(game_t *g, const gui_event_t *e) {
    sudoku_t *st = g ? g->state : NULL;
    if (!st || !g->win || !e) return false;
    if (st->won && !g->over) sud_reset(st);

    rect_t c;
    wm_client_screen_rect(g->win, &c);
    int lx = e->x - c.x, ly = e->y - c.y;
    rect_t local = rect_make(0, 0, c.w, c.h);   /* client-relative hit space */
    sud_geom_t gm;
    sud_geom(&local, &gm);

    if (e->type == EV_MOUSE_MOVE) {
        int h = -1;
        if (ly >= gm.pad_y && ly < gm.pad_y + gm.pad_h) {
            for (int k = 0; k < 9; k++) {
                rect_t q = sud_pad_rect(&gm, k);
                if (lx >= q.x && lx < q.x + q.w && ly >= q.y && ly < q.y + q.h) { h = k; break; }
            }
        }
        if (h != st->hover) { st->hover = h; wm_invalidate(g->win); }
        return h >= 0;
    }

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        for (int k = 0; k < 9; k++) {
            rect_t q = sud_pad_rect(&gm, k);
            if (lx >= q.x && lx < q.x + q.w && ly >= q.y && ly < q.y + q.h) {
                sud_place(g, st, k + 1);
                wm_invalidate(g->win);
                return true;
            }
        }
        for (int i = 0; i < SUD_CELLS; i++) {
            rect_t q = sud_cell_rect(&gm, i);
            if (lx >= q.x && lx < q.x + q.w && ly >= q.y && ly < q.y + q.h) {
                st->sel = i;                 /* givens can be selected, not edited */
                wm_invalidate(g->win);
                return true;
            }
        }
        if (st->sel != -1) { st->sel = -1; wm_invalidate(g->win); }
        return true;
    }

    if (e->type == EV_KEY_DOWN) {
        if (e->ascii >= '1' && e->ascii <= '9') {
            sud_place(g, st, e->ascii - '0');
            wm_invalidate(g->win);
            return true;
        }
        if (e->ascii == '0' || e->keycode == GUIKEY_BACKSPACE ||
            e->keycode == GUIKEY_DELETE) {
            sud_place(g, st, 0);
            wm_invalidate(g->win);
            return true;
        }
        int next = -1;
        if (e->keycode == GUIKEY_LEFT)       next = st->sel - 1;
        else if (e->keycode == GUIKEY_RIGHT) next = st->sel + 1;
        else if (e->keycode == GUIKEY_UP)    next = st->sel - 9;
        else if (e->keycode == GUIKEY_DOWN)  next = st->sel + 9;
        if (next >= 0 && next < SUD_CELLS && st->sel >= 0) {
            /* keep the selection inside its column/row where it makes sense */
            if ((e->keycode == GUIKEY_LEFT || e->keycode == GUIKEY_RIGHT) &&
                (next / 9 != st->sel / 9)) next = st->sel;
            if ((e->keycode == GUIKEY_UP || e->keycode == GUIKEY_DOWN) &&
                (next < 0 || next >= SUD_CELLS)) next = st->sel;
            if (next != st->sel) {
                st->sel = next;
                wm_invalidate(g->win);
                return true;
            }
        }
        if ((e->ascii == 'n' || e->ascii == 'N') && !st->won) {
            sud_reset(st);
            wm_invalidate(g->win);
            return true;
        }
    }
    return false;
}

/* ---- opener ------------------------------------------------------------- */

wm_window_t *game_open_sudoku(void) {
    wm_window_t *w = wm_create("Sudoku", 220, 40, 440, 560);
    if (!w) return NULL;

    game_t    *g  = kzalloc(sizeof(game_t));
    sudoku_t  *st = kzalloc(sizeof(sudoku_t));
    if (!g || !st) {
        kfree(g);
        kfree(st);
        wm_destroy(w);
        return NULL;
    }

    sud_reset(st);
    g->name  = "Sudoku";
    g->key   = "sudoku";
    g->state = st;
    g->paint = sudoku_paint;
    g->event = sudoku_event;
    game_bind(g, w);
    return w;
}
