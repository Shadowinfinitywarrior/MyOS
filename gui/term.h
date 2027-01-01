#ifndef GUI_TERM_H
#define GUI_TERM_H

#include "wm.h"
#include "../kernel/vtty.h"

/* A terminal window bound to a virtual terminal.
 *
 * The window does not implement a shell. It renders a vty's character grid and
 * forwards keystrokes into that vty's input ring; the ring-3 shell writes its
 * output through the console fd, which the syscall layer routes to the same
 * vty. That is why the terminal needs no new syscalls to be useful.
 */

typedef struct term_window {
    vtty_t      *vty;
    uint32_t     last_revision;
    /* Blink phase for the cursor. */
    uint32_t     blink_tick;
    bool         cursor_on;
    bool         caret_underline;  /* underline caret instead of block */
    int          scroll_top;   /* first visible row (for scrollback) */

    /* Text selection. Anchor is where the drag/Shift started, head is the
     * moving end; both are vty grid coordinates so the selection survives
     * scrolling. sel_on is cleared whenever a key is not a selection key. */
    bool         sel_on;
    bool         sel_drag;
    bool         follow;       /* view sticks to the live bottom of the grid */
    int          sel_ar, sel_ac;
    int          sel_hr, sel_hc;
} term_window_t;

wm_window_t *term_open(const char *title);
void         term_attach(wm_window_t *w, vtty_t *vty);
vtty_t      *term_vty_of(wm_window_t *w);
void         term_notify_dirty(wm_window_t *w);

/* Caret shape: block (default) or underline. Applies to every terminal. */
void         term_set_caret_underline(bool on);
bool         term_caret_underline(void);

/* Launch the real ring-3 shell into a new terminal window. */
wm_window_t *term_open_shell(void);

/* Repaint-on-change pass over every terminal window; called each frame by the
 * desktop. Registered through term_register_service so term.c does not depend
 * on desktop.c. */
void term_register_service(void);
extern void (*term_service_ptr)(void);

#endif
