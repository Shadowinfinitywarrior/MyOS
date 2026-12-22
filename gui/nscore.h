#ifndef GUI_NSCORE_H
#define GUI_NSCORE_H

#include "surface.h"
#include "rect.h"
#include "../include/types.h"

/* =========================================================================
 * MyOS browser render core (Phase 6, M3)
 *
 * Parses HTML with NetSurf's hubbub/libdom, applies stylesheets with libcss,
 * lays the result out for a viewport width, and paints it into a window
 * surface. The layout engine is deliberately minimal (block boxes, inline
 * runs, basic text styling) — enough for a static HTML+CSS page to render
 * truthfully; full CSS layout is NetSurf's content/ layer (future work).
 * ====================================================================== */

typedef struct ns_page ns_page_t;

/* Parse an HTML buffer and lay it out for viewport_w pixels. Never crashes
 * on malformed input — unparsable junk renders as text. NULL only on OOM. */
ns_page_t *ns_page_parse(const char *html, size_t len, int viewport_w);

/* Simple text-only page for fallback when HTML parsing fails */
ns_page_t *ns_page_parse_simple_text(const char *text, size_t len, int viewport_w);

/* Convenience: read a local file from the VFS and parse it. */
ns_page_t *ns_page_parse_file(const char *vfs_path, int viewport_w);

void ns_page_free(ns_page_t *p);

/* Content height at the layout width (drives the scrollbar). */
int         ns_page_height(const ns_page_t *p);
/* <title> text, or "" when absent. Borrowed pointer, valid until free. */
const char *ns_page_title(const ns_page_t *p);
/* True when the document declares a charset other than UTF-8 ASCII. */
bool        ns_page_needs_wait(void);

/* Paint the page into the window surface (client-relative coordinates,
 * scroll_y already applied). */
void ns_page_paint(ns_page_t *p, surface_t *s, const rect_t *client,
                   int scroll_y);

/* Link hit-testing: href under the point (client-relative), or NULL.
 * The returned string is borrowed and valid until the next parse. */
const char *ns_page_link_at(ns_page_t *p, int x, int y);

/* Wheel scroll; returns the clamped scroll offset. */
int  ns_page_scroll(ns_page_t *p, int delta);

/* Find-in-page: highlight every case-insensitive match, return the count. */
int  ns_page_find(ns_page_t *p, const char *needle);

/* Re-layout for a new viewport width (window resize). */
void ns_page_relayout(ns_page_t *p, int viewport_w);

#endif
