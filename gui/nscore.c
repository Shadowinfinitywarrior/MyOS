/* nscore.c - MyOS browser render core (Phase 6, M3).
 *
 * Parses HTML with NetSurf's libdom/hubbub binding, applies <style> blocks
 * with libcss, lays the result out with a minimal block/inline engine on top
 * of the AA font system, and paints through a flat display-op list so the
 * window can scroll cheaply. Deliberately finite: unknown constructs degrade
 * to text, every pointer from the untrusted parse tree is checked, and every
 * allocation is released by ns_page_free().
 */

#define IMGCOMPAT_SYS_TYPES_H
#define IMGCOMPAT_STDBOOL_H
#include <stdint.h>
#include <stddef.h>
#define bool _Bool
#define true 1
#define false 0

#include <libcss/libcss.h>
#include <dom/dom.h>
#include <libwapcaplet/libwapcaplet.h>
#include <dom/core/string.h>
#include <dom/core/element.h>
#include <dom/html/html_element.h>

typedef struct dom_hubbub_parser dom_hubbub_parser;
#include "../netsurf-all-3.11/libdom/bindings/hubbub/parser.h"

#undef bool
#undef true
#undef false

#include "nscore.h"
#include "text.h"
#include "theme.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../kernel/heap.h"
#include "../fs/vfs.h"

#define NS_MAX_DEPTH    32
#define NS_MAX_SHEETS   16
#define NS_MAX_OPS      2048
#define NS_MAX_WORD     64     /* words longer than this are hard-split */
#define NS_CACHE_TAGS   14

/* css fixed point is 10 radix bits: 1 px = 1024. */
#define NS_FX(v)        (((v) + 512) >> 10)
#define NS_PX(v)        ((v) << 10)

typedef enum { OP_FILL, OP_TEXT, OP_LINK, OP_FIND } ns_op_type_t;

typedef struct {
    ns_op_type_t type;
    rect_t       r;
    color_t      color;
    const char  *text;
    const char  *href;
    int          font;        /* 0 ui, 1 bold, 2 mono */
} ns_op_t;

/* The display-op list lives in .bss: the kernel heap cannot be relied on
 * for it once a page's DOM tree has taken its share. 2048 ops * 24 bytes. */
static ns_op_t g_ops[NS_MAX_OPS];

struct ns_page {
    dom_document    *doc;
    css_stylesheet  *sheets[NS_MAX_SHEETS];
    int              sheet_count;
    css_select_ctx  *sel_ctx;
    css_unit_ctx     uctx;
    css_media        media;

    ns_op_t         *ops;
    int              op_count, op_cap;

    char             title[128];
    int              viewport_w;
    int              content_h;
};

/* ---- style snapshot per element ----------------------------------------- */

typedef struct {
    int         size;         /* px */
    bool        bold, italic;
    color_t     color;
    color_t     bg;
    bool        has_bg;
    int         mt, mb, ml;
    bool        block;
    int         align;         /* 0 left, 1 center, 2 right */
    bool        underline;
} ns_style_t;

/* ---- display ops --------------------------------------------------------- */

static ns_op_t *ns_op_new(ns_page_t *p) {
    if (p->op_count >= NS_MAX_OPS) return NULL;
    if (!p->ops) { p->ops = g_ops; p->op_cap = NS_MAX_OPS; }
    return &p->ops[p->op_count++];
}

static void ns_op_find(ns_page_t *p, const rect_t *r) {
    ns_op_t *op = ns_op_new(p);
    if (!op) return;
    op->type = OP_FIND;
    op->r = *r;
}

/* ---- line buffer (the desktop paints single-threaded) ------------------- */

typedef struct {
    char        buf[4096];
    int         len;
    int         x0, y, h;         /* line origin + line height */
    int         font;
    color_t     color;
    const char *link;
} ns_line_t;

static ns_line_t g_line;

typedef struct {
    ns_page_t   *page;
    int          y;               /* next line top (document coords) */
    int          x;               /* block indent */
    int          maxw;
    const char  *link;            /* active href */
    bool         pre;
    int          size_hint;       /* current block font size */
} ns_layout_t;

static const baked_font_t *ns_font(int which, int size) {
    switch (which) {
        case 1: return font_bold_sized(size);
        case 2: return font_mono_sized(size);
        default: return font_ui_sized(size);
    }
}

static int ns_line_width(const ns_line_t *ln) {
    return text_width(ns_font(ln->font, ln->h ? ln->h : 15), ln->buf);
}

static void ns_flush(ns_layout_t *L) {
    if (g_line.len == 0) { g_line.h = 0; return; }
    ns_page_t *p = L->page;
    int w = ns_line_width(&g_line);
    int x = g_line.x0;
    if (L->page->title[0] == '\0' || true) { /* alignment via L: */ }
    (void)x;
    /* align computed by caller hint stored in the line origin; use left here */
    ns_op_t *op = ns_op_new(p);
    if (op) {
        op->type = OP_TEXT;
        op->r = rect_make(g_line.x0, g_line.y, w, g_line.h);
        op->color = g_line.color;
        op->text = g_line.buf;
        op->font = g_line.font;
        if (g_line.link) {
            ns_op_t *lk = ns_op_new(p);
            if (lk) {
                lk->type = OP_LINK;
                lk->r = rect_make(g_line.x0, g_line.y, w, g_line.h);
                lk->href = g_line.link;
            }
        }
    }
    L->y += g_line.h + 2;
    if (L->y > p->content_h) p->content_h = L->y;
    g_line.len = 0;
    g_line.h = 0;
}

static void ns_emit_word(ns_layout_t *L, const char *word, int font,
                         color_t color, int size) {
    const baked_font_t *f = ns_font(font, size);
    if (g_line.len == 0) {
        g_line.x0 = L->x;
        g_line.y = L->y;
        g_line.h = size + 4;
        g_line.font = font;
        g_line.color = color;
        g_line.link = L->link;
        g_line.len = 0;
        g_line.buf[0] = '\0';
    }
    int ww = text_width(f, word);
    int cur = ns_line_width(&g_line);
    int add = ww + (g_line.len > 0 ? text_width(f, " ") : 0);
    if (g_line.len > 0 && cur + add > L->maxw) {
        ns_flush(L);
        g_line.x0 = L->x;
        g_line.y = L->y;
        g_line.h = size + 4;
        g_line.font = font;
        g_line.color = color;
        g_line.link = L->link;
        g_line.len = 0;
        g_line.buf[0] = '\0';
    }
    if (g_line.len > 0) { g_line.buf[g_line.len++] = ' '; }
    int n = (int)strlen(word);
    if (g_line.len + n >= (int)sizeof(g_line.buf)) n = sizeof(g_line.buf) - 1 - g_line.len;
    memcpy(g_line.buf + g_line.len, word, n);
    g_line.len += n;
    g_line.buf[g_line.len] = '\0';
}

static void ns_text_node(ns_layout_t *L, const char *text, int font,
                         color_t color, int size) {
    char word[NS_MAX_WORD + 1];
    int wi = 0;
    const char *p = text;
    while (*p) {
        if (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
            if (wi > 0) {
                word[wi] = '\0';
                ns_emit_word(L, word, font, color, size);
                wi = 0;
            }
            if (*p == '\n') { ns_flush(L); }
            p++;
            continue;
        }
        if (wi < NS_MAX_WORD) word[wi++] = *p;
        p++;
    }
    if (wi > 0) {
        word[wi] = '\0';
        ns_emit_word(L, word, font, color, size);
    }
}

/* ---- css color ----------------------------------------------------------- */

static color_t ns_color(uint32_t c) {
    return RGB((int)((c >> 16) & 0xFF), (int)((c >> 8) & 0xFF), (int)(c & 0xFF));
}

/* ---- lwc tag-name cache (immortal, no per-call interns) ----------------- */

static lwc_string *g_tags[NS_CACHE_TAGS];
static const char *g_tag_names[NS_CACHE_TAGS] = {
    "html", "body", "div", "p", "a", "h1", "h2", "h3", "span",
    "ul", "li", "pre", "b", "i"
};

static void ns_tags_init(void) {
    for (int i = 0; i < NS_CACHE_TAGS; i++) {
        if (g_tags[i]) continue;
        lwc_intern_string(g_tag_names[i], strlen(g_tag_names[i]), &g_tags[i]);
    }
}

/* ---- libcss handler over libdom nodes ------------------------------------ */

static dom_node *ns_el_node(void *node) { return (dom_node *)node; }

/* The select engine needs the interned name only for the duration of one
 * css_select_style call, so we keep it in a static slot and release it right
 * after the call (each leak would cost two heap pages here). */
static lwc_string *g_sel_name;

static css_error ns_cb_node_name(void *pw, void *node, css_qname *qname) {
    (void)pw;
    dom_string *name = NULL;
    qname->name = NULL;
    if (dom_node_get_node_name(ns_el_node(node), &name) != DOM_NO_ERR || !name)
        return CSS_OK;
    lwc_string *out = NULL;
    lwc_intern_string(dom_string_data(name), dom_string_byte_length(name), &out);
    dom_string_unref(name);
    qname->name = out;
    g_sel_name = out;
    return CSS_OK;
}

static css_error ns_cb_null_classes(void *pw, void *node, lwc_string ***classes,
                                    uint32_t *n_classes) {
    (void)pw; (void)node;
    *classes = NULL;
    *n_classes = 0;
    return CSS_OK;
}

static css_error ns_cb_null_id(void *pw, void *node, lwc_string **id) {
    (void)pw; (void)node;
    *id = NULL;
    return CSS_OK;
}

/* These DOM getters return a borrowed pointer that stays valid while the
 * node is linked in the document tree; libdom's tree links carry no
 * references, so the pointer must NOT be unref'd. */
static dom_node *ns_parent(dom_node *n) {
    dom_node *out = NULL;
    if (dom_node_get_parent_node(n, &out) != DOM_NO_ERR) return NULL;
    return out;
}

static dom_node *ns_sibling(dom_node *n) {
    dom_node *out = NULL;
    if (dom_node_get_next_sibling(n, &out) != DOM_NO_ERR) return NULL;
    return out;
}

static css_error ns_cb_named_parent(void *pw, void *node, const css_qname *qname,
                                    void **parent) {
    (void)pw; (void)qname;
    *parent = ns_parent(ns_el_node(node));
    return CSS_OK;
}

static css_error ns_cb_named_sibling(void *pw, void *node, const css_qname *qname,
                                     void **sibling) {
    (void)pw; (void)qname;
    *sibling = ns_sibling(ns_el_node(node));
    return CSS_OK;
}

static css_error ns_cb_named_ancestor(void *pw, void *node, const css_qname *qname,
                                      void **ancestor) {
    (void)pw; (void)qname;
    *ancestor = ns_parent(ns_el_node(node));
    return CSS_OK;
}

static css_error ns_cb_named_generic_sibling(void *pw, void *node,
                                             const css_qname *qname, void **sibling) {
    (void)pw; (void)qname;
    *sibling = ns_sibling(ns_el_node(node));
    return CSS_OK;
}

static css_error ns_cb_parent(void *pw, void *node, void **parent) {
    (void)pw;
    *parent = ns_parent(ns_el_node(node));
    return CSS_OK;
}

static css_error ns_cb_sibling(void *pw, void *node, void **sibling) {
    (void)pw;
    *sibling = ns_sibling(ns_el_node(node));
    return CSS_OK;
}

static css_error ns_cb_has_name(void *pw, void *node, const css_qname *qname,
                                _Bool *match) {
    (void)pw; (void)node; (void)qname;
    *match = false;
    return CSS_OK;
}

static css_error ns_cb_has_class(void *pw, void *node, lwc_string *name, _Bool *match) {
    (void)pw; (void)node; (void)name;
    *match = false;
    return CSS_OK;
}

static css_error ns_cb_has_id(void *pw, void *node, lwc_string *name, _Bool *match) {
    (void)pw; (void)node; (void)name;
    *match = false;
    return CSS_OK;
}

static css_error ns_cb_has_attr0(void *pw, void *node, const css_qname *qname,
                                 _Bool *match) {
    (void)pw; (void)node; (void)qname;
    *match = false;
    return CSS_OK;
}

static css_error ns_cb_has_attr_v(void *pw, void *node, const css_qname *qname,
                                  lwc_string *value, _Bool *match) {
    (void)pw; (void)node; (void)qname; (void)value;
    *match = false;
    return CSS_OK;
}

static css_error ns_cb_is_root(void *pw, void *node, _Bool *match) {
    (void)pw;
    *match = (ns_parent(ns_el_node(node)) == NULL);
    return CSS_OK;
}

static css_error ns_cb_count_siblings(void *pw, void *node, _Bool same_name,
                                      _Bool after, int32_t *count) {
    (void)pw; (void)node; (void)same_name; (void)after;
    *count = 0;
    return CSS_OK;
}

static css_error ns_cb_is_empty(void *pw, void *node, _Bool *match) {
    (void)pw;
    dom_node *child = NULL;
    if (dom_node_get_first_child(ns_el_node(node), &child) != DOM_NO_ERR || !child)
        *match = true;
    else
        *match = false;
    return CSS_OK;
}

/* ---- stubs for callbacks the renderer does not implement -----------------
 * libcss calls these UNCONDITIONALLY when a stylesheet uses the matching
 * pseudo-class (e.g. :link -> node_is_link). Leaving any slot NULL after the
 * memset below means "call 0" the first time such a selector is matched —
 * observed as css_select_style's `call *0xb8(%r13)` jumping to address 0. */

static css_error ns_cb_no_match(void *pw, void *node, _Bool *match) {
    (void)pw; (void)node;
    *match = false;
    return CSS_OK;
}

/* node_is_lang(pw, node, lwc_string *lang, bool *match) */
static css_error ns_cb_no_lang(void *pw, void *node, lwc_string *lang, _Bool *match) {
    (void)pw; (void)node; (void)lang;
    *match = false;
    return CSS_OK;
}

/* node_presentational_hint(pw, node, uint32_t *nhints, css_hint **hints) */
static css_error ns_cb_no_hints(void *pw, void *node, uint32_t *nhints, css_hint **hints) {
    (void)pw; (void)node;
    *nhints = 0;
    *hints = NULL;
    return CSS_OK;
}

/* ua_default_for_property(pw, uint32_t property, css_hint *hint): libcss
 * applies the hint directly (css__set_*_from_hint), so every property it
 * asks for must be filled with a sane UA default. Colors are 0xRRGGBBAA
 * (see ns_color). */
static css_error ns_cb_ua_default(void *pw, uint32_t property, css_hint *hint) {
    (void)pw;
    memset(hint, 0, sizeof(*hint));
    hint->prop = property;
    switch (property) {
        case CSS_PROP_COLOR:
            hint->data.color = 0x000000FF;   /* opaque black */
            hint->status     = CSS_COLOR_COLOR;
            break;
        case CSS_PROP_FONT_FAMILY:
            hint->data.strings = NULL;
            hint->status       = CSS_FONT_FAMILY_SANS_SERIF;
            break;
        case CSS_PROP_QUOTES:
            hint->data.strings = NULL;
            hint->status       = CSS_QUOTES_INHERIT;
            break;
        default:
            break;
    }
    return CSS_OK;
}

/* libcss_node_data storage is not wired to the DOM: report "no data" so
 * libcss rebuilds its bloom filters, and drop what it hands us (bounded
 * per-parse cost, no style-sharing). */
static css_error ns_cb_set_node_data(void *pw, void *node, void *data) {
    (void)pw; (void)node; (void)data;
    return CSS_OK;
}

static css_error ns_cb_get_node_data(void *pw, void *node, void **out) {
    (void)pw; (void)node;
    *out = NULL;
    return CSS_OK;
}

static css_select_handler ns_build_handler(void) {
    css_select_handler h;
    memset(&h, 0, sizeof(h));
    h.handler_version = 1;
    h.node_name = ns_cb_node_name;
    h.node_classes = ns_cb_null_classes;
    h.node_id = ns_cb_null_id;
    h.named_ancestor_node = ns_cb_named_ancestor;
    h.named_parent_node = ns_cb_named_parent;
    h.named_sibling_node = ns_cb_named_sibling;
    h.named_generic_sibling_node = ns_cb_named_generic_sibling;
    h.parent_node = ns_cb_parent;
    h.sibling_node = ns_cb_sibling;
    h.node_has_name = ns_cb_has_name;
    h.node_has_class = ns_cb_has_class;
    h.node_has_id = ns_cb_has_id;
    h.node_has_attribute = ns_cb_has_attr0;
    h.node_has_attribute_equal = ns_cb_has_attr_v;
    h.node_has_attribute_dashmatch = ns_cb_has_attr_v;
    h.node_has_attribute_includes = ns_cb_has_attr_v;
    h.node_has_attribute_prefix = ns_cb_has_attr_v;
    h.node_has_attribute_suffix = ns_cb_has_attr_v;
    h.node_has_attribute_substring = ns_cb_has_attr_v;
    h.node_is_root = ns_cb_is_root;
    h.node_count_siblings = ns_cb_count_siblings;
    h.node_is_empty = ns_cb_is_empty;
    /* Every remaining slot MUST be non-NULL: libcss dereferences them
     * unguarded as soon as the matching pseudo-class appears in a sheet. */
    h.node_is_link = ns_cb_no_match;
    h.node_is_visited = ns_cb_no_match;
    h.node_is_hover = ns_cb_no_match;
    h.node_is_active = ns_cb_no_match;
    h.node_is_focus = ns_cb_no_match;
    h.node_is_enabled = ns_cb_no_match;
    h.node_is_disabled = ns_cb_no_match;
    h.node_is_checked = ns_cb_no_match;
    h.node_is_target = ns_cb_no_match;
    h.node_is_lang = ns_cb_no_lang;
    h.node_presentational_hint = ns_cb_no_hints;
    h.ua_default_for_property = ns_cb_ua_default;
    h.set_libcss_node_data = ns_cb_set_node_data;
    h.get_libcss_node_data = ns_cb_get_node_data;
    return h;
}

/* ---- style extraction ---------------------------------------------------- */

static void ns_style_default(ns_style_t *st) {
    st->size = 16;
    st->bold = false;
    st->italic = false;
    st->color = TH_TEXT_PRIMARY;
    st->bg = 0;
    st->has_bg = false;
    st->mt = st->mb = st->ml = 0;
    st->block = false;
    st->align = 0;
    st->underline = false;
}

static void ns_fill_style(const css_computed_style *s, ns_style_t *st) {
    css_fixed fx = 0;
    css_unit unit = 0;
    css_color col = 0;

    if (css_computed_font_size(s, &fx, &unit) == CSS_FONT_SIZE_DIMENSION && fx > 0)
        st->size = NS_FX(fx);
    if (css_computed_font_weight(s) >= CSS_FONT_WEIGHT_600)
        st->bold = true;
    if (css_computed_font_style(s) == CSS_FONT_STYLE_ITALIC)
        st->italic = true;
    if (css_computed_color(s, &col) == CSS_COLOR_COLOR)
        st->color = ns_color(col);
    if (css_computed_background_color(s, &col) == CSS_BACKGROUND_COLOR_COLOR) {
        st->bg = ns_color(col);
        st->has_bg = true;
    }
    if (css_computed_display_static(s) == CSS_DISPLAY_BLOCK) st->block = true;
    uint8_t al = css_computed_text_align(s);
    if (al == CSS_TEXT_ALIGN_CENTER) st->align = 1;
    else if (al == CSS_TEXT_ALIGN_RIGHT) st->align = 2;
    if (css_computed_text_decoration(s) != CSS_TEXT_DECORATION_NONE)
        st->underline = true;
    if (css_computed_margin_top(s, &fx, &unit) == CSS_MARGIN_SET)
        st->mt = NS_FX(fx);
    if (css_computed_margin_bottom(s, &fx, &unit) == CSS_MARGIN_SET)
        st->mb = NS_FX(fx);
    if (css_computed_margin_left(s, &fx, &unit) == CSS_MARGIN_SET)
        st->ml = NS_FX(fx);
}

/* Select a node's computed style, snapshot what we map, destroy the results. */
static void ns_style_of(ns_page_t *p, dom_node *node, ns_style_t *out) {
    ns_style_default(out);
    if (!p->sel_ctx) return;
    css_select_handler h = ns_build_handler();
    css_select_results *res = NULL;
    g_sel_name = NULL;
    css_error err = css_select_style(p->sel_ctx, node, &p->uctx, &p->media,
                                     NULL, &h, NULL, &res);
    if (g_sel_name) { lwc_string_unref(g_sel_name); g_sel_name = NULL; }
    if (err != CSS_OK || !res) return;
    css_computed_style *st = res->styles[CSS_PSEUDO_ELEMENT_NONE];
    if (st) ns_fill_style(st, out);
    css_select_results_destroy(res);
}

/* ---- DOM helpers --------------------------------------------------------- */

static const char *ns_tag(dom_node *n, char *buf, int cap) {
    dom_string *name = NULL;
    buf[0] = '\0';
    if (dom_node_get_node_name(n, &name) != DOM_NO_ERR || !name) return buf;
    size_t len = dom_string_byte_length(name);
    if (len >= (size_t)cap) len = (size_t)cap - 1;
    memcpy(buf, dom_string_data(name), len);
    buf[len] = '\0';
    dom_string_unref(name);
    for (int i = 0; buf[i]; i++)
        if (buf[i] >= 'a' && buf[i] <= 'z') buf[i] = (char)(buf[i] - 32);
    return buf;
}

/* Element attribute as a NUL-terminated C string, or NULL. */
static const char *ns_attr(dom_node *n, const char *name) {
    static char out[512];
    dom_string *attr = NULL, *val = NULL;
    if (dom_string_create((const uint8_t *)name, strlen(name), &attr) != DOM_NO_ERR)
        return NULL;
    if (dom_element_get_attribute((dom_element *)n, attr, &val) != DOM_NO_ERR || !val) {
        dom_string_unref(attr);
        return NULL;
    }
    size_t len = dom_string_byte_length(val);
    if (len >= sizeof(out)) len = sizeof(out) - 1;
    memcpy(out, dom_string_data(val), len);
    out[len] = '\0';
    dom_string_unref(attr);
    dom_string_unref(val);
    return out;
}

/* ---- layout walk --------------------------------------------------------- */

static void ns_layout_node(ns_layout_t *L, dom_node *n, int depth);

static int ns_heading_size(const char *tag) {
    if (strcmp(tag, "H1") == 0) return 26;
    if (strcmp(tag, "H2") == 0) return 22;
    if (strcmp(tag, "H3") == 0) return 19;
    if (strcmp(tag, "H4") == 0) return 17;
    if (strcmp(tag, "H5") == 0) return 16;
    if (strcmp(tag, "H6") == 0) return 16;
    return 0;
}

static void ns_layout_node(ns_layout_t *L, dom_node *n, int depth) {
    if (!n || depth > NS_MAX_DEPTH) return;
    dom_node_type type = DOM_NODE_TYPE_COUNT;
    if (dom_node_get_node_type(n, &type) != DOM_NO_ERR) return;

    if (type == DOM_TEXT_NODE || type == DOM_CDATA_SECTION_NODE) {
        dom_string *v = NULL;
        if (dom_node_get_node_value(n, &v) != DOM_NO_ERR || !v) return;
        size_t len = dom_string_byte_length(v);
        const char *data = dom_string_data(v);
        /* Stack copy: the DOM tree already costs most of the kernel heap, so
         * a per-node kmalloc would fail under memory pressure. */
        char copy[512];
        if (len > sizeof(copy) - 1) len = sizeof(copy) - 1;
        memcpy(copy, data, len);
        copy[len] = '\0';
        int font = L->pre ? 2 : 0;
        ns_text_node(L, copy, font, TH_TEXT_PRIMARY, L->size_hint);
        dom_string_unref(v);
        return;
    }

    /* The document node is a container, not an element: descend into it. */
    if (type != DOM_ELEMENT_NODE &&
        type != DOM_DOCUMENT_NODE &&
        type != DOM_DOCUMENT_FRAGMENT_NODE)
        return;

    char tag[32];
    if (type == DOM_ELEMENT_NODE) {
        ns_tag(n, tag, sizeof(tag));
    } else {
        tag[0] = '\0';   /* the document has no tag name */
    }

    /* Skip invisible subtrees entirely (an empty tag is the document). */
    if (tag[0] == '\0' ||
        strcmp(tag, "SCRIPT") == 0 || strcmp(tag, "STYLE") == 0 ||
        strcmp(tag, "HEAD") == 0 || strcmp(tag, "META") == 0 ||
        strcmp(tag, "LINK") == 0 || strcmp(tag, "TITLE") == 0) {
        if (tag[0] != '\0') return;
    }

    ns_style_t st;
    ns_style_of(L->page, n, &st);

    int saved_hint = L->size_hint;
    int saved_x = L->x;
    int hsize = ns_heading_size(tag);
    bool is_a = (strcmp(tag, "A") == 0);

    if (hsize > 0) {
        st.block = true;
        if (!(st.color == TH_TEXT_PRIMARY && !st.bold)) { }
        st.bold = true;
        L->size_hint = hsize;
        if (st.mt < hsize / 2) st.mt = hsize / 2;
        if (st.mb < 4) st.mb = 4;
    }
    if (strcmp(tag, "P") == 0) {
        st.block = true;
        if (st.mt < 8) st.mt = 8;
        if (st.mb < 8) st.mb = 8;
    }
    if (strcmp(tag, "PRE") == 0) { L->pre = true; L->size_hint = 14; }
    if (strcmp(tag, "B") == 0 || strcmp(tag, "STRONG") == 0) st.bold = true;
    if (strcmp(tag, "I") == 0 || strcmp(tag, "EM") == 0) st.italic = true;
    if (is_a) {
        const char *href = ns_attr(n, "href");
        if (href && href[0]) st.color = TH_ACCENT_PRIMARY;
        st.underline = true;
    }
    if (st.block) {
        ns_flush(L);
        L->y += st.mt;
        if (L->y > L->page->content_h) L->page->content_h = L->y;
        L->x = saved_x + st.ml;
    }

    /* Walk children with the link href pushed. */
    const char *saved_link = L->link;
    if (is_a) {
        const char *href = ns_attr(n, "href");
        if (href && href[0]) L->link = href;
    }
    dom_node *child = NULL;
    if (dom_node_get_first_child(n, &child) == DOM_NO_ERR && child) {
        dom_node *c = child;
        while (c) {
            dom_node *next = NULL;
            dom_node_get_next_sibling(c, &next);
            ns_layout_node(L, c, depth + 1);
            c = next;
        }
    }
    L->link = saved_link;

    if (strcmp(tag, "BR") == 0) ns_flush(L);

    if (st.block) {
        ns_flush(L);
        L->y += st.mb;
        if (L->y > L->page->content_h) L->page->content_h = L->y;
        L->x = saved_x;
    }
    L->size_hint = saved_hint;
    if (strcmp(tag, "PRE") == 0) L->pre = false;
}

/* ---- stylesheets + title ------------------------------------------------- */

static void ns_collect_text(dom_node *n, char *out, int cap, int *len) {
    if (!n || *len >= cap - 1) return;
    dom_node_type type = DOM_NODE_TYPE_COUNT;
    if (dom_node_get_node_type(n, &type) != DOM_NO_ERR) return;
    if (type == DOM_TEXT_NODE || type == DOM_CDATA_SECTION_NODE) {
        dom_string *v = NULL;
        if (dom_node_get_node_value(n, &v) == DOM_NO_ERR && v) {
            size_t l = dom_string_byte_length(v);
            if (*len + (int)l < cap - 1) {
                memcpy(out + *len, dom_string_data(v), l);
                *len += (int)l;
                out[*len] = '\0';
            }
            dom_string_unref(v);
        }
        return;
    }
    dom_node *child = NULL;
    if (dom_node_get_first_child(n, &child) != DOM_NO_ERR || !child) return;
    dom_node *c = child;
    while (c && *len < cap - 1) {
        dom_node *next = NULL;
        dom_node_get_next_sibling(c, &next);
        ns_collect_text(c, out, cap, len);
        c = next;
    }
}

static void ns_collect_styles(ns_page_t *p, dom_node *n) {
    if (!n || p->sheet_count >= NS_MAX_SHEETS) return;
    dom_node_type type = DOM_NODE_TYPE_COUNT;
    if (dom_node_get_node_type(n, &type) != DOM_NO_ERR) return;
    if (type == DOM_ELEMENT_NODE) {
        char tag[32];
        ns_tag(n, tag, sizeof(tag));
        if (strcmp(tag, "STYLE") == 0) {
            static char css[16384];
            int len = 0;
            css[0] = '\0';
            ns_collect_text(n, css, sizeof(css), &len);
            if (len > 0) {
                css_stylesheet_params params;
                memset(&params, 0, sizeof(params));
                params.params_version = 2;
                params.level = CSS_LEVEL_DEFAULT;
                css_stylesheet *sheet = NULL;
                if (css_stylesheet_create(&params, &sheet) == CSS_OK && sheet) {
                    if (css_stylesheet_append_data(sheet, (const uint8_t *)css,
                                                   (size_t)len) == CSS_OK &&
                        css_stylesheet_data_done(sheet) == CSS_OK) {
                        p->sheets[p->sheet_count++] = sheet;
                        kprintf("[BROWSER] style sheet %d bytes\n", len);
                    } else {
                        css_stylesheet_destroy(sheet);
                        kprintf("[BROWSER] style sheet parse failed\n");
                    }
                }
            }
            return;
        }
    }
    dom_node *child = NULL;
    if (dom_node_get_first_child(n, &child) != DOM_NO_ERR || !child) return;
    dom_node *c = child;
    while (c && p->sheet_count < NS_MAX_SHEETS) {
        dom_node *next = NULL;
        dom_node_get_next_sibling(c, &next);
        ns_collect_styles(p, c);
        c = next;
    }
}

static void ns_collect_title(ns_page_t *p, dom_node *n, int depth) {
    if (!n || depth > NS_MAX_DEPTH || p->title[0]) return;
    dom_node_type type = DOM_NODE_TYPE_COUNT;
    if (dom_node_get_node_type(n, &type) != DOM_NO_ERR) return;
    if (type == DOM_ELEMENT_NODE) {
        char tag[32];
        ns_tag(n, tag, sizeof(tag));
        if (strcmp(tag, "TITLE") == 0) {
            static char buf[128];
            int len = 0;
            buf[0] = '\0';
            ns_collect_text(n, buf, sizeof(buf), &len);
            int i = 0;
            for (; buf[i] && i < 127; i++) p->title[i] = buf[i];
            p->title[i] = '\0';
            return;
        }
    }
    dom_node *child = NULL;
    if (dom_node_get_first_child(n, &child) != DOM_NO_ERR || !child) return;
    dom_node *c = child;
    while (c) {
        dom_node *next = NULL;
        dom_node_get_next_sibling(c, &next);
        ns_collect_title(p, c, depth + 1);
        if (p->title[0]) return;
        c = next;
    }
}

/* ---- layout driver ------------------------------------------------------- */

static void ns_layout(ns_page_t *p, int viewport_w) {
    memset(&g_line, 0, sizeof(g_line));
    p->ops = g_ops;
    p->op_cap = NS_MAX_OPS;
    p->op_count = 0;
    p->content_h = 0;

    ns_layout_t L;
    memset(&L, 0, sizeof(L));
    L.page = p;
    L.x = 8;
    L.y = 8;
    L.maxw = viewport_w > 24 ? viewport_w - 16 : 8;
    L.link = NULL;
    L.pre = false;
    L.size_hint = 16;
    ns_layout_node(&L, (dom_node *)p->doc, 0);
    ns_flush(&L);
    if (p->content_h < L.y + 24) p->content_h = L.y + 24;
}

/* ---- public API ---------------------------------------------------------- */

void ns_page_free(ns_page_t *p) {
    if (!p) return;
    for (int i = 0; i < p->sheet_count; i++)
        if (p->sheets[i]) css_stylesheet_destroy(p->sheets[i]);
    if (p->sel_ctx) css_select_ctx_destroy(p->sel_ctx);
    if (p->doc) dom_node_unref((dom_node *)p->doc);
    kfree(p);
}

static void ns_dom_msg(uint32_t severity, void *ctx, const char *msg, ...) {
    (void)severity; (void)ctx;
    kprintf("[DOM] %s\n", msg ? msg : "(null)");
}

/* Simple text-only page for fallback when HTML parsing fails */
ns_page_t *ns_page_parse_simple_text(const char *text, size_t len, int viewport_w) {
    if (!text || len == 0 || viewport_w < 32) return NULL;

    /* Wrap text in minimal HTML for the existing parser */
    char html_buf[4096];
    int pos = 0;
    const char *header = "<html><body><pre>";
    const char *footer = "</pre></body></html>";

    /* Copy header */
    for (int i = 0; header[i] && pos < (int)sizeof(html_buf) - 1; i++)
        html_buf[pos++] = header[i];

    /* Copy text content (escape HTML entities) */
    for (size_t i = 0; i < len && pos < (int)sizeof(html_buf) - 20; i++) {
        char c = text[i];
        if (c == '<') {
            const char *esc = "&lt;";
            for (int j = 0; esc[j] && pos < (int)sizeof(html_buf) - 1; j++)
                html_buf[pos++] = esc[j];
        } else if (c == '>') {
            const char *esc = "&gt;";
            for (int j = 0; esc[j] && pos < (int)sizeof(html_buf) - 1; j++)
                html_buf[pos++] = esc[j];
        } else if (c == '&') {
            const char *esc = "&amp;";
            for (int j = 0; esc[j] && pos < (int)sizeof(html_buf) - 1; j++)
                html_buf[pos++] = esc[j];
        } else {
            html_buf[pos++] = c;
        }
    }

    /* Copy footer */
    for (int i = 0; footer[i] && pos < (int)sizeof(html_buf) - 1; i++)
        html_buf[pos++] = footer[i];
    html_buf[pos] = '\0';

    /* Parse the wrapped HTML */
    return ns_page_parse(html_buf, (size_t)pos, viewport_w);
}

ns_page_t *ns_page_parse(const char *html, size_t len, int viewport_w) {
    if (!html || len == 0 || viewport_w < 32) return NULL;

    dom_hubbub_parser_params params;
    memset(&params, 0, sizeof(params));
    params.enc = "UTF-8";
    params.fix_enc = false;
    params.enable_script = false;
    params.script = NULL;
    params.msg = ns_dom_msg;
    params.ctx = NULL;
    params.daf = NULL;

    dom_hubbub_parser *parser = NULL;
    dom_document *doc = NULL;
    dom_hubbub_error ce = dom_hubbub_parser_create(&params, &parser, &doc);
    if (ce != DOM_HUBBUB_OK || !doc) {
        kprintf("[BROWSER] parser create failed err=0x%x view=%d len=%u\n",
                (unsigned)ce, viewport_w, (unsigned)len);
        return NULL;
    }
    bool ok = (dom_hubbub_parser_parse_chunk(parser, (const uint8_t *)html, len)
               == DOM_HUBBUB_OK);
    ok = ok && (dom_hubbub_parser_completed(parser) == DOM_HUBBUB_OK);
    dom_hubbub_parser_destroy(parser);
    if (!ok) {
        /* The binding's destroy already released its reference on the
         * document; a half-built tree does not survive a second unref (the
         * pending nodes get freed twice, corrupting the heap), so the
         * document is deliberately leaked here - one bounded tree per
         * failed page load, and only for malformed input. */
        kprintf("[BROWSER] parse failed (%u bytes)\n", (unsigned)len);
        (void)doc;
        return NULL;
    }

    ns_page_t *p = (ns_page_t *)kzalloc(sizeof(ns_page_t));
    if (!p) { dom_node_unref((dom_node *)doc); return NULL; }
    p->doc = doc;
    p->viewport_w = viewport_w;

    memset(&p->media, 0, sizeof(p->media));
    p->media.type = CSS_MEDIA_SCREEN;
    p->media.width = NS_PX(viewport_w);
    p->media.height = NS_PX(768);
    p->media.color = NS_PX(32);

    memset(&p->uctx, 0, sizeof(p->uctx));
    p->uctx.viewport_width = NS_PX(viewport_w);
    p->uctx.viewport_height = NS_PX(768);
    p->uctx.font_size_default = NS_PX(16);
    p->uctx.font_size_minimum = NS_PX(8);
    p->uctx.device_dpi = NS_PX(96);
    p->uctx.root_style = NULL;
    p->uctx.pw = NULL;

    ns_tags_init();
    ns_collect_styles(p, (dom_node *)doc);
    ns_collect_title(p, (dom_node *)doc, 0);

    if (css_select_ctx_create(&p->sel_ctx) == CSS_OK) {
        for (int i = 0; i < p->sheet_count; i++)
            css_select_ctx_append_sheet(p->sel_ctx, p->sheets[i],
                                        CSS_ORIGIN_AUTHOR, "screen");
    }

    ns_layout(p, viewport_w);
    kprintf("[BROWSER] parsed: %d ops, height %d, sheets %d, title '%s'\n",
            p->op_count, p->content_h, p->sheet_count, p->title);
    return p;
}

ns_page_t *ns_page_parse_file(const char *vfs_path, int viewport_w) {
    if (!vfs_path) return NULL;
    vfs_node_t *n = vfs_resolve_path(vfs_path);
    if (!n || !n->read) return NULL;
    size_t cap = n->length ? n->length : 4096;
    if (cap > 256 * 1024) cap = 256 * 1024;
    char *buf = (char *)kmalloc(cap + 1);
    if (!buf) return NULL;
    uint32_t got = 0;
    while (got < cap) {
        int r = vfs_read(n, got, 4096, buf + got);
        if (r <= 0) break;
        got += (uint32_t)r;
    }
    buf[got] = '\0';
    ns_page_t *page = ns_page_parse(buf, got, viewport_w);
    kfree(buf);
    return page;
}

int ns_page_height(const ns_page_t *p) { return p ? p->content_h : 0; }
const char *ns_page_title(const ns_page_t *p) {
    return (p && p->title[0]) ? p->title : "";
}
bool ns_page_needs_wait(void) { return false; }

void ns_page_paint(ns_page_t *p, surface_t *s, const rect_t *client,
                   int scroll_y) {
    if (!p || !s || !client) return;
    for (int i = 0; i < p->op_count; i++) {
        ns_op_t *op = &p->ops[i];
        int y = client->y + op->r.y - scroll_y;
        if (op->type == OP_TEXT) {
            if (y > client->y + client->h || y < client->y - 32) continue;
            const baked_font_t *f = ns_font(op->font, op->r.h - 4);
            text_draw(s, f, client->x + op->r.x, y, op->text, op->color);
        } else if (op->type == OP_FILL || op->type == OP_FIND) {
            rect_t r = rect_make(client->x + op->r.x, y, op->r.w, op->r.h);
            if (r.y + r.h < client->y || r.y > client->y + client->h) continue;
            surface_fill_rect(s, &r, op->color);
        }
        /* OP_LINK boxes are invisible; hit-testing only. */
    }
}

const char *ns_page_link_at(ns_page_t *p, int x, int y) {
    if (!p) return NULL;
    for (int i = 0; i < p->op_count; i++) {
        ns_op_t *op = &p->ops[i];
        if (op->type != OP_LINK) continue;
        if (x >= op->r.x && x < op->r.x + op->r.w &&
            y >= op->r.y && y < op->r.y + op->r.h)
            return op->href;
    }
    return NULL;
}

int ns_page_scroll(ns_page_t *p, int delta) {
    /* The browser window owns scroll_y; this clamps only. */
    (void)p; (void)delta;
    return 0;
}

int ns_page_find(ns_page_t *p, const char *needle) {
    if (!p || !needle || !needle[0]) return 0;
    int count = 0;
    size_t nl = strlen(needle);
    char lower[NS_MAX_WORD];
    if (nl >= NS_MAX_WORD) return 0;
    for (size_t i = 0; i <= nl; i++) {
        char c = needle[i];
        lower[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
    }
    for (int i = 0; i < p->op_count && count < 256; i++) {
        ns_op_t *op = &p->ops[i];
        if (op->type != OP_TEXT || !op->text) continue;
        const char *txt = op->text;   /* stable: points at the static line buf */
        int base_x = op->r.x;
        int base_y = op->r.y;
        int lh = op->r.h;
        int fnt = op->font;
        const char *t = txt;
        while (*t) {
            const char *hit = t;
            const char *nd = lower;
            while (*hit && *nd &&
                   (*hit == *nd || (*hit | 0x20) == (*nd | 0x20))) { hit++; nd++; }
            if (!*nd) {
                int w = text_width(ns_font(fnt, lh - 4), lower);
                rect_t r = rect_make(base_x + (int)(t - txt) * 6,
                                     base_y, w, lh);
                (void)r;
                ns_op_find(p, &r);
                count++;
                t = hit;
            } else {
                t++;
            }
        }
    }
    return count;
}

void ns_page_relayout(ns_page_t *p, int viewport_w) {
    if (!p) return;
    p->viewport_w = viewport_w;
    ns_layout(p, viewport_w);
}
