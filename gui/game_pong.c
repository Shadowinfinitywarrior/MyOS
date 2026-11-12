#include "game.h"
#include "games.h"
#include "theme.h"
#include "text.h"
#include "../kernel/heap.h"
#include "../drivers/keyboard.h"

/* Pong — player paddle (left) against a capped, slightly laggy AI (right).
 * First to 11 wins the match; won matches count as the high score. */

#define PONG_PAD_W      12
#define PONG_PAD_INSET  14
#define PONG_BALL       10
#define PONG_SPEED0     4      /* ball px/step at serve               */
#define PONG_SPEED_MAX  9
#define PONG_PAD_SPEED  6      /* player paddle px/step               */
#define PONG_AI_SPEED   4      /* slower than the ball: beatable      */
#define PONG_AI_REACT   12     /* steps between AI retargets           */
#define PONG_SERVE      45     /* steps the ball waits at center      */
#define PONG_WIN_SCORE  11
#define PONG_MARGIN     8      /* court inset inside the client       */

/* Bounce geometry: cos/sin * 10 for 60, 45, 30, 0, 30, 45, 60 degrees. */
static const int8_t ang_cos10[7] = { 5, 7, 9, 10, 9, 7, 5 };
static const int8_t ang_sin10[7] = { 9, 7, 5,  0, 5, 7, 9 };

typedef struct {
    game_clock_t clk;
    int  cw, ch;               /* court size (client minus margins)     */
    int  pw, ph;               /* paddle size                           */
    int  py;                   /* player paddle center y (client-local) */
    int  ai, ai_target;        /* AI paddle center y                    */
    int  bx, by;               /* ball center                           */
    int  vx, vy;               /* ball velocity, px/step                */
    int  speed;                /* current ball speed                    */
    int  dir;                  /* serve direction                       */
    int  serve;                /* steps until the ball launches         */
    int  react;                /* AI retarget countdown                 */
    int  pscore, oscore;       /* rally points                          */
    int  wins;                 /* matches won (the score)               */
    int  rally;                /* rallies since reset                   */
    bool reset_pending;
} pong_t;

/* ---- helpers ------------------------------------------------------------- */

static int iclamp(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static void draw_num(surface_t *s, const baked_font_t *f, int x, int y,
                     int v, color_t col) {
    char buf[12];
    int n = 0;
    if (v < 0) { buf[n++] = '-'; v = -v; }
    if (v == 0) buf[n++] = '0';
    char rev[10];
    int r = 0;
    while (v > 0 && r < 10) { rev[r++] = (char)('0' + v % 10); v /= 10; }
    while (r > 0) buf[n++] = rev[--r];
    buf[n] = '\0';
    text_draw(s, f, x, y, buf, col);
}

/* Playfield size in client-local coordinates (status strip excluded). */
static void field_size(const game_t *g, int *fw, int *fh) {
    if (!g || !g->win) { *fw = 0; *fh = 0; return; }
    *fw = g->win->frame.w - WM_BORDER_W * 2;
    *fh = g->win->frame.h - WM_BORDER_W * 2 - WM_TITLEBAR_H - 28;
}

/* ---- simulation ---------------------------------------------------------- */

static void pong_reset(game_t *g, bool fresh) {
    pong_t *st = (pong_t *)g->state;
    if (!st) return;
    int fw, fh;
    field_size(g, &fw, &fh);
    if (fw < PONG_MARGIN * 2 + 120) fw = PONG_MARGIN * 2 + 120;
    if (fh < PONG_MARGIN * 2 + 120) fh = PONG_MARGIN * 2 + 120;
    st->cw = fw - PONG_MARGIN * 2;
    st->ch = fh - PONG_MARGIN * 2;
    st->pw = PONG_PAD_W;
    st->ph = iclamp(st->ch / 5, 50, st->ch / 2);
    st->py = st->ch / 2;
    st->ai = st->ch / 2;
    st->ai_target = st->ch / 2;
    st->bx = st->cw / 2;
    st->by = st->ch / 2;
    st->vx = st->vy = 0;
    st->speed = PONG_SPEED0;
    st->serve = PONG_SERVE;
    st->react = PONG_AI_REACT;
    st->pscore = st->oscore = 0;
    st->rally = 0;
    if (fresh) st->wins = 0;
    st->dir = fresh ? 1 : -st->dir;
    g->score = st->wins;
    game_clock_init(&st->clk);
}

static void pong_serve(pong_t *st) {
    st->bx = st->cw / 2;
    st->by = st->ch / 2;
    st->vx = st->vy = 0;
    st->speed = PONG_SPEED0;
    st->serve = PONG_SERVE;
    st->dir = -st->dir;
    st->rally++;
}

/* Ball hit a paddle: direction is +1 (rightward) after a player hit. */
static void pong_bounce(pong_t *st, int pad_y, int to_right) {
    int hh = st->ph / 2;
    if (hh < 1) hh = 1;
    int idx = 3 + (st->by - pad_y) * 3 / hh;
    idx = iclamp(idx, 0, 6);
    int nvx = ang_cos10[idx] * st->speed / 10;
    if (nvx < 2) nvx = 2;
    int nvy = ang_sin10[idx] * st->speed / 10;
    if (st->by < pad_y) nvy = -nvy;
    else if (st->by == pad_y) nvy = (st->vy > 0) ? nvy : -nvy;
    if (nvy == 0) nvy = (st->rally & 1) ? 1 : -1;   /* never dead flat */
    st->vx = to_right ? nvx : -nvx;
    st->vy = nvy;
    if (st->speed < PONG_SPEED_MAX) st->speed++;
    game_sound_hit();
}

static void pong_point(game_t *g, bool ai_scored) {
    pong_t *st = (pong_t *)g->state;
    if (ai_scored) st->oscore++;
    else st->pscore++;
    if (st->pscore >= PONG_WIN_SCORE || st->oscore >= PONG_WIN_SCORE) {
        g->over = true;
        st->reset_pending = true;
        if (st->pscore >= PONG_WIN_SCORE) {
            st->wins++;
            g->score = st->wins;
            game_sound_win();
            game_new_score(g, st->wins);
        } else {
            game_sound_die();
        }
        return;
    }
    game_sound_die();
    pong_serve(st);
}

static void pong_launch(pong_t *st) {
    st->serve = 0;
    st->vx = st->dir * 3;
    st->vy = (st->rally & 1) ? 2 : -2;
}

static void pong_step(game_t *g) {
    pong_t *st = (pong_t *)g->state;
    int fw, fh;
    field_size(g, &fw, &fh);
    int cw = fw - PONG_MARGIN * 2;
    int chh = fh - PONG_MARGIN * 2;
    if (cw < 60 || chh < 100) return;           /* window too small: freeze */
    st->cw = cw;
    st->ch = chh;
    st->ph = iclamp(chh / 5, 50, chh / 2);
    int br = PONG_BALL / 2;
    int hh = st->ph / 2;

    /* Player paddle: arrows or W/S, only while the window has focus. */
    if (g->win->focused) {
        int mv = 0;
        if (keyboard_is_key_pressed(KEY_UP) || keyboard_is_key_pressed(KEY_W))
            mv -= PONG_PAD_SPEED;
        if (keyboard_is_key_pressed(KEY_DOWN) || keyboard_is_key_pressed(KEY_S))
            mv += PONG_PAD_SPEED;
        st->py += mv;
    }
    st->py = iclamp(st->py, hh, chh - hh);

    /* AI paddle: retargets every PONG_AI_REACT steps, moves at a capped
     * speed, and drifts back to center while the ball comes back. */
    if (--st->react <= 0) {
        st->react = PONG_AI_REACT;
        st->ai_target = (st->vx > 0) ? (st->by + 8) : (chh / 2);
        if (st->ai_target > chh - hh) st->ai_target = chh - hh;
        if (st->ai_target < hh) st->ai_target = hh;
    }
    {
        int d = st->ai_target - st->ai;
        d = iclamp(d, -PONG_AI_SPEED, PONG_AI_SPEED);
        st->ai += d;
    }
    st->ai = iclamp(st->ai, hh, chh - hh);

    /* Ball */
    if (st->serve > 0) {
        st->serve--;
        st->bx = cw / 2;
        st->by = chh / 2;
        if (st->serve == 0) pong_launch(st);
        return;
    }
    st->bx += st->vx;
    st->by += st->vy;
    if (st->by < br) { st->by = br; st->vy = -st->vy; }
    if (st->by > chh - br) { st->by = chh - br; st->vy = -st->vy; }

    {
        int pad_r = PONG_PAD_INSET + st->pw;         /* player right edge  */
        int ai_l = cw - PONG_PAD_INSET - st->pw;     /* AI left edge       */
        if (st->vx < 0 && st->bx - br <= pad_r && st->bx + br >= PONG_PAD_INSET &&
            st->by + br >= st->py - hh && st->by - br <= st->py + hh) {
            st->bx = pad_r + br;
            pong_bounce(st, st->py, 1);
        } else if (st->vx > 0 && st->bx + br >= ai_l &&
                   st->bx - br <= ai_l + st->pw &&
                   st->by + br >= st->ai - hh && st->by - br <= st->ai + hh) {
            st->bx = ai_l - br;
            pong_bounce(st, st->ai, 0);
        }
    }

    if (st->bx + br < 0) pong_point(g, true);
    else if (st->bx - br > cw) pong_point(g, false);
}

static void pong_tick(game_t *g) {
    pong_t *st = (pong_t *)g->state;
    if (!st || !g->win) return;
    if (g->over) { st->reset_pending = true; return; }
    if (st->reset_pending || g->score != st->wins) {
        /* Space/Enter after a finished match, or Game > New Game. */
        st->reset_pending = false;
        pong_reset(g, false);
        return;
    }
    int steps = game_clock_steps(&st->clk);
    for (int i = 0; i < steps; i++) {
        pong_step(g);
        if (g->over) break;
    }
}

/* ---- input --------------------------------------------------------------- */

static bool pong_event(game_t *g, const gui_event_t *e) {
    pong_t *st = (pong_t *)g->state;
    if (!st || !g->win) return false;
    if (e->type == EV_MOUSE_MOVE || e->type == EV_MOUSE_DOWN) {
        rect_t cs;
        wm_client_screen_rect(g->win, &cs);
        int my = e->y - cs.y - PONG_MARGIN;      /* client-local -> court */
        int hh = st->ph / 2;
        if (hh < 1) hh = 1;
        int fh = st->ch > 0 ? st->ch : 1;
        st->py = iclamp(my, hh, fh - hh);
        if (e->type == EV_MOUSE_DOWN && !g->over && !g->paused &&
            e->y >= cs.y && e->y < cs.y + fh + PONG_MARGIN * 2 &&
            st->serve > 0)
            st->serve = 1;                        /* click serves at once */
        return true;
    }
    return false;
}

/* ---- rendering ----------------------------------------------------------- */

static void pong_paint(game_t *g, surface_t *s, const rect_t *c) {
    pong_t *st = (pong_t *)g->state;
    if (!st) return;

    int play_h = c->h - 28;
    if (play_h < 8) play_h = 8;
    /* Playfield background; the framework paints the 28px status strip. */
    rect_t field = { c->x, c->y, c->w, play_h };
    surface_fill_rect(s, &field, TH_SURFACE);

    rect_t court;
    court.x = c->x + PONG_MARGIN;
    court.y = c->y + PONG_MARGIN;
    court.w = c->w - PONG_MARGIN * 2;
    court.h = play_h - PONG_MARGIN * 2;
    if (court.w < 120 || court.h < 120) {
        text_draw(s, font_ui(), c->x + 12, c->y + 12, "Window too small",
                  TH_TEXT_MUTED);
        return;
    }
    st->cw = court.w;
    st->ch = court.h;

    /* Court */
    surface_rounded_fill(s, &court, 8, TH_BG_DEEP);
    surface_rounded_outline(s, &court, 8, TH_BORDER, 1);

    /* Center circle + dashed net */
    int cx = court.x + court.w / 2;
    int cy = court.y + court.h / 2;
    int cr = court.w < court.h ? court.w : court.h;
    cr = cr / 6;
    if (cr < 12) cr = 12;
    if (cr > 60) cr = 60;
    surface_rounded_outline(s, &(rect_t){ cx - cr, cy - cr, cr * 2, cr * 2 },
                            cr, TH_BORDER, 1);
    for (int y = court.y + 8; y < court.y + court.h - 12; y += 24) {
        surface_rounded_fill(s, &(rect_t){ cx - 1, y, 2, 12 }, 1, TH_BORDER);
    }

    /* Scores */
    draw_num(s, font_bold_sized(24), court.x + 26, court.y + 10,
             st->pscore, TH_TEXT_PRIMARY);
    {
        char buf[8];
        int n = 0, v = st->oscore;
        if (v == 0) buf[n++] = '0';
        char rev[8];
        int r = 0;
        while (v > 0 && r < 7) { rev[r++] = (char)('0' + v % 10); v /= 10; }
        while (r > 0) buf[n++] = rev[--r];
        buf[n] = '\0';
        int w = text_width(font_bold_sized(24), buf);
        text_draw(s, font_bold_sized(24), court.x + court.w - 26 - w,
                  court.y + 10, buf, TH_TEXT_MUTED);
    }
    text_draw(s, font_ui(), court.x + 26, court.y + 42, "YOU", TH_TEXT_MUTED);
    {
        int w = text_width(font_ui(), "AI");
        text_draw(s, font_ui(), court.x + court.w - 26 - w, court.y + 42,
                  "AI", TH_TEXT_MUTED);
    }

    /* Player paddle (left) */
    int pad_x = court.x + PONG_PAD_INSET;
    int pw = st->pw > 0 ? st->pw : PONG_PAD_W;
    int phh = st->ph > 0 ? st->ph : 60;
    if (pw > court.w - PONG_PAD_INSET * 2) pw = court.w - PONG_PAD_INSET * 2;
    if (phh > court.h) phh = court.h;
    int py = iclamp(st->py, phh / 2, court.h - phh / 2);
    surface_rounded_fill(s, &(rect_t){ pad_x, court.y + py - phh / 2, pw, phh },
                         pw / 2, TH_ACCENT_PRIMARY);
    surface_rounded_outline(s, &(rect_t){ pad_x, court.y + py - phh / 2, pw, phh },
                            pw / 2, TH_BORDER, 1);

    /* AI paddle (right) */
    int ai_x = court.x + court.w - PONG_PAD_INSET - pw;
    int ay = iclamp(st->ai, phh / 2, court.h - phh / 2);
    surface_rounded_fill(s, &(rect_t){ ai_x, court.y + ay - phh / 2, pw, phh },
                         pw / 2, TH_BTN_MIN);
    surface_rounded_outline(s, &(rect_t){ ai_x, court.y + ay - phh / 2, pw, phh },
                            pw / 2, TH_BORDER, 1);

    /* Ball */
    int br = PONG_BALL / 2;
    int bx = iclamp(st->bx, 0, court.w);
    int by = iclamp(st->by, 0, court.h);
    surface_rounded_fill(s, &(rect_t){ court.x + bx - br, court.y + by - br,
                                       PONG_BALL, PONG_BALL },
                         PONG_BALL / 2, TH_TEXT_PRIMARY);

    /* Serving hint */
    if (st->serve > 0 && !g->paused && !g->over) {
        const char *hint = "Space or click to serve";
        int w = text_width(font_ui(), hint);
        text_draw(s, font_ui(), cx - w / 2, cy + cr + 18, hint,
                  TH_TEXT_MUTED);
    }

    if (g->paused) {
        const char *p = "Paused";
        int w = text_width(font_bold_sized(18), p);
        text_draw(s, font_bold_sized(18), cx - w / 2, cy - 12, p,
                  TH_TEXT_PRIMARY);
    }

    if (g->over) {
        bool won = st->pscore >= PONG_WIN_SCORE;
        rect_t panel = { cx - 130, cy - 46, 260, 92 };
        if (panel.x < court.x + 6) panel.x = court.x + 6;
        if (panel.y < court.y + 6) panel.y = court.y + 6;
        surface_rounded_fill(s, &panel, 8, TH_SURFACE);
        surface_rounded_outline(s, &panel, 8, TH_BORDER, 1);
        const char *msg = won ? "YOU WIN!" : "AI WINS";
        color_t mc = won ? TH_TERM_OK : TH_BTN_CLOSE;
        int w = text_width(font_bold_sized(24), msg);
        text_draw(s, font_bold_sized(24), cx - w / 2, panel.y + 14, msg, mc);
        char line[24];
        int n = 0;
        const char *lbl = "Rally ";
        for (int i = 0; lbl[i]; i++) line[n++] = lbl[i];
        /* pscore - oscore */
        char tmp[8];
        int t = 0, v = st->pscore;
        if (v == 0) tmp[t++] = '0';
        while (v > 0 && t < 7) { tmp[t++] = (char)('0' + v % 10); v /= 10; }
        while (t > 0) line[n++] = tmp[--t];
        line[n++] = ' '; line[n++] = '-'; line[n++] = ' ';
        t = 0; v = st->oscore;
        if (v == 0) tmp[t++] = '0';
        while (v > 0 && t < 7) { tmp[t++] = (char)('0' + v % 10); v /= 10; }
        while (t > 0) line[n++] = tmp[--t];
        line[n] = '\0';
        const char *sub = "Space to play again";
        w = text_width(font_ui(), line);
        text_draw(s, font_ui(), cx - w / 2, panel.y + 48, line, TH_TEXT_SECONDARY);
        w = text_width(font_ui(), sub);
        text_draw(s, font_ui(), cx - w / 2, panel.y + 68, sub, TH_TEXT_MUTED);
    }
}

/* ---- launcher ------------------------------------------------------------ */

wm_window_t *game_open_pong(void) {
    wm_window_t *w = wm_create("Pong", 220, 40, 420, 420);
    if (!w) return NULL;
    game_t *g = kzalloc(sizeof(game_t));
    if (!g) { wm_destroy(w); return NULL; }
    pong_t *st = kzalloc(sizeof(pong_t));
    if (!st) { kfree(g); wm_destroy(w); return NULL; }
    g->name = "Pong";
    g->key = "pong";
    g->state = st;
    g->paint = pong_paint;
    g->event = pong_event;
    g->tick = pong_tick;
    g->win = w;                 /* so the first reset sees the real size */
    pong_reset(g, true);
    game_bind(g, w);
    return w;
}
