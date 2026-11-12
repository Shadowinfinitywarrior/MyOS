#include "game.h"
#include "games.h"
#include "wm.h"
#include "../lib/string.h"
#include "../kernel/timer.h"

/* =========================================================================
 * Games registry. Each launcher opens one game window; the service tick
 * below advances every live game at its fixed timestep, once per desktop
 * frame, and is registered with the desktop the same way the terminal's
 * service is (see term_register_service).
 * ====================================================================== */

typedef wm_window_t *(*game_launch_fn)(void);

typedef struct {
    const char    *name;
    game_launch_fn open;
} game_entry_t;

static const game_entry_t games[] = {
    { "Snake",       game_open_snake      },
    { "Tetris",      game_open_tetris     },
    { "2048",        game_open_2048       },
    { "Pong",        game_open_pong       },
    { "Breakout",    game_open_breakout   },
    { "Minesweeper", game_open_minesweeper },
    { "Tic-Tac-Toe", game_open_tictactoe  },
    { "Memory",      game_open_memory     },
    { "Sudoku",      game_open_sudoku     },
    { "Solitaire",   game_open_solitaire  },
    { "Flappy",      game_open_flappy     },
};
#define GAME_COUNT ((int)(sizeof(games) / sizeof(games[0])))

int games_count(void) { return GAME_COUNT; }
const char *games_name_at(int i) {
    if (i < 0 || i >= GAME_COUNT) return NULL;
    return games[i].name;
}

bool games_launch(const char *name) {
    for (int i = 0; i < GAME_COUNT; i++) {
        if (strcmp(games[i].name, name) == 0) {
            if (games[i].open) games[i].open();
            return true;
        }
    }
    return false;
}

/* One tick for every open game window. Games tag their window user data as
 * a game_t; other windows are skipped. */
static void games_service(void) {
    for (int i = 0; i < wm_window_count(); i++) {
        wm_window_t *w = wm_window_at(i);
        if (!w || !w->user) continue;
        game_t *g = (game_t *)w->user;
        if (!g->win || g->win != w) continue;   /* not a game window */
        if (w->flags & WF_MINIMIZED) continue;
        game_tick(g);
    }
}

void (*games_service_ptr)(void) = NULL;

void games_register_service(void) { games_service_ptr = games_service; }
