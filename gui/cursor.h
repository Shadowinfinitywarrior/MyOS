#ifndef GUI_CURSOR_H
#define GUI_CURSOR_H

#include "blit.h"
#include "input.h"

/* Software mouse pointer.
 *
 * QEMU hands the guest a PS/2 relative mouse, so nothing draws a cursor for us
 * and the desktop must render its own. Each shape is a 12x19 ASCII bitmap
 * ('#' = outline, '*' = body, 'X' = outline, '.' = transparent) composited on
 * top of everything else, plus a soft drop shadow. Bitmaps are pre-baked and
 * rendering is procedural, so no frame allocates anything.
 */

#define CURSOR_W 12
#define CURSOR_H 19

typedef enum {
    CUR_ARROW = 0,
    CUR_HAND,
    CUR_IBEAM,
    CUR_RESIZE_H,
    CUR_RESIZE_V,
    CUR_RESIZE_NWSE,
    CUR_RESIZE_NESW,
    CUR_MOVE          /* appended: existing ordinals stay stable */
} cursor_shape_t;

/* Interaction context the desktop/WM asks for. The cursor keeps the requested
 * shape while the pointer is still, so a hover over a text field or a resize
 * edge shows the new shape without needing a mouse move first. */
typedef enum {
    CUR_CTX_NORMAL = 0,
    CUR_CTX_HAND,         /* clickable element (button, link, icon)  */
    CUR_CTX_TEXT,         /* text fields, terminal grid               */
    CUR_CTX_MOVE,         /* window title bar drag                   */
    CUR_CTX_RESIZE_H,     /* left/right window edges                 */
    CUR_CTX_RESIZE_V,     /* top/bottom window edges                 */
    CUR_CTX_RESIZE_NWSE,  /* NW/SE window corners                    */
    CUR_CTX_RESIZE_NESW   /* NE/SW window corners                    */
} cursor_context_t;

void cursor_init(void);
void cursor_set_shape(cursor_shape_t s);
cursor_shape_t cursor_shape(void);
void cursor_set_hotspot(int x, int y);

/* Context setters: pick the shape for the current interaction together with its
 * default hotspot. An explicit cursor_set_hotspot() afterwards still wins. */
void cursor_set_context(cursor_context_t ctx);
cursor_context_t cursor_context(void);

/* Draw the cursor at its current position, with a soft shadow. */
void cursor_draw(void);
void cursor_erase(void);

#endif