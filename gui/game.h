#ifndef GUI_GAME_H
#define GUI_GAME_H

#include "wm.h"
#include "surface.h"
#include "../kernel/timer.h"

/* =========================================================================
 * MyOS game framework (Phase 5)
 *
 * A game is a WM window with three hooks: paint, event, tick. The framework
 * owns the fixed-timestep loop (accumulator over timer_get_ms), pause, the
 * score/best display, high-score persistence in the VFS, and the standard
 * menu bar (Game: New / Pause / High Scores / Quit, Help: Controls).
 *
 * Each game lives in its own gui/game_<name>.c and implements the hooks;
 * gui/games.c registers the launcher used by the Start menu.
 * ====================================================================== */

#define GAME_FPS_HZ     60
#define GAME_STEP_MS    (1000 / GAME_FPS_HZ)
#define GAME_TITLE_MAX  48

/* Fixed-timestep driver: call game_step_begin() once per frame, then run
 * your simulation once per GAME_STEP_MS of accumulated time. */
typedef struct {
    uint32_t last_ms;
    uint32_t acc;
} game_clock_t;

void     game_clock_init(game_clock_t *c);
/* Returns how many fixed steps to simulate this frame (0 on the first call
 * after a long stall is clamped to 3 so a breakpoint cannot fast-forward). */
int      game_clock_steps(game_clock_t *c);

/* High scores: "<best>\n" text under /nova/games/<key>.hi (falls back to the
 * ramfs copy when NovaFS is absent). Returns 0 when no file exists yet. */
int      game_high_load(const char *key);
void     game_high_save(const char *key, int best);

typedef struct game {
    wm_window_t *win;
    const char  *name;          /* display name, e.g. "Snake"            */
    const char  *key;           /* high-score file key, e.g. "snake"     */
    int          score;
    int          best;
    bool         paused;
    bool         over;          /* game finished; Space/Enter restarts   */
    bool         quit;          /* window asked to close                 */

    void  (*paint)(struct game *g, surface_t *s, const rect_t *c);
    bool  (*event)(struct game *g, const gui_event_t *e);
    void  (*tick)(struct game *g);          /* one fixed step            */
    void  (*reset)(struct game *g);         /* Game > New: rebuild board  */
    void  (*on_close)(struct game *g);      /* optional                  */
    void  *state;                           /* game-private, kzalloc'd   */
} game_t;

/* Lifecycle. Games allocate their own state in their opener and call
 * game_bind() at the end: it wires the window hooks and the menu bar. */
void     game_bind(game_t *g, wm_window_t *w);
void     game_tick(game_t *g);              /* one frame: steps + paint  */
void     game_new_score(game_t *g, int s);  /* updates best + persists   */
void     game_request_quit(game_t *g);
bool     game_menu_build(game_t *g);        /* builds the standard bar   */

/* Status strip drawn at the bottom of every game window: score, best,
 * paused/over hints. Games draw their board above it. */
void     game_draw_status(game_t *g, surface_t *s, const rect_t *c);

/* Sound helpers (PC speaker; silently no-op when unavailable). */
void     game_sound_eat(void);
void     game_sound_hit(void);
void     game_sound_die(void);
void     game_sound_win(void);

#endif
