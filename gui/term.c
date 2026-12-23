#include "term.h"
#include "theme.h"
#include "text.h"
#include "../lib/string.h"
#include "../kernel/heap.h"
#include "clipboard.h"
#include "../kernel/process.h"
#include "../kernel/timer.h"
#include "../drivers/keyboard.h"

void kprintf(const char *fmt, ...);

/* Embedded user ELFs, produced by the Makefile's ld -r -b binary embed. */
extern const uint8_t _binary_build_user_sh_elf_start[];
extern const uint8_t _binary_build_user_sh_elf_end[];

#define TERM_PAD_X 10
#define TERM_PAD_Y 8
#define CURSOR_BLINK_MS 530
#define TERM_MAX_LINES 1000  /* Safety limit */

static term_window_t *term_of(wm_window_t *w) { return (term_window_t *)w->user; }

/* Grid rows that fit the current client area. */
static int term_visible_rows(wm_window_t *w) {
    int rows = (w->client.h - TERM_PAD_Y * 2) / 15;
    return rows < 1 ? 1 : rows;
}

/* Highest scroll_top: the live view ends at the cursor row, so scrollback is
 * whatever history sits above it (the grid has no separate scrollback ring). */
static int term_scroll_max(wm_window_t *w) {
    term_window_t *t = term_of(w);
    if (!t || !t->vty) return 0;
    int maxs = t->vty->cy - term_visible_rows(w) + 1;
    return maxs < 0 ? 0 : maxs;
}

/* ---- text selection ------------------------------------------------------ */

#define TERM_CELL_W 8
#define TERM_CELL_H 15

/* Normalised (row/col) start and end of the selection: start <= end. */
static void sel_norm(term_window_t *t, int *ar, int *br, int *ac, int *bc) {
    int r0 = t->sel_ar, r1 = t->sel_hr;
    int c0 = t->sel_ac, c1 = t->sel_hc;
    if (r1 < r0 || (r1 == r0 && c1 < c0)) {
        int tr = r0; r0 = r1; r1 = tr;
        int tc = c0; c0 = c1; c1 = tc;
    }
    *ar = r0; *br = r1; *ac = c0; *bc = c1;
}

static bool sel_cell_on(term_window_t *t, int row, int col) {
    if (!t->sel_on) return false;
    int r0, r1, c0, c1;
    sel_norm(t, &r0, &r1, &c0, &c1);
    if (row < r0 || row > r1) return false;
    if (row == r0 && col < c0) return false;
    if (row == r1 && col >= c1) return false;
    return true;
}

static void sel_clear(term_window_t *t) {
    t->sel_on = false;
    t->sel_drag = false;
}

static void sel_extend_to(term_window_t *t, int row, int col) {
    if (row < 0) row = 0;
    if (row >= VTTY_ROWS) row = VTTY_ROWS - 1;
    if (col < 0) col = 0;
    if (col >= VTTY_COLS) col = VTTY_COLS - 1;
    t->sel_hr = row;
    t->sel_hc = col;
    t->sel_on = (row != t->sel_ar || col != t->sel_ac);
}

static int sel_row_end(vtty_t *v, int row) {
    if (row < 0 || row >= VTTY_ROWS) return 0;
    vtty_cell_t *cells = vtty_row(v, row);
    int last = 0;
    for (int c = 0; c < VTTY_COLS; c++)
        if (cells[c].ch && cells[c].ch != ' ') last = c;
    return last;
}

static void sel_point(term_window_t *t, wm_window_t *w, int sx, int sy,
                      int *row, int *col) {
    rect_t c;
    wm_client_screen_rect(w, &c);
    int col_x = (sx - (c.x + TERM_PAD_X)) / TERM_CELL_W;
    int row_y = t->scroll_top + (sy - (c.y + TERM_PAD_Y)) / TERM_CELL_H;
    if (col_x < 0) col_x = 0;
    if (col_x >= VTTY_COLS) col_x = VTTY_COLS - 1;
    if (row_y < 0) row_y = 0;
    if (row_y >= VTTY_ROWS) row_y = VTTY_ROWS - 1;
    *row = row_y;
    *col = col_x;
}

/* Flatten the selection into a NUL-terminated buffer (rows joined with '\n',
 * trailing blanks trimmed). Caller frees. */
static char *sel_extract(term_window_t *t) {
    vtty_t *v = t->vty;
    if (!t->sel_on || !v) return NULL;
    int r0, r1, c0, c1;
    sel_norm(t, &r0, &r1, &c0, &c1);
    size_t cap = (size_t)(r1 - r0 + 1) * (VTTY_COLS + 2);
    char *buf = (char *)kmalloc(cap);
    if (!buf) return NULL;
    size_t n = 0;
    for (int r = r0; r <= r1; r++) {
        if (r < 0 || r >= VTTY_ROWS) continue;
        vtty_cell_t *cells = vtty_row(v, r);
        int lo = (r == r0) ? c0 : 0;
        int hi = (r == r1) ? c1 : VTTY_COLS;
        if (lo < 0) lo = 0;
        if (hi > VTTY_COLS) hi = VTTY_COLS;
        int last = lo - 1;
        for (int c = lo; c < hi; c++)
            if (cells[c].ch && cells[c].ch != ' ') last = c;
        for (int c = lo; c <= last && n + 1 < cap; c++) {
            uint32_t ch = cells[c].ch ? cells[c].ch : ' ';
            buf[n++] = (ch < 0x80) ? (char)ch : '?';
        }
        if (r < r1 && n + 1 < cap) buf[n++] = '\n';
    }
    buf[n] = '\0';
    if (n == 0) { kfree(buf); return NULL; }
    return buf;
}

static void sel_copy(term_window_t *t) {
    char *text = sel_extract(t);
    if (!text) return;
    if (clipboard_set_text(text))
        kprintf("[CLIP] terminal copied %u bytes\n", (unsigned)strlen(text));
    else
        kprintf("[CLIP] copy failed (out of memory)\n");
    kfree(text);
}

static void sel_paste(term_window_t *t) {
    const char *text = clipboard_get_text();
    if (!text || !text[0]) {
        kprintf("[CLIP] paste: clipboard empty\n");
        return;
    }
    for (const char *p = text; *p; p++) {
        if (*p == '\r') continue;
        vtty_push_char(t->vty, *p);
    }
    kprintf("[CLIP] terminal pasted %u bytes\n", (unsigned)strlen(text));
}

/* Palette index -> theme colour. The vty stores SGR indices 0..15, so the
 * bright variant is chosen by the index itself (90-97 wrote 8..15); the old
 * "always bright" flag flattened 30-37 onto their bright twins and painted the
 * default white as dim grey. Bold promotes a normal colour to its bright twin,
 * which is what a VGA text mode did. */
static color_t term_palette(int idx, uint8_t attr) {
    if (idx == VGA_BRIGHT_BLACK) return TH_TEXT_DIM;
    if (idx == VGA_BLACK) return TH_TERM_BG;   /* fg 0 == terminal background */
    bool bright = (idx >= 8) || ((attr & VTTY_ATTR_BOLD) && idx < 8);
    color_t c = vga_color_rgb(idx, bright);
    if (attr & VTTY_ATTR_DIM) c = TH_TEXT_DIM;
    return c;
}

/* Scrollbar track + thumb sized to the visible fraction of the grid. */
static void term_paint_scrollbar(wm_window_t *w, surface_t *s, const rect_t *client) {
    term_window_t *t = term_of(w);
    if (!t || !t->vty) return;
    int maxs = term_scroll_max(w);
    if (maxs <= 0) return;   /* everything fits: no scrollbar at all */
    int rows = term_visible_rows(w);

    rect_t track = { client->x + client->w - 6, client->y + 4, 3, client->h - 8 };
    if (track.h < 12) return;
    surface_rounded_fill(s, &track, 1, TH_BORDER);

    int total = rows + maxs;
    int thumb_h = (track.h * rows) / total;
    if (thumb_h < 12) thumb_h = 12;
    if (thumb_h > track.h) thumb_h = track.h;
    int span = track.h - thumb_h;
    int ty = track.y + (span * t->scroll_top) / maxs;
    rect_t thumb = { track.x, ty, track.w, thumb_h };
    surface_rounded_fill(s, &thumb, 1, TH_TEXT_DIM);
}

static void term_paint(wm_window_t *w, surface_t *s, const rect_t *client) {
    term_window_t *t = term_of(w);
    if (!t || !t->vty) {
        surface_fill_rect(s, client, TH_TERM_BG);
        return;
    }
    vtty_t *v = t->vty;
    const baked_font_t *f = font_mono();
    int cw = 8, ch = 15;
    int cols = (client->w - TERM_PAD_X * 2) / cw;
    int rows = term_visible_rows(w);
    if (cols < 1) cols = 1;
    if (cols > VTTY_COLS) cols = VTTY_COLS;

    /* Keep the shell's wrap width in sync with the window: the vty wraps at
     * v->cols, so a resized window must retell it how wide the grid now is. */
    if (v->cols != cols) v->cols = cols;

    int maxs = term_scroll_max(w);
    if (t->scroll_top > maxs) t->scroll_top = maxs;   /* history shrinks: clamp */
    if (t->scroll_top < 0) t->scroll_top = 0;

    surface_fill_rect(s, client, TH_TERM_BG);

    /* Grid rendering. Rows above the visible window come from scrollback, so
     * a long command's output can be paged with the mouse wheel. */
    int first = t->scroll_top;
    for (int r = 0; r < rows; r++) {
        int gy = first + r;
        int py = client->y + TERM_PAD_Y + r * ch;
        if (gy >= VTTY_ROWS) break;
        vtty_cell_t *cells = vtty_row(v, gy);
        for (int c = 0; c < cols; c++) {
            int gx = c;
            if (gx >= VTTY_COLS) break;
            vtty_cell_t *cell = &cells[gx];
            int px = client->x + TERM_PAD_X + c * cw;
            bool cursor_here = (gx == v->cx && gy == v->cy &&
                                t->cursor_on && v->cursor_visible);

            int fgi = cell->fg, bgi = cell->bg;
            if (cell->attr & VTTY_ATTR_REVERSE) {
                int swap = fgi; fgi = bgi; bgi = swap;
            }
            color_t fg = term_palette(fgi, cell->attr);
            color_t bg = TH_TERM_BG;
            bool fill_bg = (bgi != VGA_BLACK);
            if (fill_bg) bg = term_palette(bgi, 0);

            bool sel = sel_cell_on(t, gy, c);
            if (sel) {
                fg = TH_TEXT_PRIMARY;
                bg = TH_SELECTION;
                fill_bg = true;
            }
            if (fill_bg && !cursor_here) {
                rect_t cellr = { px, py, cw, ch };
                surface_fill_rect(s, &cellr, bg);
            }

            if (cursor_here) {
                if (t->caret_underline) {
                    if (cell->ch && cell->ch != ' ')
                        text_draw_cp(s, f, px, py, cell->ch, fg);
                    rect_t ul = { px, py + ch - 3, cw, 2 };
                    surface_fill_rect(s, &ul, TH_TERM_CURSOR);
                } else {
                    rect_t bgc = { px, py, cw, ch };
                    surface_fill_rect(s, &bgc, TH_TERM_CURSOR);
                    /* Block caret: the glyph stays readable in inverse video. */
                    if (cell->ch && cell->ch != ' ')
                        text_draw_cp(s, f, px, py, cell->ch, RGB(0xFF, 0xFF, 0xFF));
                }
            } else if (cell->ch && cell->ch != ' ') {
                /* One codepoint per cell, and the cell owns the position, so
                 * draw the glyph directly instead of building a string. That
                 * also lets a block element resolve to the block face while the
                 * rest of the line stays in the mono face. */
                text_draw_cp(s, f, px, py, cell->ch, fg);
                if (cell->attr & VTTY_ATTR_UNDERLINE) {
                    rect_t ul = { px, py + ch - 2, cw, 1 };
                    surface_fill_rect(s, &ul, fg);
                }
            }
        }
    }

    term_paint_scrollbar(w, s, client);
}

/* Blink only while the shell is waiting for input, which we approximate by
 * "the vty has no pending output this frame". Returns true when the phase
 * flipped so the caller marks the window dirty and the blink reaches the
 * screen. */
static bool term_update_cursor(term_window_t *t) {
    uint32_t now = timer_get_ms();
    if (now - t->blink_tick >= CURSOR_BLINK_MS) {
        t->blink_tick = now;
        t->cursor_on = !t->cursor_on;
        return true;
    }
    return false;
}

static bool term_event(wm_window_t *w, const gui_event_t *e) {
    term_window_t *t = term_of(w);
    if (!t || !t->vty) return false;

    if (e->type == EV_MOUSE_SCROLL) {
        /* Page the scrollback. Down scrolls toward the live output. */
        int rows = term_visible_rows(w);
        int page = rows / 8;
        if (page < 2) page = 2;
        if (page > 10) page = 10;
        int maxs = term_scroll_max(w);
        if (e->scroll > 0) {
            t->scroll_top -= page;
            if (t->scroll_top < 0) t->scroll_top = 0;
            t->follow = (t->scroll_top == 0 && maxs == 0);
        } else {
            t->scroll_top += page;
            if (t->scroll_top > maxs) t->scroll_top = maxs;
            t->follow = (t->scroll_top >= maxs);
        }
        w->dirty = true;
        return true;
    }

    /* Mouse selection: a press inside the grid anchors, the drag extends it. */
    if (e->type == EV_MOUSE_DOWN && e->button == 0) {
        rect_t c;
        wm_client_screen_rect(w, &c);
        if (e->x >= c.x + TERM_PAD_X && e->x < c.x + c.w - TERM_PAD_X &&
            e->y >= c.y + TERM_PAD_Y && e->y < c.y + c.h - TERM_PAD_Y) {
            int row, col;
            sel_point(t, w, e->x, e->y, &row, &col);
            t->sel_ar = row; t->sel_ac = col;
            t->sel_hr = row; t->sel_hc = col;
            t->sel_on = false;
            t->sel_drag = true;
            w->dirty = true;
            return true;
        }
    }
    if (e->type == EV_MOUSE_MOVE && t->sel_drag) {
        int row, col;
        sel_point(t, w, e->x, e->y, &row, &col);
        sel_extend_to(t, row, col);
        w->dirty = true;
        return true;
    }
    if (e->type == EV_MOUSE_UP && t->sel_drag) {
        t->sel_drag = false;
        w->dirty = true;
        return true;
    }

    if (e->type == EV_MOUSE_DOWN) {
        /* Any interaction returns the view to the live output. */
        t->scroll_top = term_scroll_max(w);
        t->follow = true;
        w->dirty = true;
    }

    if (e->type != EV_KEY_DOWN) return false;

    /* Typing anywhere in the window returns to the live output too. */
    t->scroll_top = term_scroll_max(w);
    t->follow = true;
    t->cursor_on = true;
    t->blink_tick = timer_get_ms();

    /* Ctrl+C copies a live selection (otherwise it interrupts, matching the
     * serial console) and Ctrl+V pastes the clipboard at the prompt. */
    if (e->modifiers & KMOD_CTRL) {
        switch (e->keycode) {
            case KEY_C:
                if (t->sel_on) { sel_copy(t); w->dirty = true; return true; }
                vtty_push_char(t->vty, 3);
                w->dirty = true;
                return true;
            case KEY_V: sel_paste(t); w->dirty = true; return true;
            case KEY_D: vtty_push_char(t->vty, 4); w->dirty = true; return true;
            case KEY_L: vtty_push_char(t->vty, 12); w->dirty = true; return true;
            case KEY_U: vtty_push_char(t->vty, 21); w->dirty = true; return true;
            case KEY_A: vtty_push_char(t->vty, 1); w->dirty = true; return true;
            case KEY_E: vtty_push_char(t->vty, 5); w->dirty = true; return true;
            default: break;
        }
    }

    /* Shift+arrows / Home / End extend the selection instead of being sent to
     * the shell's line editor. */
    if ((e->modifiers & KMOD_SHIFT) && !(e->modifiers & KMOD_CTRL)) {
        vtty_t *v = t->vty;
        switch (e->keycode) {
            case GUIKEY_UP:
                if (!t->sel_on) {
                    t->sel_ar = v->cy; t->sel_ac = v->cx;
                    t->sel_hr = v->cy; t->sel_hc = v->cx;
                    t->sel_on = true;
                }
                sel_extend_to(t, t->sel_hr - 1, t->sel_hc);
                w->dirty = true; return true;
            case GUIKEY_DOWN:
                if (!t->sel_on) {
                    t->sel_ar = v->cy; t->sel_ac = v->cx;
                    t->sel_hr = v->cy; t->sel_hc = v->cx;
                    t->sel_on = true;
                }
                sel_extend_to(t, t->sel_hr + 1, t->sel_hc);
                w->dirty = true; return true;
            case GUIKEY_LEFT:
                if (!t->sel_on) {
                    t->sel_ar = v->cy; t->sel_ac = v->cx;
                    t->sel_hr = v->cy; t->sel_hc = v->cx;
                    t->sel_on = true;
                }
                sel_extend_to(t, t->sel_hr, t->sel_hc - 1);
                w->dirty = true; return true;
            case GUIKEY_RIGHT:
                if (!t->sel_on) {
                    t->sel_ar = v->cy; t->sel_ac = v->cx;
                    t->sel_hr = v->cy; t->sel_hc = v->cx;
                    t->sel_on = true;
                }
                sel_extend_to(t, t->sel_hr, t->sel_hc + 1);
                w->dirty = true; return true;
            case GUIKEY_HOME: {
                if (!t->sel_on) {
                    t->sel_ar = v->cy; t->sel_ac = v->cx;
                    t->sel_hr = v->cy; t->sel_hc = v->cx;
                    t->sel_on = true;
                }
                sel_extend_to(t, t->sel_hr, 0);
                w->dirty = true; return true;
            }
            case GUIKEY_END: {
                if (!t->sel_on) {
                    t->sel_ar = v->cy; t->sel_ac = v->cx;
                    t->sel_hr = v->cy; t->sel_hc = v->cx;
                    t->sel_on = true;
                }
                sel_extend_to(t, t->sel_hr, sel_row_end(v, t->sel_hr));
                w->dirty = true; return true;
            }
            default: break;
        }
    }
    /* Any other key ends the selection. */
    sel_clear(t);

    /* Navigation keys arrive with no ASCII from the driver, so translate the
     * ones the shell understands. */
    switch (e->keycode) {
        case GUIKEY_ENTER:     vtty_push_char(t->vty, '\n'); w->dirty = true; return true;
        case GUIKEY_BACKSPACE: vtty_push_char(t->vty, 8);   w->dirty = true; return true;
        case GUIKEY_TAB:       vtty_push_char(t->vty, '\t'); w->dirty = true; return true;
        case GUIKEY_ESCAPE:    vtty_push_char(t->vty, 27);  w->dirty = true; return true;
        case GUIKEY_UP:        vtty_push_char(t->vty, 0x1B); vtty_push_str(t->vty, "[A"); w->dirty = true; return true;
        case GUIKEY_DOWN:      vtty_push_char(t->vty, 0x1B); vtty_push_str(t->vty, "[B"); w->dirty = true; return true;
        case GUIKEY_LEFT:      vtty_push_char(t->vty, 0x1B); vtty_push_str(t->vty, "[D"); w->dirty = true; return true;
        case GUIKEY_RIGHT:     vtty_push_char(t->vty, 0x1B); vtty_push_str(t->vty, "[C"); w->dirty = true; return true;
        case GUIKEY_HOME:      vtty_push_char(t->vty, 0x1B); vtty_push_str(t->vty, "[H"); w->dirty = true; return true;
        case GUIKEY_END:       vtty_push_char(t->vty, 0x1B); vtty_push_str(t->vty, "[F"); w->dirty = true; return true;
        case GUIKEY_PGUP:      vtty_push_char(t->vty, 0x1B); vtty_push_str(t->vty, "[5~"); w->dirty = true; return true;
        case GUIKEY_PGDN:      vtty_push_char(t->vty, 0x1B); vtty_push_str(t->vty, "[6~"); w->dirty = true; return true;
        case GUIKEY_DELETE:    vtty_push_char(t->vty, 0x1B); vtty_push_str(t->vty, "[3~"); w->dirty = true; return true;
        default: break;
    }

    if (e->ascii) {
        vtty_push_char(t->vty, e->ascii);
        w->dirty = true;
        return true;
    }
    return false;
}

void term_attach(wm_window_t *w, vtty_t *v) {
    term_window_t *t = term_of(w);
    if (!t) return;
    t->vty = v;
    t->last_revision = 0;
    t->scroll_top = 0;
    t->follow = true;
    if (v) { v->attached = true; v->cursor_visible = true; }
    wm_invalidate(w);
}

vtty_t *term_vty_of(wm_window_t *w) {
    term_window_t *t = term_of(w);
    return t ? t->vty : NULL;
}

void term_notify_dirty(wm_window_t *w) { wm_invalidate(w); }

/* True for a window owned by this file: title-based, so no dependency on a
 * window flag or the desktop. */
static bool term_is_term(wm_window_t *w) {
    return w && w->user &&
           (strcmp(w->title, "Terminal") == 0 ||
            strcmp(w->title, "MyOS Terminal") == 0);
}

void term_set_caret_underline(bool on) {
    for (int i = 0; i < wm_window_count(); i++) {
        wm_window_t *w = wm_window_at(i);
        if (!term_is_term(w)) continue;
        term_window_t *t = term_of(w);
        t->caret_underline = on;
        w->dirty = true;
    }
}

bool term_caret_underline(void) {
    for (int i = 0; i < wm_window_count(); i++) {
        wm_window_t *w = wm_window_at(i);
        if (!term_is_term(w)) continue;
        return term_of(w)->caret_underline;
    }
    return false;
}

/* Called once per desktop frame: repaint a terminal only when its vty changed,
 * so an idle shell costs nothing. */
static void term_service(void) {
    for (int i = 0; i < wm_window_count(); i++) {
        wm_window_t *w = wm_window_at(i);
        if (!term_is_term(w)) continue;
        term_window_t *t = term_of(w);
        if (!t || !t->vty) continue;
        if (t->vty->revision != t->last_revision) {
            /* New output: a view pinned to the live bottom follows it, a view
             * the reader scrolled up holds its rows. The caret goes solid while
             * the shell is writing. */
            int maxs = term_scroll_max(w);
            if (t->follow) t->scroll_top = maxs;
            else if (t->scroll_top > maxs) t->scroll_top = maxs;
            t->last_revision = t->vty->revision;
            t->cursor_on = true;
            t->blink_tick = timer_get_ms();
            w->dirty = true;
        } else if (term_update_cursor(t)) {
            w->dirty = true;   /* blink phase flipped: repaint the caret */
        }
    }
}

/* Closing a terminal window frees the per-window state and returns the vty
 * slot to the pool. Without this, the VTTY_MAX-slot array is exhausted after a
 * handful of terminals (every later open fails) and the window state leaks on
 * each close. Process teardown itself is left to console_release_vtty: the
 * shell bound to this vty is repointed at the boot console so it cannot write
 * into a slot the next terminal reuses. */
static void term_on_close(wm_window_t *w) {
    term_window_t *t = term_of(w);
    if (!t) return;
    vtty_t *v = t->vty;
    console_release_vtty(v);
    vtty_free(v);
    t->vty = NULL;
    kfree(t);
    w->user = NULL;
}

wm_window_t *term_open(const char *title) {
    wm_window_t *w = wm_create(title, 112, 55, 490, 460);
    if (!w) return NULL;
    term_window_t *t = kmalloc_tagged(sizeof(term_window_t), HEAP_TAG_TERM);
    if (!t) { wm_destroy(w); return NULL; }
    t->cursor_on = true;
    t->blink_tick = timer_get_ms();
    t->caret_underline = false;   /* block caret by default */
    t->follow = true;             /* new terminals open on the live output */
    w->user = t;
    w->paint = term_paint;
    w->event = term_event;
    w->on_close = term_on_close;
    term_attach(w, vtty_alloc(title ? "term" : "term"));
    return w;
}

wm_window_t *term_open_shell(void) {
    wm_window_t *w = term_open("MyOS Terminal");
    if (!w) return NULL;
    vtty_t *v = term_vty_of(w);
    if (!v) { wm_close(w); return NULL; }

    /* Compute terminal columns from window client area so the banner and
     * all output fit within the visible width. The window is 490px wide
     * with 10px padding on each side and 8px cell width. */
    int cw = 8;
    int client_w = w->client.w - TERM_PAD_X * 2;
    int cols = client_w / cw;
    if (cols < 1) cols = 1;

    /* Set the vtty's effective column count to match the window.
     * The vtty struct has a fixed cells[][] array, so we limit the
     * visible columns by adjusting the internal index bounds. */
    v->cols = cols;

    /* Minimal terminal session indicator */
    vtty_puts(v, "\x1b[90m─ Terminal session ready (VT100) ─\x1b[0m\r\n\r\n");

    /* Spawn the real shell and bind it to this window's vty, so its output
     * lands here and its input comes from this window's keyboard. */
    process_t *p = process_create_user("sh", _binary_build_user_sh_elf_start,
                                       (uint64_t)(_binary_build_user_sh_elf_end -
                                                  _binary_build_user_sh_elf_start));
    if (p) console_bind_pid(p->pid, v);
    wm_invalidate(w);
    return w;
}

/* Hook invoked once per desktop frame; declared here so the desktop can drive
 * terminal repaints without term.c depending on desktop.c. */
void (*term_service_ptr)(void) = NULL;

void term_register_service(void) { term_service_ptr = term_service; }
