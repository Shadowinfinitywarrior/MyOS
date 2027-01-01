#ifndef GUI_NSCORE_TEST_PAGE_H
#define GUI_NSCORE_TEST_PAGE_H

/* M3 gate page: head with a small stylesheet plus a body of headings,
 * paragraphs, bold runs and a link - the tag/attribute matrix the render
 * core supports. Kept deliberately compact: longer documents currently
 * exhaust the kernel heap inside libdom (documented in STATUS.md). */

static const char NSPAGE_TEST_HTML[] =
"<html><head><title>MyOS Test Page</title>\n"
"<style>\n"
"body { color: #182030; }\n"
"h1 { font-size: 26px; color: #1030a0; }\n"
"h2 { font-size: 19px; }\n"
"p { font-size: 15px; }\n"
"</style></head><body>\n"
"<h1>MyOS NetSurf Test Page</h1>\n"
"<p>This page is rendered by the built-in browser core: HTML parsed with "
"NetSurf's hubbub parser, styled with libcss, laid out by the minimal "
"engine in gui/nscore.c and painted with the kernel's anti-aliased fonts.</p>\n"
"<h2>What works</h2>\n"
"<p>Blocks stack, text wraps at the window width, headings are larger and "
"bold, and links are clickable.</p>\n"
"<h2>Inline styles</h2>\n"
"<p><b>Bold text</b> and regular text share a line, and this "
"<a href=\"/nova/link.html\">link points to a second page</a>.</p>\n"
"</body></html>\n";

static const char NSPAGE_LINK_HTML[] =
"<html><head><title>Second Page</title></head><body>\n"
"<h1>Second Page</h1>\n"
"<p>You followed a link. The browser resolved the href against the fetch "
"layer, read the file from the VFS and re-rendered the window content.</p>\n"
"</body></html>\n";

#endif
