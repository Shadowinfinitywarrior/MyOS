#include "game.h"
#include "games.h"
#include "desktop.h"
#include "theme.h"
#include "text.h"
#include "../lib/string.h"
#include "../kernel/heap.h"

/* Solitaire (Klondike) — Phase 5 game framework.
 *
 * Controls: click a card to select it, then click a destination (foundations
 * are tried first, then the tableau's descending / alternating-colour rule);
 * or press and drag the card straight onto a pile. The stock is drawn one
 * card at a time; clicking it while empty recycles the waste face down.
 * Removing the last card of a tableau pile flips the one beneath it.
 *
 * The deal below is hard-coded: a fixed layout that is solvable, so the game
 * stays deterministic and never dies in a grid nobody can finish. */

#define SOL_WASTE   7
#define SOL_FOUND0  8

typedef struct {
    uint8_t tab[7][13];        /* suit*13 + rank; suit 0S 1H 2D 3C            */
    uint8_t up[7][13];
    int     tn[7];
    uint8_t stock[24];         /* index 23 is the top, drawn first             */
    int     sn;
    uint8_t waste[24];
    int     wn;
    uint8_t found[4];          /* cards already home, per suit                 */

    int  sel;                  /* selected source pile, -1 none                */
    int  sel_k;                /* run start inside a selected tableau pile     */
    bool drag;
    int  drag_x, drag_y;
    int  drag_offx, drag_offy;
    int  moves;
    bool won;
} sol_t;

typedef struct {
    int cw, ch;                /* card size                                    */
    int top_y, tab_y, fan;
    int x[7];                  /* column origins, client-local                 */
} sol_geom_t;

/* The deal. Piles are bottom-up; the last entry of a row is the face-up card
 * a classic deal exposes. The stock is bottom-up too, so index 23 comes out
 * first (spades A..K, then hearts A..J); the piles then peel in order.
 * Verified solvable: 52 foundation plays, no tableau shuffling required. */
static const uint8_t sol_piles[7][13] = {
    { 28, 41, 24, 40, 27, 39, 26 },                 /* D3 C3 HQ C2 D2 CA DA */
    { 44, 30, 43, 29, 42, 25 },                     /* C6 D5 C5 D4 C4 KH    */
    { 33, 46, 32, 45, 31 },                         /* D8 C8 D7 C7 D6       */
    { 35, 48, 34, 47 },                             /* DT CT D9 C9          */
    { 50, 36, 49 },                                 /* CQ DJ CJ             */
    { 51, 37 },                                     /* CK DQ                */
    { 38 },                                         /* DK                   */
};
static const int sol_pile_n[7] = { 7, 6, 5, 4, 3, 2, 1 };
static const uint8_t sol_stock[24] = {
    23, 22, 21, 20, 19, 18, 17, 16, 15, 14, 13, 12,
    11, 10,  9,  8,  7,  6,  5,  4,  3,  2,  1,  0
};

static bool sol_is_red(int card) { int s = card / 13; return s == 1 || s == 2; }

static void sol_deal(sol_t *st) {
    memset(st, 0, sizeof(*st));
    for (int i = 0; i < 7; i++) {
        for (int k = 0; k < sol_pile_n[i]; k++) {
            st->tab[i][k] = sol_piles[i][k];
            st->up[i][k]  = 0;
        }
        st->tn[i] = sol_pile_n[i];
        st->up[i][st->tn[i] - 1] = 1;
    }
    for (int k = 0; k < 24; k++) st->stock[k] = sol_stock[k];
    st->sn = 24;
    st->wn = 0;
    st->found[0] = st->found[1] = st->found[2] = st->found[3] = 0;
    st->sel = -1;
    st->sel_k = -1;
    st->drag = false;
    st->moves = 0;
    st->won = false;
}

static void sol_finish(game_t *g, sol_t *st) {
    if (st->found[0] == 13 && st->found[1] == 13 &&
        st->found[2] == 13 && st->found[3] == 13) {
        if (!st->won) {
            st->won = true;
            g->over = true;
            game_sound_win();
            game_new_score(g, st->moves);
        }
    }
}

/* ---- pile queries ------------------------------------------------------- */

static int sol_top(const sol_t *st, int src) {
    if (src >= 0 && src < 7) {
        if (st->tn[src] <= 0) return -1;
        return st->tab[src][st->tn[src] - 1];
    }
    if (src == SOL_WASTE) {
        if (st->wn <= 0) return -1;
        return st->waste[st->wn - 1];
    }
    int f = src - SOL_FOUND0;
    if (f < 0 || f > 3 || st->found[f] <= 0) return -1;
    return f * 13 + (st->found[f] - 1);
}

static bool sol_top_up(const sol_t *st, int src) {
    if (src >= 0 && src < 7) return st->tn[src] > 0 && st->up[src][st->tn[src] - 1];
    return true;    /* the waste's and foundations' top cards are face up */
}

/* Smallest index k so cards[k..n-1] of tableau pile pi form a legal
 * descending, alternating-colour run of face-up cards. */
static int sol_run_start(const sol_t *st, int pi) {
    int n = st->tn[pi];
    int k = n - 1;
    while (k > 0 && st->up[pi][k - 1]) {
        int a = st->tab[pi][k - 1], b = st->tab[pi][k];
        if (a % 13 != b % 13 + 1) break;
        if (sol_is_red(a) == sol_is_red(b)) break;
        k--;
    }
    return k;
}

static bool sol_can_place(const sol_t *st, int dst, int card) {
    int suit = card / 13, rank = card % 13;
    if (dst >= SOL_FOUND0) {
        int f = dst - SOL_FOUND0;
        if (f < 0 || f > 3) return false;
        return f == suit && st->found[f] == rank;
    }
    if (dst < 0 || dst > 6) return false;
    if (st->tn[dst] == 0) return rank == 12;      /* only a king fills a gap */
    int t = st->tab[dst][st->tn[dst] - 1];
    if (!st->up[dst][st->tn[dst] - 1]) return false;
    return (t % 13 == rank + 1) && (sol_is_red(t) != sol_is_red(card));
}

/* Full rule check for a pending move of pile src cards[k..top] onto dst. */
static bool sol_move_ok(const sol_t *st, int src, int k, int dst) {
    int card;
    if (src >= 0 && src < 7) {
        if (st->tn[src] <= 0 || k < 0 || k >= st->tn[src]) return false;
        if (dst >= SOL_FOUND0 && k != st->tn[src] - 1) return false;
        card = st->tab[src][k];
    } else {
        card = sol_top(st, src);
        if (card < 0 || k != 0) return false;
    }
    return sol_can_place(st, dst, card);
}

/* Apply a validated move. */
static void sol_move(game_t *g, sol_t *st, int src, int k, int dst) {
    int cnt = 0;
    if (src >= 0 && src < 7) {
        cnt = st->tn[src] - k;
        if (dst >= SOL_FOUND0) {
            for (int i = 0; i < cnt; i++) st->found[st->tab[src][k + i] / 13]++;
        } else {
            for (int i = 0; i < cnt; i++) {
                st->tab[dst][st->tn[dst]] = st->tab[src][k + i];
                st->up[dst][st->tn[dst]] = st->up[src][k + i];
                st->tn[dst]++;
            }
        }
        st->tn[src] = k;
        if (st->tn[src] > 0 && !st->up[src][st->tn[src] - 1])
            st->up[src][st->tn[src] - 1] = 1;      /* auto-flip the exposed card */
    } else if (src == SOL_WASTE) {
        int card = st->waste[st->wn - 1];
        st->wn--;
        if (dst >= SOL_FOUND0) st->found[card / 13]++;
        else {
            st->tab[dst][st->tn[dst]] = (uint8_t)card;
            st->up[dst][st->tn[dst]] = 1;
            st->tn[dst]++;
        }
        cnt = 1;
    } else {
        int f = src - SOL_FOUND0;
        int card = f * 13 + (st->found[f] - 1);
        st->found[f]--;
        st->tab[dst][st->tn[dst]] = (uint8_t)card;
        st->up[dst][st->tn[dst]] = 1;
        st->tn[dst]++;
        cnt = 1;
    }
    st->moves += cnt;
    g->score = st->moves;
    st->sel = -1;
    st->sel_k = -1;
    st->drag = false;
    sol_finish(g, st);
}

static void sol_draw_stock(game_t *g, sol_t *st) {
    if (st->sn > 0) {
        st->waste[st->wn++] = st->stock[--st->sn];
        st->moves++;
        game_sound_eat();
    } else if (st->wn > 0) {
        for (int i = st->wn - 1; i >= 0; i--) st->stock[st->sn++] = st->waste[i];
        st->wn = 0;
        st->moves++;
        game_sound_eat();
    }
    g->score = st->moves;
    st->sel = -1;
    st->sel_k = -1;
    st->drag = false;
}

/* ---- geometry ----------------------------------------------------------- */

static void sol_geom(const rect_t *c, sol_geom_t *o) {
    int margin = 14;
    int strip  = (c->h > 200) ? 28 : 0;   /* the framework's status strip */
    int bottom = c->y + c->h - strip;
    o->top_y = c->y + 12;
    int avail = bottom - o->top_y - 6;

    int pitch = (c->w - 2 * margin) / 7;
    if (pitch < 44) pitch = 44;
    int cw = pitch - 8;
    if (cw < 34) cw = 34;
    if (cw > 96) cw = 96;
    /* Shrink the cards until the deepest 13-card column still fits. */
    for (int it = 0; it < 32; it++) {
        int ch = cw * 3 / 2;
        int fan = ch / 4;
        if (fan < 10) fan = 10;
        if (fan > 22) fan = 22;
        if (ch + 26 + 12 * fan + ch <= avail || cw <= 34) break;
        cw -= 4;
    }
    o->cw = cw;
    o->ch = cw * 3 / 2;
    o->fan = o->ch / 4;
    if (o->fan < 10) o->fan = 10;
    if (o->fan > 22) o->fan = 22;
    o->tab_y = o->top_y + o->ch + 26;
    for (int i = 0; i < 7; i++) o->x[i] = c->x + margin + i * pitch;
}

static rect_t sol_top_row(const sol_geom_t *g, int col) {
    return rect_make(g->x[col], g->top_y, g->cw, g->ch);
}

/* ---- painting ----------------------------------------------------------- */

static void sol_draw_card(surface_t *s, const rect_t *r, int card, bool up) {
    if (card < 0 || card > 51 || r->w <= 4 || r->h <= 4) return;
    if (!up) {
        surface_rounded_fill(s, r, 6, RGB(0x2B, 0x4E, 0xA8));
        rect_t inner = { r->x + 4, r->y + 4, r->w - 8, r->h - 8 };
        surface_rounded_outline(s, &inner, 4, RGB(0x55, 0x7A, 0xCC), 1);
        return;
    }
    surface_rounded_fill(s, r, 6, RGB(0xF7, 0xF7, 0xF3));
    surface_rounded_outline(s, r, 6, TH_BORDER, 1);

    int suit = card / 13, rank = card % 13;
    color_t ink = (suit == 0 || suit == 3) ? RGB(0x1B, 0x1F, 0x24)
                                           : RGB(0xA8, 0x2A, 0x24);
    char rb[2] = { (char)("A23456789TJQK"[rank]), 0 };
    char sb[2] = { (char)("SHDC"[suit]), 0 };
    const baked_font_t *bf = font_bold();
    text_draw(s, bf, r->x + 5, r->y + 3, rb, ink);
    text_draw(s, bf, r->x + 5, r->y + 3 + text_height(bf), sb, ink);
    int iw = text_width(bf, sb);
    text_draw(s, bf, r->x + (r->w - iw) / 2, r->y + (r->h - text_height(bf)) / 2,
              sb, ink);
}

static void solitaire_paint(game_t *g, surface_t *s, const rect_t *c) {
    sol_t *st = g ? g->state : NULL;
    if (!st || !s || !c) return;
    if (st->won && !g->over) sol_deal(st);         /* framework restarted us */

    sol_geom_t gm;
    sol_geom(c, &gm);
    surface_fill_rect(s, c, TH_SURFACE);

    /* Empty slots: four foundations, then the tableau columns. */
    for (int i = 0; i < 4; i++) {
        rect_t r = sol_top_row(&gm, 3 + i);
        surface_rounded_outline(s, &r, 6, TH_BORDER, 1);
        char sb[2] = { (char)("SHDC"[i]), 0 };
        text_draw(s, font_ui(), r.x + (r.w - text_width(font_ui(), sb)) / 2,
                  r.y + (r.h - text_height(font_ui())) / 2, sb, TH_TEXT_MUTED);
    }
    for (int i = 0; i < 7; i++) {
        if (st->tn[i] == 0) {
            rect_t r = rect_make(gm.x[i], gm.tab_y, gm.cw, gm.ch);
            surface_rounded_outline(s, &r, 6, TH_BORDER, 1);
        }
    }

    /* Stock and waste. */
    rect_t sr = sol_top_row(&gm, 0);
    if (st->sn > 0) sol_draw_card(s, &sr, st->stock[st->sn - 1], false);
    else             surface_rounded_outline(s, &sr, 6, TH_BORDER, 1);
    if (st->wn > 0) sol_draw_card(s, &(rect_t){ gm.x[1], gm.top_y, gm.cw, gm.ch },
                                  st->waste[st->wn - 1], true);

    /* Tableau piles, fanned downward. */
    for (int i = 0; i < 7; i++) {
        for (int k = 0; k < st->tn[i]; k++) {
            bool lift = (st->sel == i && k >= st->sel_k && !st->drag);
            rect_t r = rect_make(gm.x[i], gm.tab_y + k * gm.fan, gm.cw, gm.ch);
            if (lift) r.y -= 3;
            sol_draw_card(s, &r, st->tab[i][k], st->up[i][k]);
            if (lift) surface_rounded_outline(s, &r, 6, TH_ACCENT_PRIMARY, 2);
        }
    }

    /* A selected foundation card gets the same accent edge. */
    if (st->sel >= SOL_FOUND0 && !st->drag) {
        int f = st->sel - SOL_FOUND0;
        if (st->found[f] > 0)
            surface_rounded_outline(s, &(rect_t){ gm.x[3 + f], gm.top_y, gm.cw, gm.ch },
                                    6, TH_ACCENT_PRIMARY, 2);
    }

    /* The dragged run rides the cursor. */
    if (st->drag && st->sel >= 0) {
        int src = st->sel;
        rect_t r = rect_make(st->drag_x - st->drag_offx, st->drag_y - st->drag_offy,
                             gm.cw, gm.ch);
        if (src >= SOL_WASTE) {
            int card = sol_top(st, src);
            if (card >= 0) sol_draw_card(s, &r, card, true);
        } else {
            for (int i = st->sel_k; i < st->tn[src]; i++) {
                if (!st->up[src][i]) continue;
                rect_t d = rect_make(r.x, r.y + (i - st->sel_k) * gm.fan,
                                     gm.cw, gm.ch);
                sol_draw_card(s, &d, st->tab[src][i], true);
            }
        }
        surface_rounded_outline(s, &r, 6, TH_ACCENT_PRIMARY, 2);
    }

    /* Hint line just above the framework's status strip. */
    const baked_font_t *hf = font_ui();
    const char *hint = st->won ? "All four suits home - press Space for a new deal"
                               : "Click a card then a pile, or drag it. Stock draws 1.";
    text_draw(s, hf, c->x + (c->w - text_width(hf, hint)) / 2,
              c->y + c->h - 46, hint, st->won ? TH_BTN_MAX : TH_TEXT_MUTED);
}

/* ---- events ------------------------------------------------------------- */

/* Source pile under a client-local point, or -1. */
static int sol_source_at(const sol_t *st, const sol_geom_t *gm, int lx, int ly) {
    for (int i = 0; i < 7; i++) {
        if (st->tn[i] <= 0) continue;
        int k = sol_run_start(st, i);
        for (int j = k; j < st->tn[i]; j++) {
            rect_t r = rect_make(gm->x[i], gm->tab_y + j * gm->fan, gm->cw, gm->ch);
            if (lx >= r.x && lx < r.x + r.w && ly >= r.y && ly < r.y + r.h) return i;
        }
    }
    rect_t w = sol_top_row(gm, 1);
    if (lx >= w.x && lx < w.x + w.w && ly >= w.y && ly < w.y + w.h) return SOL_WASTE;
    for (int i = 0; i < 4; i++) {
        rect_t r = sol_top_row(gm, 3 + i);
        if (lx >= r.x && lx < r.x + r.w && ly >= r.y && ly < r.y + r.h)
            return SOL_FOUND0 + i;
    }
    return -1;
}

/* Destination pile under a client-local point: foundations first. */
static int sol_dest_at(const sol_t *st, const sol_geom_t *gm, int lx, int ly) {
    for (int i = 0; i < 4; i++) {
        rect_t r = sol_top_row(gm, 3 + i);
        if (lx >= r.x && lx < r.x + r.w && ly >= r.y && ly < r.y + r.h)
            return SOL_FOUND0 + i;
    }
    for (int i = 0; i < 7; i++) {
        int y1 = gm->tab_y + gm->ch + (st->tn[i] > 0 ? (st->tn[i] - 1) * gm->fan : 0);
        if (lx >= gm->x[i] && lx < gm->x[i] + gm->cw &&
            ly >= gm->tab_y && ly < y1 + 6)
            return i;
    }
    return -1;
}

static bool solitaire_event(game_t *g, const gui_event_t *e) {
    sol_t *st = g ? g->state : NULL;
    if (!st || !g->win || !e) return false;
    if (st->won && !g->over) sol_deal(st);

    rect_t c;
    wm_client_screen_rect(g->win, &c);
    int lx = e->x - c.x, ly = e->y - c.y;
    rect_t local = rect_make(0, 0, c.w, c.h);   /* client-relative hit space */
    sol_geom_t gm;
    sol_geom(&local, &gm);

    /* Dropping a dragged card: foundations first, then tableau. */
    if (e->type == EV_MOUSE_UP && st->drag) {
        st->drag = false;
        int dst = (st->sel >= 0) ? sol_dest_at(st, &gm, lx, ly) : -1;
        if (dst >= 0 && dst != st->sel) {
            if (sol_move_ok(st, st->sel, st->sel_k, dst)) {
                sol_move(g, st, st->sel, st->sel_k, dst);
                game_sound_eat();
            } else {
                game_sound_hit();
            }
        }
        /* an invalid or empty drop keeps the selection: click-click continues */
        wm_invalidate(g->win);
        return true;
    }

    if (e->type == EV_MOUSE_MOVE && st->drag) {
        st->drag_x = lx;
        st->drag_y = ly;
        wm_invalidate(g->win);
        return true;
    }

    if (e->type != EV_MOUSE_DOWN || e->button != 0) return false;

    /* Stock: draw, or recycle the waste when it ran out. */
    if (lx >= gm.x[0] && lx < gm.x[0] + gm.cw && ly >= gm.top_y &&
        ly < gm.top_y + gm.ch) {
        sol_draw_stock(g, st);
        wm_invalidate(g->win);
        return true;
    }

    /* Clicking a destination while a card is selected. */
    if (st->sel >= 0) {
        int dst = sol_dest_at(st, &gm, lx, ly);
        if (dst == st->sel) {              /* clicking the source deselects */
            st->sel = -1;
            st->sel_k = -1;
            wm_invalidate(g->win);
            return true;
        }
        if (dst >= 0) {
            if (sol_move_ok(st, st->sel, st->sel_k, dst)) {
                sol_move(g, st, st->sel, st->sel_k, dst);
                game_sound_eat();
            } else {
                game_sound_hit();          /* card stays held for a retry */
            }
            wm_invalidate(g->win);
            return true;
        }
    }

    /* Otherwise select (and start dragging) whatever was clicked. */
    int src = sol_source_at(st, &gm, lx, ly);
    if (src == st->sel) {
        st->sel = -1;
        st->sel_k = -1;
        wm_invalidate(g->win);
        return true;
    }
    st->sel = -1;
    st->sel_k = -1;
    if (src >= 0 && sol_top_up(st, src) && sol_top(st, src) >= 0) {
        st->sel = src;
        st->sel_k = (src < 7) ? sol_run_start(st, src) : 0;
        st->drag = true;
        rect_t r = (src < 7) ? rect_make(gm.x[src], gm.tab_y, gm.cw, gm.ch)
                             : sol_top_row(&gm, src == SOL_WASTE ? 1 : 3 + (src - SOL_FOUND0));
        st->drag_x = lx;
        st->drag_y = ly;
        st->drag_offx = lx - r.x;
        st->drag_offy = ly - r.y;
        game_sound_eat();
    }
    wm_invalidate(g->win);
    return true;
}

/* ---- opener ------------------------------------------------------------- */

wm_window_t *game_open_solitaire(void) {
    wm_window_t *w = wm_create("Solitaire", 180, 30, 560, 620);
    if (!w) return NULL;

    game_t *g  = kzalloc(sizeof(game_t));
    sol_t  *st = kzalloc(sizeof(sol_t));
    if (!g || !st) {
        kfree(g);
        kfree(st);
        wm_destroy(w);
        return NULL;
    }

    sol_deal(st);
    g->name  = "Solitaire";
    g->key   = "solitaire";
    g->state = st;
    g->paint = solitaire_paint;
    g->event = solitaire_event;
    game_bind(g, w);
    return w;
}
