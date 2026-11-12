#include "game.h"
#include "games.h"
#include "theme.h"
#include "text.h"
#include "util.h"
#include "rect.h"
#include "../kernel/heap.h"

/* =========================================================================
 * Memory match
 *
 * A 4x4 grid of 16 cards hiding 8 pairs of symbols. Click (or move the
 * keyboard cursor onto) a card to flip it; two cards stay open when their
 * symbols match, otherwise they flip back after a short delay. The score is
 * the number of pairs matched, the move counter is part of the challenge:
 * a perfect game is 8 moves.
 *
 * Controls: click a card, arrows move the cursor, Enter/Space flips it.
 * ====================================================================== */

#define MEM_CARDS 16
#define MEM_PAIRS 8
#define MEM_DOWN  0
#define MEM_UP    1
#define MEM_HIT   2

/* 16 directions on the unit circle, 4096 fixed point, y down on screen.
 * Index 0 points right and the index grows clockwise, so 12 points up. */
static const int16_t MEM_DIR[16][2] = {
    {  4096,     0 }, {  3784,  1567 }, {  2896,  2896 }, {  1567,  3784 },
    {     0,  4096 }, { -1567,  3784 }, { -2896,  2896 }, { -3784,  1567 },
    { -4096,     0 }, { -3784, -1567 }, { -2896, -2896 }, { -1567, -3784 },
    {     0, -4096 }, {  1567, -3784 }, {  2896, -2896 }, {  3784, -1567 },
};

/* One colour per symbol kind, taken from the live theme so the palette keeps
 * up with a dark/light switch. */
static color_t mem_color(int id) {
    switch (id & 7) {
        case 0:  return TH_ACCENT_PRIMARY;
        case 1:  return TH_TERM_OK;
        case 2:  return TH_TERM_WARN;
        case 3:  return TH_BTN_CLOSE;
        case 4:  return RGB(0x3F, 0xC1, 0xE8);
        case 5:  return RGB(0xC8, 0x8B, 0xF0);
        case 6:  return RGB(0xF2, 0xA2, 0x6B);
        default: return RGB(0x7F, 0xD4, 0xC1);
    }
}

typedef struct {
    int    sym[MEM_CARDS];   /* symbol id, 0..MEM_PAIRS-1               */
    int    face[MEM_CARDS];  /* MEM_DOWN / MEM_UP / MEM_HIT             */
    int    first;            /* first flipped card, -1 when none        */
    int    second;
    int    pairs;            /* matched pairs (the score)               */
    int    moves;            /* card pairs tried                        */
    int    deal;             /* deterministic shuffle seed             */
    int    cursor;           /* keyboard cursor, 0..MEM_CARDS-1         */
    int    flip_delay;       /* ticks until a mismatch flips back       */
    bool   locked;           /* waiting out the mismatch delay          */
    bool   finished;         /* all pairs found; reset on the next tick */
    int    header;           /* header height in use (see mem_layout)  */
    rect_t card[MEM_CARDS];  /* surface-local card rects                */
} mem_state_t;

/* A line drawn as a chain of small rounded squares, so diagonals keep the
 * antialiased edges of surface_rounded_fill() instead of aliasing. */
static void mem_stroke(surface_t *s, int x0, int y0, int x1, int y1,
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

static void mem_point(int dir, int r, int *dx, int *dy) {
    int k = dir & 15;
    *dx = (int)((int32_t)MEM_DIR[k][0] * r / 4096);
    *dy = (int)((int32_t)MEM_DIR[k][1] * r / 4096);
}

/* Closed polygon outline; `sides` vertices evenly spaced, apex up. */
static void mem_poly(surface_t *s, int cx, int cy, int r, int sides,
                     int thick, color_t c) {
    if (!s || r < 3 || sides < 3) return;
    int px = 0, py = 0;
    for (int i = 0; i <= sides; i++) {
        int dx, dy;
        mem_point(12 + (i * 16) / sides, r, &dx, &dy);
        int x = cx + dx, y = cy + dy;
        if (i > 0) mem_stroke(s, px, py, x, y, thick, c);
        px = x;
        py = y;
    }
}

/* Five pointed star: outer and inner vertices alternate. */
static void mem_star(surface_t *s, int cx, int cy, int r, int thick, color_t c) {
    if (!s || r < 3) return;
    int px = 0, py = 0;
    for (int i = 0; i <= 10; i++) {
        int rad = (i & 1) ? (r * 2 / 5) : r;
        int dx, dy;
        mem_point(12 + (i * 16) / 10, rad, &dx, &dy);
        int x = cx + dx, y = cy + dy;
        if (i > 0) mem_stroke(s, px, py, x, y, thick, c);
        px = x;
        py = y;
    }
}

/* The eight glyphs are shapes, not font icons: every one is built from AA
 * primitives so they read at card size and stay inside the card. */
static void mem_symbol(surface_t *s, int id, int cx, int cy, int r,
                       color_t c, color_t bg) {
    if (!s || r < 2) return;
    switch (id & 7) {
        case 0: {                                   /* disc     */
            rect_t d = { cx - r, cy - r, r * 2, r * 2 };
            surface_rounded_fill(s, &d, r, c);
            break;
        }
        case 1: {                                   /* ring     */
            rect_t o = { cx - r, cy - r, r * 2, r * 2 };
            surface_rounded_fill(s, &o, r, c);
            int half = r / 2;
            if (half >= 1) {
                rect_t i = { cx - half, cy - half, half * 2, half * 2 };
                surface_rounded_fill(s, &i, half, bg);
            }
            break;
        }
        case 2: {                                   /* rounded square */
            rect_t q = { cx - r, cy - r, r * 2, r * 2 };
            int rad = r / 3;
            surface_rounded_fill(s, &q, rad > 1 ? rad : 1, c);
            break;
        }
        case 3:                                     /* triangle */
            mem_poly(s, cx, cy, r, 3, r / 4 > 1 ? r / 4 : 1, c);
            break;
        case 4:                                     /* diamond  */
            mem_poly(s, cx, cy, r, 4, r / 4 > 1 ? r / 4 : 1, c);
            break;
        case 5: {                                   /* plus     */
            int t = r / 3;
            if (t < 1) t = 1;
            mem_stroke(s, cx - r, cy, cx + r, cy, t, c);
            mem_stroke(s, cx, cy - r, cx, cy + r, t, c);
            break;
        }
        case 6:                                     /* star     */
            mem_star(s, cx, cy, r, r / 4 > 1 ? r / 4 : 1, c);
            break;
        default:                                    /* hexagon  */
            mem_poly(s, cx, cy, r, 6, r / 4 > 1 ? r / 4 : 1, c);
            break;
    }
}

static void mem_deal(mem_state_t *st) {
    if (!st) return;
    for (int i = 0; i < MEM_CARDS; i++) st->sym[i] = i % MEM_PAIRS;
    uint32_t rng = 0x2545F491u + (uint32_t)st->deal * 0x9E3779B9u;
    st->deal++;
    for (int i = MEM_CARDS - 1; i > 0; i--) {
        rng = rng * 1664525u + 1013904223u;
        int j = (int)(rng % (uint32_t)(i + 1));
        int t = st->sym[i];
        st->sym[i] = st->sym[j];
        st->sym[j] = t;
    }
}

/* Card rects, laid out in the caller's coordinate frame (origin + size).
 * The framework paints its window menu bar over the top 24px of the client
 * area and its status strip over the bottom 28px, so the grid always starts
 * below the menu bar and stops above the strip. When the window is shrunk the
 * header collapses and the cards follow, down to empty rects that draw nothing
 * rather than painting over either bar. */
static void mem_layout(mem_state_t *st, int ox, int oy, int cw, int ch) {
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
    int gap = board / 44;
    if (gap < 3) gap = 3;
    if (gap > 10) gap = 10;
    int card = (board - gap * 3) / 4;
    if (card < 0) card = 0;
    int bw = card * 4 + gap * 3;
    int bx = ox + (cw - bw) / 2;
    int by = oy + header;
    for (int i = 0; i < MEM_CARDS; i++) {
        st->card[i].x = bx + (i % 4) * (card + gap);
        st->card[i].y = by + (i / 4) * (card + gap);
        st->card[i].w = card;
        st->card[i].h = card;
    }
    st->header = header;
}

static void mem_refresh_rects(game_t *g, mem_state_t *st) {
    if (!g || !st) return;
    rect_t c = rect_make(0, 0, 420, 460);
    if (g->win) { c.w = g->win->client.w; c.h = g->win->client.h; }
    mem_layout(st, c.x, c.y, c.w, c.h);
}

static int mem_card_at(const mem_state_t *st, int x, int y) {
    if (!st) return -1;
    for (int i = 0; i < MEM_CARDS; i++)
        if (rect_contains_point(&st->card[i], x, y)) return i;
    return -1;
}

static void mem_reset(game_t *g, mem_state_t *st) {
    if (!st) return;
    mem_deal(st);
    for (int i = 0; i < MEM_CARDS; i++) st->face[i] = MEM_DOWN;
    st->first = st->second = -1;
    st->pairs = 0;
    st->moves = 0;
    st->cursor = 0;
    st->flip_delay = 0;
    st->locked = false;
    st->finished = false;
    if (g) {
        g->score = 0;
        g->over = false;
        wm_invalidate(g->win);
    }
}

static void mem_win(game_t *g, mem_state_t *st) {
    if (!g || !st) return;
    st->finished = true;
    g->over = true;
    game_new_score(g, st->pairs);
    game_sound_win();
}

static void mem_flip(game_t *g, mem_state_t *st, int idx) {
    if (!g || !st || idx < 0 || idx >= MEM_CARDS) return;
    if (st->finished || st->locked) return;
    if (st->face[idx] != MEM_DOWN) return;

    st->face[idx] = MEM_UP;
    if (st->first < 0) {
        st->first = idx;
        wm_invalidate(g->win);
        return;
    }

    st->second = idx;
    st->moves++;
    if (st->sym[st->first] == st->sym[st->second]) {
        st->face[st->first] = MEM_HIT;
        st->face[st->second] = MEM_HIT;
        st->first = st->second = -1;
        st->pairs++;
        g->score = st->pairs;
        game_sound_eat();
        if (st->pairs >= MEM_PAIRS) { mem_win(g, st); return; }
    } else {
        st->locked = true;
        st->flip_delay = 24;             /* ~400 ms to study the cards */
    }
    wm_invalidate(g->win);
}

static void mem_tick(game_t *g) {
    mem_state_t *st = (mem_state_t *)(g ? g->state : NULL);
    if (!g || !st) return;
    if (!g->over && st->finished) { mem_reset(g, st); return; }
    if (!st->locked) return;
    st->flip_delay--;
    if (st->flip_delay > 0) return;

    if (st->first >= 0 && st->first < MEM_CARDS) st->face[st->first] = MEM_DOWN;
    if (st->second >= 0 && st->second < MEM_CARDS) st->face[st->second] = MEM_DOWN;
    st->first = st->second = -1;
    st->locked = false;
    game_sound_hit();
    wm_invalidate(g->win);
}

static void mem_paint(game_t *g, surface_t *s, const rect_t *c) {
    mem_state_t *st = (mem_state_t *)(g ? g->state : NULL);
    if (!g || !st || !s || !c) return;

    surface_fill_rect(s, c, TH_SURFACE);
    mem_layout(st, c->x, c->y, c->w, c->h);

    /* The window menu bar owns the top 24px, so a full header starts at 30;
     * when it collapses the counters move to the hint line below the grid. */
    char line[40];
    ui_strcpy(line, sizeof(line), "Pairs ");
    ui_cat_num(line, sizeof(line), (uint64_t)st->pairs, "/");
    ui_cat_num(line, sizeof(line), (uint64_t)MEM_PAIRS, "   Moves ");
    ui_cat_num(line, sizeof(line), (uint64_t)st->moves, "");

    if (st->header >= 40) {
        text_draw(s, font_bold(), c->x + 16, c->y + 30, "Memory", TH_TEXT_PRIMARY);
        text_draw(s, font_ui(), c->x + 16, c->y + 50, line, TH_TEXT_SECONDARY);
        if (st->finished) {
            const char *done = "All pairs found!";
            text_draw(s, font_bold(), c->x + c->w - 16 - text_width(font_bold(), done),
                      c->y + 33, done, TH_TERM_OK);
        }
    } else {
        ui_cat(line, sizeof(line), " - arrows + Enter");
    }

    for (int i = 0; i < MEM_CARDS; i++) {
        rect_t r = st->card[i];
        color_t fill = TH_SURFACE_ALT;
        if (st->face[i] == MEM_HIT) fill = TH_SELECTION;
        color_t edge = TH_BORDER;
        if (i == st->cursor || st->face[i] == MEM_UP) edge = TH_ACCENT_PRIMARY;

        surface_rounded_fill(s, &r, 8, fill);
        surface_rounded_outline(s, &r, 8, edge, 1);

        int cx = r.x + r.w / 2, cy = r.y + r.h / 2;
        if (st->face[i] == MEM_DOWN) {
            int q = r.w / 8;
            if (q < 3) q = 3;
            if (q > 10) q = 10;
            mem_stroke(s, cx, cy - q, cx + q, cy, 2, TH_BORDER);
            mem_stroke(s, cx + q, cy, cx, cy + q, 2, TH_BORDER);
            mem_stroke(s, cx, cy + q, cx - q, cy, 2, TH_BORDER);
            mem_stroke(s, cx - q, cy, cx, cy - q, 2, TH_BORDER);
        } else {
            int rr = (r.w < r.h ? r.w : r.h) / 2 - 10;
            if (rr >= 3)
                mem_symbol(s, st->sym[i], cx, cy, rr, mem_color(st->sym[i]), fill);
        }
    }

    int hy = c->y + c->h - 44;
    if (hy < c->y + 4) hy = c->y + 4;
    const char *hint = (st->header >= 40) ? "Flip two cards - arrows + Enter" : line;
    text_draw(s, font_ui(), c->x + 16, hy, hint, TH_TEXT_MUTED);
}

static bool mem_event(game_t *g, const gui_event_t *e) {
    mem_state_t *st = (mem_state_t *)(g ? g->state : NULL);
    if (!g || !st || !e) return false;

    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        rect_t sc;
        wm_client_screen_rect(g->win, &sc);
        mem_refresh_rects(g, st);
        int idx = mem_card_at(st, e->x - sc.x, e->y - sc.y);
        if (idx < 0) return false;
        st->cursor = idx;
        mem_flip(g, st, idx);
        return true;
    }

    if (e->type == EV_KEY_DOWN) {
        if (e->keycode == GUIKEY_LEFT) {
            if (st->cursor % 4 > 0) st->cursor--;
            wm_invalidate(g->win);
            return true;
        }
        if (e->keycode == GUIKEY_RIGHT) {
            if (st->cursor % 4 < 3) st->cursor++;
            wm_invalidate(g->win);
            return true;
        }
        if (e->keycode == GUIKEY_UP) {
            if (st->cursor >= 4) st->cursor -= 4;
            wm_invalidate(g->win);
            return true;
        }
        if (e->keycode == GUIKEY_DOWN) {
            if (st->cursor <= MEM_CARDS - 5) st->cursor += 4;
            wm_invalidate(g->win);
            return true;
        }
        if (e->keycode == GUIKEY_ENTER || e->keycode == GUIKEY_SPACE ||
            e->ascii == '\r' || e->ascii == ' ') {
            mem_flip(g, st, st->cursor);
            return true;
        }
        if (e->ascii == 'r' || e->ascii == 'R') { mem_reset(g, st); return true; }
    }
    return false;
}

wm_window_t *game_open_memory(void) {
    wm_window_t *w = wm_create("Memory", 160, 60, 420, 460);
    if (!w) return NULL;

    game_t *g = (game_t *)kzalloc(sizeof(game_t));
    if (!g) { wm_destroy(w); return NULL; }
    mem_state_t *st = (mem_state_t *)kzalloc(sizeof(mem_state_t));
    if (!st) { kfree(g); wm_destroy(w); return NULL; }

    mem_deal(st);
    st->first = st->second = -1;
    st->cursor = 0;

    g->name  = "Memory";
    g->key   = "memory";
    g->score = 0;
    g->state = st;
    g->paint = mem_paint;
    g->event = mem_event;
    g->tick  = mem_tick;

    game_bind(g, w);
    return w;
}
