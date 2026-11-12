#include "game.h"
#include "games.h"
#include "theme.h"
#include "text.h"
#include "../lib/string.h"
#include "../kernel/heap.h"

/* =========================================================================
 * 2048 — 4x4 sliding-tile merge. Arrow keys slide a line; equal tiles merge
 * once per move per tile; every successful move spawns a 2 (90%) or 4 (10%).
 * Score is the sum of merges, reaching 2048 wins (game_sound_win, play may
 * continue), no legal move ends the game. The shared framework draws the
 * score strip on the bottom 28px of the client and restarts on Space/Enter,
 * so the grid stays above that strip.
 * ====================================================================== */

#define G2048_DIM   4
#define G2048_STRIP 28

typedef struct {
    uint32_t  tile[G2048_DIM][G2048_DIM];
    uint32_t  rng;
    int       score;          /* mirror of g->score */
    bool      won;            /* 2048 reached: the chime played once */
    bool      show_win;       /* victory banner visible until a move */
    bool      dead;
    game_t   *g;
} g2048_t;

/* ---- helpers ------------------------------------------------------------ */

static uint32_t g2_rand(g2048_t *t) {
    t->rng = t->rng * 1103515245u + 12345u;
    return (t->rng >> 16) & 0x7fffu;
}

/* The empty-cell list is bounded by the 4x4 grid. */
static bool g2_spawn(g2048_t *t) {
    int idx[G2048_DIM * G2048_DIM];
    int n = 0;
    for (int r = 0; r < G2048_DIM; r++) {
        for (int c = 0; c < G2048_DIM; c++) {
            if (!t->tile[r][c]) idx[n++] = r * G2048_DIM + c;
        }
    }
    if (n == 0) return false;
    uint32_t k = g2_rand(t) % (uint32_t)n;
    uint32_t v = (g2_rand(t) % 100u < 90u) ? 2u : 4u;
    t->tile[idx[k] / G2048_DIM][idx[k] % G2048_DIM] = v;
    return true;
}

/* Compact `v` towards index 0, merging equal neighbours once each; returns
 * the points scored. */
static uint32_t g2_slide(uint32_t *v) {
    uint32_t tmp[G2048_DIM];
    int n = 0;
    for (int i = 0; i < G2048_DIM; i++)
        if (v[i]) tmp[n++] = v[i];
    uint32_t pts = 0;
    int w = 0;
    for (int i = 0; i < n; ) {
        if (i + 1 < n && tmp[i] == tmp[i + 1]) {
            uint32_t m = tmp[i] * 2;
            v[w++] = m;
            pts += m;
            i += 2;                      /* merged tile cannot merge again */
        } else {
            v[w++] = tmp[i];
            i++;
        }
    }
    for (; w < G2048_DIM; w++) v[w] = 0;
    return pts;
}

/* dir: 0=left 1=up 2=right 3=down. Right/down gather their line reversed so
 * one slide pass serves all four directions. */
static void g2_map(int dir, int i, int k, int *r, int *c) {
    int kk = (dir == 2 || dir == 3) ? (G2048_DIM - 1 - k) : k;
    if (dir == 0 || dir == 2) { *r = i;  *c = kk; }
    else                     { *r = kk; *c = i;  }
}

static bool g2_has(const g2048_t *t, uint32_t v) {
    for (int r = 0; r < G2048_DIM; r++)
        for (int c = 0; c < G2048_DIM; c++)
            if (t->tile[r][c] == v) return true;
    return false;
}

static bool g2_any_moves(const g2048_t *t) {
    for (int r = 0; r < G2048_DIM; r++) {
        for (int c = 0; c < G2048_DIM; c++) {
            uint32_t v = t->tile[r][c];
            if (!v) return true;
            if (c + 1 < G2048_DIM && t->tile[r][c + 1] == v) return true;
            if (r + 1 < G2048_DIM && t->tile[r + 1][c] == v) return true;
        }
    }
    return false;
}

static void g2_move(g2048_t *t, int dir) {
    if (t->dead) return;
    uint32_t line[G2048_DIM];
    bool moved = false;
    uint32_t pts = 0;

    for (int i = 0; i < G2048_DIM; i++) {
        for (int k = 0; k < G2048_DIM; k++) {
            int r, c;
            g2_map(dir, i, k, &r, &c);
            line[k] = t->tile[r][c];
        }
        pts += g2_slide(line);
        for (int k = 0; k < G2048_DIM; k++) {
            int r, c;
            g2_map(dir, i, k, &r, &c);
            if (t->tile[r][c] != line[k]) moved = true;
            t->tile[r][c] = line[k];
        }
    }
    if (!moved) return;

    if (pts > 0) {
        game_new_score(t->g, t->g->score + (int)pts);
        t->score = t->g->score;
        game_sound_eat();
    }
    g2_spawn(t);
    if (!t->won && g2_has(t, 2048)) {
        t->won = true;
        t->show_win = true;
        game_sound_win();
    }
    if (!g2_any_moves(t)) {
        t->dead = true;
        t->g->over = true;
        game_sound_die();
    }
}

static void g2_reset(g2048_t *t) {
    memset(t->tile, 0, sizeof(t->tile));
    t->won = false;
    t->show_win = false;
    t->dead = false;
    t->score = 0;
    t->g->score = 0;
    t->rng = timer_get_ms() * 2654435761u + 7u;
    g2_spawn(t);
    g2_spawn(t);
}

/* The framework restarts (Space/Enter after over, Game > New) without telling
 * the game: a dead board whose `over` flag was cleared, or a score rewound
 * behind our mirror, both mean "start over". 2048 is event-driven, so the
 * tick only watches for that. */
static void g2_tick(game_t *g) {
    g2048_t *t = (g2048_t *)g->state;
    if (!t) return;
    if ((t->dead && !g->over) || g->score != t->score) g2_reset(t);
}

static bool g2_event(game_t *g, const gui_event_t *e) {
    g2048_t *t = (g2048_t *)g->state;
    if (!t || e->type != EV_KEY_DOWN) return false;
    if (g->paused || t->dead) return false;

    switch (e->keycode) {
    case GUIKEY_LEFT:  t->show_win = false; g2_move(t, 0); return true;
    case GUIKEY_UP:    t->show_win = false; g2_move(t, 1); return true;
    case GUIKEY_RIGHT: t->show_win = false; g2_move(t, 2); return true;
    case GUIKEY_DOWN:  t->show_win = false; g2_move(t, 3); return true;
    default: return false;
    }
}

/* ---- painting ----------------------------------------------------------- */

/* Tile colours cycle through the theme tokens so distinct values stay
 * distinguishable and every fill stays readable on TH_SURFACE. */
static color_t g2_tile_color(uint32_t v) {
    switch (v) {
    case 2:    return TH_SURFACE;
    case 4:    return TH_SURFACE_ALT;
    case 8:    return TH_TERM_OK;
    case 16:   return TH_TERM_WARN;
    case 32:   return TH_TERM_ERR;
    case 64:   return TH_ACCENT_PRIMARY;
    case 128:  return TH_TERM_OK;
    case 256:  return TH_TERM_WARN;
    case 512:  return TH_TERM_ERR;
    case 1024: return TH_ACCENT_PRIMARY;
    case 2048: return TH_TERM_OK;
    default:   return TH_TERM_ERR;
    }
}

/* Dark ink on bright tiles, light ink on dark ones, from luminance alone, so
 * the numbers stay readable in both the dark and the light theme. */
static color_t g2_ink(color_t tile) {
    int r = (int)((tile >> 16) & 0xFFu);
    int g = (int)((tile >> 8) & 0xFFu);
    int b = (int)(tile & 0xFFu);
    int lum = (r * 299 + g * 587 + b * 114) / 1000;
    return lum >= 140 ? RGB(0x12, 0x18, 0x22) : RGB(0xF4, 0xF7, 0xFB);
}

static int g2_utoa(uint32_t v, char *buf) {
    char tmp[12];
    int n = 0, m = 0;
    if (v == 0) tmp[m++] = '0';
    while (v > 0 && m < 11) { tmp[m++] = (char)('0' + v % 10); v /= 10; }
    while (m > 0) buf[n++] = tmp[--m];
    buf[n] = '\0';
    return n;
}

static void g2_overlay(surface_t *s, int cx, int cy,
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

static void g2_paint(game_t *g, surface_t *s, const rect_t *c) {
    g2048_t *t = (g2048_t *)g->state;
    if (!t) return;

    int play_h = c->h - G2048_STRIP;
    if (play_h < 40) play_h = 40;
    rect_t view = { c->x, c->y, c->w, play_h };
    surface_fill_rect(s, &view, TH_SURFACE);

    int total = (c->w < play_h ? c->w : play_h) - 8;
    if (total < G2048_DIM * 20 + 40) {
        text_draw(s, font_ui(), c->x + 12, c->y + 12,
                  "Enlarge the window to play", TH_TEXT_MUTED);
        return;
    }

    int gap = 8;
    int cell = (total - gap * 5) / G2048_DIM;
    int bw = G2048_DIM * cell + gap * 5;
    int bx = c->x + (c->w - bw) / 2;
    int by = c->y + (play_h - bw) / 2;

    rect_t board = { bx, by, bw, bw };
    surface_rounded_fill(s, &board, 8, TH_SURFACE_ALT);
    surface_rounded_outline(s, &board, 8, TH_BORDER, 1);

    for (int r = 0; r < G2048_DIM; r++) {
        for (int col = 0; col < G2048_DIM; col++) {
            int x = bx + gap + col * (cell + gap);
            int y = by + gap + r * (cell + gap);
            rect_t q = { x, y, cell, cell };
            uint32_t v = t->tile[r][col];
            if (!v) {
                surface_rounded_fill(s, &q, 6, TH_SURFACE);
                continue;
            }
            color_t tc = g2_tile_color(v);
            surface_rounded_fill(s, &q, 6, tc);
            char buf[12];
            g2_utoa(v, buf);
            const baked_font_t *f = cell >= 56 ? font_bold() : font_ui();
            int tw = text_width(f, buf);
            int th = text_height(f);
            text_draw(s, f, x + (cell - tw) / 2, y + (cell - th) / 2, buf,
                      g2_ink(tc));
        }
    }

    if (g->over) {
        g2_overlay(s, bx + bw / 2, by + bw / 2, "GAME OVER", "Space restarts");
    } else if (t->show_win) {
        g2_overlay(s, bx + bw / 2, by + bw / 2, "2048!", "You win - keep going");
    } else if (g->paused) {
        g2_overlay(s, bx + bw / 2, by + bw / 2, "PAUSED", NULL);
    }
}

wm_window_t *game_open_2048(void) {
    wm_window_t *w = wm_create("2048", 160, 60, 380, 460);
    if (!w) return NULL;

    game_t *g = kzalloc(sizeof(game_t));
    if (!g) { wm_destroy(w); return NULL; }
    g2048_t *t = kzalloc(sizeof(g2048_t));
    if (!t) { kfree(g); wm_destroy(w); return NULL; }

    g->name = "2048";
    g->key  = "2048";
    g->state = t;
    g->paint = g2_paint;
    g->event = g2_event;
    g->tick  = g2_tick;
    t->g = g;
    g2_reset(t);

    game_bind(g, w);
    return w;
}
