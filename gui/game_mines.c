#include "game.h"
#include "games.h"
#include "theme.h"
#include "text.h"

/* Minesweeper — Phase 5 stub. Replace this whole file in the games wave. */
static void stub_paint(wm_window_t *win, surface_t *s, const rect_t *c) {
    (void)win;
    surface_fill_rect(s, c, TH_SURFACE);
    text_draw(s, font_bold(), c->x + 24, c->y + 24, "Minesweeper", TH_TEXT_PRIMARY);
    text_draw(s, font_ui(), c->x + 24, c->y + 52, "Not implemented yet", TH_TEXT_MUTED);
}

wm_window_t *game_open_minesweeper(void) {
    wm_window_t *w = wm_create("Minesweeper", 160, 60, 400, 460);
    if (!w) return NULL;
    w->paint = stub_paint;
    return w;
}
