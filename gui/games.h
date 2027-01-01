#ifndef GUI_GAMES_H
#define GUI_GAMES_H

#include "wm.h"

/* Phase 5 games. Each opener creates a window, builds its state, and calls
 * game_bind() from gui/game.h to wire the shared hooks. */

wm_window_t *game_open_snake(void);
wm_window_t *game_open_tetris(void);
wm_window_t *game_open_2048(void);
wm_window_t *game_open_pong(void);
wm_window_t *game_open_breakout(void);
wm_window_t *game_open_minesweeper(void);
wm_window_t *game_open_tictactoe(void);
wm_window_t *game_open_memory(void);
wm_window_t *game_open_sudoku(void);
wm_window_t *game_open_solitaire(void);
wm_window_t *game_open_flappy(void);

/* Registry helpers used by the desktop's Start menu and launcher. */
int  games_count(void);
const char *games_name_at(int i);
bool games_launch(const char *name);
void games_register_service(void);
extern void (*games_service_ptr)(void);

#endif
