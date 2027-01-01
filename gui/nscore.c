#include "nscore.h"
#include "input.h"
#include "text.h"
#include "theme.h"
#include "../kernel/heap.h"
#include "../fs/vfs.h"
#include "../net/http.h"
#include "../lib/string.h"
#include "../lib/printf.h"

/* =========================================================================
 * Built-in lightweight HTML/CSS render core for MyOS Browser.
 *
 * Self-contained parser, word-wrapping block/inline layout engine, basic
 * GET <form>/<input>/<button> support, entity decoder, and surface painter
 * with clickable links, h1-h6 headings, ul/ol lists, code/pre blocks,
 * blockquotes, horizontal rules, find-in-page highlights, and relayout.
 * ====================================================================== */

#define NS_MAX_RUNS     2048
#define NS_MAX_TOKS     2048
#define NS_MAX_LINKS    256
#define NS_MAX_FORMS    8
#define NS_MAX_INPUTS   16
#define NS_MAX_LISTS    8
#define NS_TITLE_LEN    128
#define NS_HREF_LEN     192
#define NS_TEXT_CAP     32768
#define NS_FIND_LEN     64
#define NS_PAD_X        16
#define NS_PAD_Y        14

#define NS_STYLE_BOLD    0x01
#define NS_STYLE_MONO    0x02
#define NS_STYLE_HEADING 0x04
#define NS_STYLE_QUOTE   0x08
#define NS_STYLE_ITALIC  0x10
#define NS_STYLE_BIG     0x20

typedef enum {
    RUN_TEXT = 0,
    RUN_HR,
    RUN_CODE_BG,
    RUN_QUOTE_BAR,
    RUN_BULLET,
    RUN_OL_NUM,
    RUN_INPUT,
    RUN_BUTTON
} ns_run_kind_t;

typedef enum {
    TOK_TEXT = 0,
    TOK_BR,
    TOK_PARA_END,
    TOK_HR,
    TOK_BULLET,
    TOK_OL_NUM,
    TOK_INPUT,
    TOK_BUTTON
} ns_tok_kind_t;

typedef enum {
    INP_TEXT = 0,
    INP_SUBMIT,
    INP_HIDDEN
} ns_inp_kind_t;

typedef struct {
    char action[NS_HREF_LEN];
    bool is_post;
} ns_form_t;

typedef struct {
    ns_inp_kind_t kind;
    int16_t       form_idx;
    char          name[40];
    char          value[96];
    char          placeholder[64];
    int           val_len;
    int           x, y, w, h;   /* laid-out page coords */
} ns_input_t;

typedef struct {
    ns_run_kind_t kind;
    int           x, y, w, h;
    uint32_t      text_off;
    uint16_t      text_len;
    int16_t       link_idx;   /* -1 if not a link; also used for input_idx / ol_num */
    uint8_t       style;
    color_t       color;
    color_t       bg;
} ns_run_t;

typedef struct {
    ns_tok_kind_t kind;
    uint32_t      text_off;
    uint16_t      text_len;
    int16_t       link_idx;   /* link idx, input idx, or ordered list number */
    uint8_t       heading;    /* 0 = body, 1..6 = h1..h6 */
    uint8_t       flags;      /* NS_STYLE_* plus 0x40 = pre */
} ns_tok_t;

#define NS_TOK_PRE 0x40

struct ns_page {
    char        title[NS_TITLE_LEN];

    char       *text_buf;
    uint32_t    text_len;

    char        links[NS_MAX_LINKS][NS_HREF_LEN];
    int         link_count;

    ns_form_t  *forms;
    int         form_count;
    ns_input_t *inputs;
    int         input_count;
    int         active_input;  /* -1 if none focused */

    ns_tok_t   *toks;
    int         tok_count;

    ns_run_t   *runs;
    int         run_count;

    int         viewport_w;
    int         content_h;
    int         scroll_y;
    char        find_needle[NS_FIND_LEN];
};

static char ns_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static bool ns_istrieq(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (!a[i] || !b[i]) return a[i] == b[i];
        if (ns_lower(a[i]) != ns_lower(b[i])) return false;
    }
    return true;
}

static const baked_font_t *ns_font_for(uint8_t style) {
    if (style & NS_STYLE_BIG) return font_bold_sized(18);
    if (style & NS_STYLE_MONO) return font_mono();
    if (style & NS_STYLE_BOLD) return font_bold();
    return font_ui();
}

static int ns_line_h(uint8_t heading, uint8_t style) {
    (void)style;
    if (heading == 1) return 28;
    if (heading == 2) return 24;
    if (heading == 3) return 21;
    if (heading >= 4) return 19;
    return 18;
}

static void ns_append_char(ns_page_t *p, char c) {
    if (p->text_len + 1 >= NS_TEXT_CAP) return;
    p->text_buf[p->text_len++] = c;
    p->text_buf[p->text_len] = '\0';
}

static int ns_add_link(ns_page_t *p, const char *href, size_t len) {
    if (p->link_count >= NS_MAX_LINKS) return -1;
    int idx = p->link_count++;
    size_t n = 0;
    for (size_t i = 0; i < len && n < NS_HREF_LEN - 1; i++) {
        if (href[i] == '&' && i + 4 < len && ns_istrieq(href + i, "&amp;", 5)) {
            p->links[idx][n++] = '&';
            i += 4;
        } else if (href[i] == '&' && i + 3 < len && ns_istrieq(href + i, "&lt;", 4)) {
            p->links[idx][n++] = '<';
            i += 3;
        } else if (href[i] == '&' && i + 3 < len && ns_istrieq(href + i, "&gt;", 4)) {
            p->links[idx][n++] = '>';
            i += 3;
        } else if (href[i] == '&' && i + 5 < len && ns_istrieq(href + i, "&quot;", 6)) {
            p->links[idx][n++] = '"';
            i += 5;
        } else {
            p->links[idx][n++] = href[i];
        }
    }
    p->links[idx][n] = '\0';
    return idx;
}

static void ns_emit_tok(ns_page_t *p, ns_tok_kind_t kind, uint32_t off, uint16_t len,
                        int16_t link_idx, uint8_t heading, uint8_t flags) {
    if (p->tok_count >= NS_MAX_TOKS) return;
    ns_tok_t *t = &p->toks[p->tok_count++];
    t->kind = kind;
    t->text_off = off;
    t->text_len = len;
    t->link_idx = link_idx;
    t->heading = heading;
    t->flags = flags;
}

static char ns_map_codepoint(uint32_t cp) {
    if (cp >= 0x20 && cp <= 0x7E) return (char)cp;
    if (cp == 0xA0) return ' ';
    if (cp == 0x09) return ' ';
    if (cp == 0x0A || cp == 0x0D) return '\n';
    if (cp == 0x2013 || cp == 0x2014 || cp == 0x2212) return '-';
    if (cp == 0x2018 || cp == 0x2019) return '\'';
    if (cp == 0x201C || cp == 0x201D) return '"';
    if (cp == 0x2022 || cp == 0x00B7) return '*';
    if (cp == 0x2026) return '.';
    if (cp == 0x00AB) return '<';
    if (cp == 0x00BB) return '>';
    if (cp == 0x00D7) return 'x';
    if (cp == 0x00F7) return '/';
    if (cp == 0x00A9) return 'c';
    if (cp == 0x00AE) return 'R';
    if (cp == 0x2192) return '>';
    if (cp == 0x2190) return '<';
    return '?';
}

static int ns_hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static char ns_decode_entity(const char *s, size_t rem, size_t *consumed) {
    if (rem >= 3 && s[0] == '&' && s[1] == '#') {
        size_t pos = 2;
        uint32_t cp = 0;
        bool ok = false;
        if (pos < rem && (s[pos] == 'x' || s[pos] == 'X')) {
            pos++;
            while (pos < rem && pos < 10) {
                int hv = ns_hex_val(s[pos]);
                if (hv < 0) break;
                cp = (cp << 4) | (uint32_t)hv;
                ok = true;
                pos++;
            }
        } else {
            while (pos < rem && pos < 10 && s[pos] >= '0' && s[pos] <= '9') {
                cp = cp * 10 + (uint32_t)(s[pos] - '0');
                ok = true;
                pos++;
            }
        }
        if (ok && pos < rem && s[pos] == ';') {
            *consumed = pos + 1;
            return ns_map_codepoint(cp);
        }
    }

    if (rem >= 5 && ns_istrieq(s, "&amp;", 5))    { *consumed = 5; return '&'; }
    if (rem >= 4 && ns_istrieq(s, "&lt;", 4))     { *consumed = 4; return '<'; }
    if (rem >= 4 && ns_istrieq(s, "&gt;", 4))     { *consumed = 4; return '>'; }
    if (rem >= 6 && ns_istrieq(s, "&quot;", 6))   { *consumed = 6; return '"'; }
    if (rem >= 6 && ns_istrieq(s, "&apos;", 6))   { *consumed = 6; return '\''; }
    if (rem >= 6 && ns_istrieq(s, "&nbsp;", 6))   { *consumed = 6; return ' '; }
    if (rem >= 7 && ns_istrieq(s, "&mdash;", 7))  { *consumed = 7; return '-'; }
    if (rem >= 7 && ns_istrieq(s, "&ndash;", 7))  { *consumed = 7; return '-'; }
    if (rem >= 8 && ns_istrieq(s, "&hellip;", 8)) { *consumed = 8; return '.'; }
    if (rem >= 6 && ns_istrieq(s, "&copy;", 6))   { *consumed = 6; return 'c'; }
    if (rem >= 5 && ns_istrieq(s, "&reg;", 5))    { *consumed = 5; return 'R'; }
    if (rem >= 7 && ns_istrieq(s, "&trade;", 7))  { *consumed = 7; return 'T'; }
    if (rem >= 6 && ns_istrieq(s, "&bull;", 6))   { *consumed = 6; return '*'; }
    if (rem >= 8 && ns_istrieq(s, "&middot;", 8)) { *consumed = 8; return '.'; }
    if (rem >= 7 && ns_istrieq(s, "&raquo;", 7))  { *consumed = 7; return '>'; }
    if (rem >= 7 && ns_istrieq(s, "&laquo;", 7))  { *consumed = 7; return '<'; }
    if (rem >= 6 && ns_istrieq(s, "&rarr;", 6))   { *consumed = 6; return '>'; }
    if (rem >= 6 && ns_istrieq(s, "&larr;", 6))   { *consumed = 6; return '<'; }
    if (rem >= 7 && ns_istrieq(s, "&times;", 7))  { *consumed = 7; return 'x'; }
    if (rem >= 8 && ns_istrieq(s, "&divide;", 8)) { *consumed = 8; return '/'; }
    if (rem >= 6 && ns_istrieq(s, "&sect;", 6))   { *consumed = 6; return 'S'; }
    *consumed = 1;
    return '&';
}

/* Extract decoded HTML attribute value from tag substring [tag, tag+tlen). */
static bool ns_get_attr(const char *tag, size_t tlen, const char *attr,
                        char *out, int out_size) {
    size_t alen = strlen(attr);
    if (!tag || !attr || !out || out_size <= 0) return false;

    for (size_t k = 1; k + alen + 1 <= tlen; k++) {
        char prev = tag[k - 1];
        if (prev != ' ' && prev != '\t' && prev != '\n' && prev != '\r') continue;
        if (!ns_istrieq(tag + k, attr, alen)) continue;
        size_t v = k + alen;
        while (v < tlen && (tag[v] == ' ' || tag[v] == '\t')) v++;
        if (v >= tlen || tag[v] != '=') continue;
        v++;
        while (v < tlen && (tag[v] == ' ' || tag[v] == '\t')) v++;
        if (v >= tlen) { out[0] = '\0'; return true; }
        char q = 0;
        if (tag[v] == '"' || tag[v] == '\'') q = tag[v++];
        size_t vs = v;
        while (v < tlen) {
            if (q) {
                if (tag[v] == q) break;
            } else {
                if (tag[v] == ' ' || tag[v] == '\t' || tag[v] == '\n' ||
                    tag[v] == '\r' || tag[v] == '>' || tag[v] == '/') {
                    break;
                }
            }
            v++;
        }
        int n = 0;
        for (size_t i = vs; i < v && n < out_size - 1; i++) {
            if (tag[i] == '&') {
                size_t cons = 1;
                out[n++] = ns_decode_entity(tag + i, v - i, &cons);
                i += cons - 1;
            } else {
                out[n++] = tag[i];
            }
        }
        out[n] = '\0';
        return true;
    }
    return false;
}

static bool ns_ensure_forms(ns_page_t *p) {
    if (!p->forms) {
        p->forms = (ns_form_t *)kzalloc(sizeof(ns_form_t) * NS_MAX_FORMS);
    }
    if (!p->inputs) {
        p->inputs = (ns_input_t *)kzalloc(sizeof(ns_input_t) * NS_MAX_INPUTS);
    }
    return p->forms && p->inputs;
}

/* Strip HTTP headers ONLY when buffer starts with "HTTP/". */
static const char *ns_strip_http_headers(const char *buf, size_t len, size_t *body_len) {
    if (!buf || !body_len || len < 5) {
        if (body_len) *body_len = 0;
        return NULL;
    }
    if (strncmp(buf, "HTTP/", 5) != 0) {
        *body_len = 0;
        return NULL;
    }
    int off = http_find_body(buf, (int)len);
    if (off > 0 && (size_t)off <= len) {
        *body_len = len - (size_t)off;
        return buf + off;
    }
    *body_len = 0;
    return NULL;
}

static void ns_parse_plain_text(ns_page_t *p, const char *txt, size_t len) {
    uint32_t run_start = p->text_len;
    for (size_t i = 0; i < len; i++) {
        char c = txt[i];
        if (c == '\r') continue;
        if (c == '\n') {
            if (p->text_len > run_start) {
                ns_emit_tok(p, TOK_TEXT, run_start, (uint16_t)(p->text_len - run_start),
                            -1, 0, NS_STYLE_MONO | NS_TOK_PRE);
            }
            ns_emit_tok(p, TOK_BR, 0, 0, -1, 0, NS_STYLE_MONO | NS_TOK_PRE);
            run_start = p->text_len;
            continue;
        }
        ns_append_char(p, (c >= 0x20 && c <= 0x7E) || c == '\t' ? c : '?');
    }
    if (p->text_len > run_start) {
        ns_emit_tok(p, TOK_TEXT, run_start, (uint16_t)(p->text_len - run_start),
                    -1, 0, NS_STYLE_MONO | NS_TOK_PRE);
    }
}

static bool ns_looks_like_html(const char *s, size_t len) {
    for (size_t i = 0; i + 1 < len; i++) {
        if (s[i] == '<') {
            char next = s[i + 1];
            if ((next >= 'a' && next <= 'z') || (next >= 'A' && next <= 'Z') ||
                next == '!' || next == '/') {
                return true;
            }
        }
    }
    return false;
}

static void ns_parse_html(ns_page_t *p, const char *html, size_t len) {
    if (!ns_looks_like_html(html, len)) {
        ns_parse_plain_text(p, html, len);
        return;
    }

    bool in_head = false, in_style = false, in_script = false, in_title = false;
    bool in_noscript = false, in_svg = false, in_button = false;
    bool bold = false, italic = false, mono = false, pre = false, quote = false;
    uint8_t heading = 0;
    int16_t cur_link = -1;
    int16_t cur_form = -1;
    int16_t cur_button_inp = -1;
    size_t title_len = 0;

    bool list_ordered[NS_MAX_LISTS];
    int  list_counter[NS_MAX_LISTS];
    int  list_depth = 0;

    uint32_t run_start = p->text_len;
    bool last_space = true;

    for (size_t i = 0; i < len; i++) {
        char c = html[i];
        if (c == '<') {
            /* Skip HTML comments <!-- ... --> */
            if (i + 3 < len && html[i + 1] == '!' && html[i + 2] == '-' && html[i + 3] == '-') {
                size_t j = i + 4;
                while (j + 2 < len && !(html[j] == '-' && html[j + 1] == '-' && html[j + 2] == '>')) {
                    j++;
                }
                i = (j + 2 < len) ? (j + 2) : len;
                continue;
            }

            bool skip = in_head || in_style || in_script || in_noscript || in_svg || in_title || in_button;
            if (!skip && p->text_len > run_start) {
                uint8_t fl = (bold || heading > 0 ? NS_STYLE_BOLD : 0) |
                             (italic ? NS_STYLE_ITALIC : 0) |
                             (mono || pre ? NS_STYLE_MONO : 0) |
                             (heading > 0 ? NS_STYLE_HEADING : 0) |
                             (heading == 1 || heading == 2 ? NS_STYLE_BIG : 0) |
                             (quote ? NS_STYLE_QUOTE : 0) |
                             (pre ? NS_TOK_PRE : 0);
                ns_emit_tok(p, TOK_TEXT, run_start, (uint16_t)(p->text_len - run_start),
                            cur_link, heading, fl);
            }

            size_t j = i + 1;
            char qch = 0;
            while (j < len) {
                if (qch) {
                    if (html[j] == qch) qch = 0;
                } else {
                    if (html[j] == '"' || html[j] == '\'') qch = html[j];
                    else if (html[j] == '>') break;
                }
                j++;
            }
            if (j >= len) break;

            const char *tag = html + i + 1;
            size_t tlen = j - (i + 1);
            bool closing = false;
            bool self_close = (tlen > 0 && tag[tlen - 1] == '/');
            if (tlen > 0 && tag[0] == '/') {
                closing = true;
                tag++;
                tlen--;
            }
            size_t nlen = 0;
            while (nlen < tlen && tag[nlen] != ' ' && tag[nlen] != '\t' &&
                   tag[nlen] != '\n' && tag[nlen] != '\r' && tag[nlen] != '/') {
                nlen++;
            }

            if (nlen == 4 && ns_istrieq(tag, "head", 4)) {
                in_head = !closing;
            } else if (nlen == 4 && ns_istrieq(tag, "body", 4)) {
                if (!closing) in_head = false;
            } else if (nlen == 5 && ns_istrieq(tag, "style", 5)) {
                if (!self_close) in_style = !closing;
            } else if (nlen == 6 && ns_istrieq(tag, "script", 6)) {
                if (!self_close) in_script = !closing;
            } else if (nlen == 8 && ns_istrieq(tag, "noscript", 8)) {
                if (!self_close) in_noscript = !closing;
            } else if (nlen == 3 && ns_istrieq(tag, "svg", 3)) {
                if (!self_close) in_svg = !closing;
            } else if (nlen == 5 && ns_istrieq(tag, "title", 5)) {
                in_title = !closing;
                if (!closing) title_len = 0;
            } else if (!in_style && !in_script && !in_noscript && !in_svg) {
                if (nlen == 2 && ns_lower(tag[0]) == 'h' && tag[1] >= '1' && tag[1] <= '6') {
                    if (!closing) {
                        ns_emit_tok(p, TOK_PARA_END, 0, 0, -1, 0, 0);
                        heading = (uint8_t)(tag[1] - '0');
                    } else {
                        heading = 0;
                        ns_emit_tok(p, TOK_PARA_END, 0, 0, -1, 0, 0);
                    }
                    last_space = true;
                } else if ((nlen == 1 && ns_istrieq(tag, "p", 1)) ||
                           (nlen == 3 && ns_istrieq(tag, "div", 3)) ||
                           (nlen == 7 && ns_istrieq(tag, "section", 7)) ||
                           (nlen == 7 && ns_istrieq(tag, "article", 7)) ||
                           (nlen == 6 && ns_istrieq(tag, "header", 6)) ||
                           (nlen == 6 && ns_istrieq(tag, "footer", 6)) ||
                           (nlen == 4 && ns_istrieq(tag, "main", 4)) ||
                           (nlen == 3 && ns_istrieq(tag, "nav", 3)) ||
                           (nlen == 2 && ns_istrieq(tag, "tr", 2))) {
                    ns_emit_tok(p, TOK_PARA_END, 0, 0, -1, 0, 0);
                    last_space = true;
                } else if (nlen == 2 && ns_istrieq(tag, "br", 2)) {
                    ns_emit_tok(p, TOK_BR, 0, 0, -1, 0, 0);
                    last_space = true;
                } else if (nlen == 2 && ns_istrieq(tag, "hr", 2)) {
                    ns_emit_tok(p, TOK_HR, 0, 0, -1, 0, 0);
                    last_space = true;
                } else if (nlen == 2 && ns_istrieq(tag, "ul", 2)) {
                    ns_emit_tok(p, TOK_PARA_END, 0, 0, -1, 0, 0);
                    if (!closing && list_depth < NS_MAX_LISTS) {
                        list_ordered[list_depth] = false;
                        list_counter[list_depth] = 0;
                        list_depth++;
                    } else if (closing && list_depth > 0) {
                        list_depth--;
                    }
                    last_space = true;
                } else if (nlen == 2 && ns_istrieq(tag, "ol", 2)) {
                    ns_emit_tok(p, TOK_PARA_END, 0, 0, -1, 0, 0);
                    if (!closing && list_depth < NS_MAX_LISTS) {
                        list_ordered[list_depth] = true;
                        list_counter[list_depth] = 0;
                        list_depth++;
                    } else if (closing && list_depth > 0) {
                        list_depth--;
                    }
                    last_space = true;
                } else if (nlen == 2 && ns_istrieq(tag, "li", 2)) {
                    if (!closing) {
                        ns_emit_tok(p, TOK_BR, 0, 0, -1, 0, 0);
                        if (list_depth > 0 && list_ordered[list_depth - 1]) {
                            list_counter[list_depth - 1]++;
                            ns_emit_tok(p, TOK_OL_NUM, 0, 0,
                                        (int16_t)list_counter[list_depth - 1], 0, 0);
                        } else {
                            ns_emit_tok(p, TOK_BULLET, 0, 0, -1, 0, 0);
                        }
                    } else {
                        ns_emit_tok(p, TOK_BR, 0, 0, -1, 0, 0);
                    }
                    last_space = true;
                } else if ((nlen == 1 && ns_istrieq(tag, "b", 1)) ||
                           (nlen == 6 && ns_istrieq(tag, "strong", 6))) {
                    bold = !closing;
                } else if ((nlen == 1 && ns_istrieq(tag, "i", 1)) ||
                           (nlen == 2 && ns_istrieq(tag, "em", 2))) {
                    italic = !closing;
                } else if ((nlen == 4 && ns_istrieq(tag, "code", 4)) ||
                           (nlen == 3 && ns_istrieq(tag, "kbd", 3)) ||
                           (nlen == 4 && ns_istrieq(tag, "samp", 4)) ||
                           (nlen == 2 && ns_istrieq(tag, "tt", 2))) {
                    mono = !closing;
                } else if (nlen == 3 && ns_istrieq(tag, "pre", 3)) {
                    if (!closing) ns_emit_tok(p, TOK_PARA_END, 0, 0, -1, 0, 0);
                    pre = !closing;
                    if (closing) ns_emit_tok(p, TOK_PARA_END, 0, 0, -1, 0, 0);
                    last_space = true;
                } else if (nlen == 10 && ns_istrieq(tag, "blockquote", 10)) {
                    if (!closing) ns_emit_tok(p, TOK_PARA_END, 0, 0, -1, 0, 0);
                    quote = !closing;
                    if (closing) ns_emit_tok(p, TOK_PARA_END, 0, 0, -1, 0, 0);
                    last_space = true;
                } else if (nlen == 1 && ns_istrieq(tag, "a", 1)) {
                    if (closing) {
                        cur_link = -1;
                    } else {
                        char href[NS_HREF_LEN];
                        if (ns_get_attr(tag, tlen, "href", href, (int)sizeof(href)) && href[0]) {
                            cur_link = (int16_t)ns_add_link(p, href, strlen(href));
                        } else {
                            cur_link = -1;
                        }
                    }
                } else if (nlen == 4 && ns_istrieq(tag, "form", 4)) {
                    ns_emit_tok(p, TOK_PARA_END, 0, 0, -1, 0, 0);
                    if (closing) {
                        cur_form = -1;
                    } else if (ns_ensure_forms(p) && p->form_count < NS_MAX_FORMS) {
                        int fi = p->form_count++;
                        ns_form_t *fm = &p->forms[fi];
                        memset(fm, 0, sizeof(*fm));
                        ns_get_attr(tag, tlen, "action", fm->action, (int)sizeof(fm->action));
                        char meth[16];
                        if (ns_get_attr(tag, tlen, "method", meth, (int)sizeof(meth)) &&
                            strncasecmp(meth, "post", 4) == 0) {
                            fm->is_post = true;
                        }
                        cur_form = (int16_t)fi;
                    }
                    last_space = true;
                } else if (nlen == 5 && ns_istrieq(tag, "input", 5) && !closing) {
                    if (ns_ensure_forms(p) && p->input_count < NS_MAX_INPUTS) {
                        char ttype[24] = "text";
                        ns_get_attr(tag, tlen, "type", ttype, (int)sizeof(ttype));
                        ns_inp_kind_t kind = INP_TEXT;
                        if (strncasecmp(ttype, "submit", 6) == 0 ||
                            strncasecmp(ttype, "button", 6) == 0) {
                            kind = INP_SUBMIT;
                        } else if (strncasecmp(ttype, "hidden", 6) == 0) {
                            kind = INP_HIDDEN;
                        } else if (strncasecmp(ttype, "checkbox", 8) == 0 ||
                                   strncasecmp(ttype, "radio", 5) == 0) {
                            kind = INP_HIDDEN;
                        }

                        int ii = p->input_count++;
                        ns_input_t *in = &p->inputs[ii];
                        memset(in, 0, sizeof(*in));
                        in->kind = kind;
                        in->form_idx = cur_form;
                        ns_get_attr(tag, tlen, "name", in->name, (int)sizeof(in->name));
                        ns_get_attr(tag, tlen, "value", in->value, (int)sizeof(in->value));
                        ns_get_attr(tag, tlen, "placeholder", in->placeholder, (int)sizeof(in->placeholder));
                        in->val_len = (int)strlen(in->value);
                        if (kind == INP_TEXT) {
                            ns_emit_tok(p, TOK_INPUT, 0, 0, (int16_t)ii, 0, 0);
                            last_space = true;
                        } else if (kind == INP_SUBMIT) {
                            if (!in->value[0]) {
                                strcpy(in->value, "Submit");
                                in->val_len = 6;
                            }
                            ns_emit_tok(p, TOK_BUTTON, 0, 0, (int16_t)ii, 0, 0);
                            last_space = true;
                        }
                    }
                } else if (nlen == 6 && ns_istrieq(tag, "button", 6)) {
                    if (!closing) {
                        if (ns_ensure_forms(p) && p->input_count < NS_MAX_INPUTS) {
                            int ii = p->input_count++;
                            ns_input_t *in = &p->inputs[ii];
                            memset(in, 0, sizeof(*in));
                            in->kind = INP_SUBMIT;
                            in->form_idx = cur_form;
                            ns_get_attr(tag, tlen, "name", in->name, (int)sizeof(in->name));
                            ns_get_attr(tag, tlen, "value", in->value, (int)sizeof(in->value));
                            in->val_len = (int)strlen(in->value);
                            cur_button_inp = (int16_t)ii;
                            in_button = true;
                            ns_emit_tok(p, TOK_BUTTON, 0, 0, (int16_t)ii, 0, 0);
                        }
                    } else {
                        if (in_button && cur_button_inp >= 0 && cur_button_inp < p->input_count) {
                            if (!p->inputs[cur_button_inp].value[0]) {
                                strcpy(p->inputs[cur_button_inp].value, "Search");
                                p->inputs[cur_button_inp].val_len = 6;
                            }
                        }
                        in_button = false;
                        cur_button_inp = -1;
                        last_space = true;
                    }
                }
            }

            i = j;
            run_start = p->text_len;
            continue;
        }

        if (in_style || in_script || in_noscript || in_svg) continue;

        char ch = c;
        if (c == '&') {
            size_t cons = 1;
            ch = ns_decode_entity(html + i, len - i, &cons);
            i += cons - 1;
        }

        if (in_title) {
            if (ch != '\n' && ch != '\r' && title_len + 1 < NS_TITLE_LEN) {
                p->title[title_len++] = ch;
                p->title[title_len] = '\0';
            }
            continue;
        }

        if (in_button && cur_button_inp >= 0 && cur_button_inp < p->input_count) {
            ns_input_t *in = &p->inputs[cur_button_inp];
            if (ch != '\n' && ch != '\r' && in->val_len + 1 < (int)sizeof(in->value)) {
                if (!(ch == ' ' && in->val_len == 0)) {
                    in->value[in->val_len++] = ch;
                    in->value[in->val_len] = '\0';
                }
            }
            continue;
        }

        if (in_head) continue;

        if (pre) {
            if (ch == '\r') continue;
            if (ch == '\n') {
                if (p->text_len > run_start) {
                    ns_emit_tok(p, TOK_TEXT, run_start, (uint16_t)(p->text_len - run_start),
                                cur_link, heading, NS_STYLE_MONO | NS_TOK_PRE | (quote ? NS_STYLE_QUOTE : 0));
                }
                ns_emit_tok(p, TOK_BR, 0, 0, -1, 0, NS_STYLE_MONO | NS_TOK_PRE);
                run_start = p->text_len;
                continue;
            }
            ns_append_char(p, ch);
            continue;
        }

        if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
            if (!last_space) {
                ns_append_char(p, ' ');
                last_space = true;
            }
        } else {
            ns_append_char(p, ch);
            last_space = false;
        }
    }

    if (!in_head && !in_style && !in_script && !in_noscript && !in_svg && !in_title &&
        !in_button && p->text_len > run_start) {
        uint8_t fl = (bold || heading > 0 ? NS_STYLE_BOLD : 0) |
                     (italic ? NS_STYLE_ITALIC : 0) |
                     (mono || pre ? NS_STYLE_MONO : 0) |
                     (heading > 0 ? NS_STYLE_HEADING : 0) |
                     (heading == 1 || heading == 2 ? NS_STYLE_BIG : 0) |
                     (quote ? NS_STYLE_QUOTE : 0) |
                     (pre ? NS_TOK_PRE : 0);
        ns_emit_tok(p, TOK_TEXT, run_start, (uint16_t)(p->text_len - run_start),
                    cur_link, heading, fl);
    }
}

static void ns_add_run(ns_page_t *p, ns_run_kind_t kind, int x, int y, int w, int h,
                       uint32_t off, uint16_t len, int16_t link_idx, uint8_t style,
                       color_t color, color_t bg) {
    if (p->run_count >= NS_MAX_RUNS) return;
    ns_run_t *r = &p->runs[p->run_count++];
    r->kind = kind;
    r->x = x;
    r->y = y;
    r->w = w;
    r->h = h;
    r->text_off = off;
    r->text_len = len;
    r->link_idx = link_idx;
    r->style = style;
    r->color = color;
    r->bg = bg;
}

static int ns_measure_n(const baked_font_t *f, const char *s, int n) {
    char tmp[256];
    int total = 0;
    int pos = 0;
    while (pos < n) {
        int chunk = n - pos;
        if (chunk > (int)sizeof(tmp) - 1) chunk = (int)sizeof(tmp) - 1;
        memcpy(tmp, s + pos, (size_t)chunk);
        tmp[chunk] = '\0';
        total += text_width(f, tmp);
        pos += chunk;
    }
    return total;
}

void ns_page_relayout(ns_page_t *p, int viewport_w) {
    if (!p) return;
    if (viewport_w < 160) viewport_w = 160;
    p->viewport_w = viewport_w;
    p->run_count = 0;

    int max_x = viewport_w - NS_PAD_X;
    int cur_x = NS_PAD_X;
    int cur_y = NS_PAD_Y;
    int cur_lh = 18;
    bool line_has_content = false;

    for (int i = 0; i < p->tok_count; i++) {
        ns_tok_t *t = &p->toks[i];
        if (t->kind == TOK_BR) {
            if (line_has_content) {
                cur_y += cur_lh;
                cur_x = NS_PAD_X;
                line_has_content = false;
                cur_lh = 18;
            } else {
                cur_y += 10;
            }
            continue;
        }
        if (t->kind == TOK_PARA_END) {
            if (line_has_content) {
                cur_y += cur_lh + 6;
                cur_x = NS_PAD_X;
                line_has_content = false;
                cur_lh = 18;
            } else if (cur_y > NS_PAD_Y) {
                cur_y += 6;
            }
            continue;
        }
        if (t->kind == TOK_HR) {
            if (line_has_content) {
                cur_y += cur_lh + 6;
                cur_x = NS_PAD_X;
                line_has_content = false;
            }
            ns_add_run(p, RUN_HR, NS_PAD_X, cur_y + 5, viewport_w - NS_PAD_X * 2, 1,
                       0, 0, -1, 0, TH_BORDER, 0);
            cur_y += 14;
            continue;
        }
        if (t->kind == TOK_BULLET) {
            cur_x = NS_PAD_X + 14;
            ns_add_run(p, RUN_BULLET, NS_PAD_X + 3, cur_y, 8, 18,
                       0, 0, -1, 0, TH_ACCENT_PRIMARY, 0);
            line_has_content = true;
            continue;
        }
        if (t->kind == TOK_OL_NUM) {
            ns_add_run(p, RUN_OL_NUM, NS_PAD_X, cur_y, 20, 18,
                       0, 0, t->link_idx, NS_STYLE_BOLD, TH_ACCENT_PRIMARY, 0);
            cur_x = NS_PAD_X + 20;
            line_has_content = true;
            continue;
        }
        if (t->kind == TOK_INPUT) {
            if (!p->inputs || t->link_idx < 0 || t->link_idx >= p->input_count) continue;
            ns_input_t *in = &p->inputs[t->link_idx];
            int iw = viewport_w - NS_PAD_X * 2 - 96;
            if (iw > 320) iw = 320;
            if (iw < 140) iw = 140;
            int ih = 28;
            if (cur_x + iw > max_x && line_has_content) {
                cur_y += cur_lh + 4;
                cur_x = NS_PAD_X;
                line_has_content = false;
            }
            in->x = cur_x;
            in->y = cur_y;
            in->w = iw;
            in->h = ih;
            ns_add_run(p, RUN_INPUT, in->x, in->y, in->w, in->h,
                       0, 0, t->link_idx, 0, TH_TEXT_PRIMARY, TH_SURFACE_ALT);
            cur_x += iw + 8;
            if (ih + 4 > cur_lh) cur_lh = ih + 4;
            line_has_content = true;
            continue;
        }
        if (t->kind == TOK_BUTTON) {
            if (!p->inputs || t->link_idx < 0 || t->link_idx >= p->input_count) continue;
            ns_input_t *in = &p->inputs[t->link_idx];
            const char *lbl = in->value[0] ? in->value : "Search";
            int bw = text_width(font_bold(), lbl) + 24;
            if (bw < 64) bw = 64;
            int bh = 28;
            if (cur_x + bw > max_x && line_has_content) {
                cur_y += cur_lh + 4;
                cur_x = NS_PAD_X;
                line_has_content = false;
            }
            in->x = cur_x;
            in->y = cur_y;
            in->w = bw;
            in->h = bh;
            ns_add_run(p, RUN_BUTTON, in->x, in->y, in->w, in->h,
                       0, 0, t->link_idx, 0, RGB(0xFF, 0xFF, 0xFF), TH_ACCENT_PRIMARY);
            cur_x += bw + 8;
            if (bh + 4 > cur_lh) cur_lh = bh + 4;
            line_has_content = true;
            continue;
        }

        /* TOK_TEXT: word-wrap across lines */
        uint8_t style = (uint8_t)(t->flags & 0x3F);
        bool is_pre = (t->flags & NS_TOK_PRE) != 0;
        const baked_font_t *f = ns_font_for(style);
        int lh = ns_line_h(t->heading, style);
        if (lh > cur_lh) cur_lh = lh;

        color_t col = TH_TEXT_PRIMARY;
        if (t->link_idx >= 0) col = TH_ACCENT_PRIMARY;
        else if (t->heading == 1) col = TH_TEXT_PRIMARY;
        else if (t->heading == 2) col = TH_ACCENT_PRIMARY;
        else if (t->heading == 3) col = RGB(0xA8, 0xC8, 0xFF);
        else if (t->heading >= 4) col = TH_TEXT_SECONDARY;
        else if (style & NS_STYLE_QUOTE) col = TH_TEXT_SECONDARY;
        else if (style & NS_STYLE_MONO) col = RGB(0x9C, 0xE5, 0xB8);
        else if (style & NS_STYLE_ITALIC) col = TH_TEXT_SECONDARY;

        int base_x = (style & NS_STYLE_QUOTE) ? (NS_PAD_X + 14) : NS_PAD_X;
        if (cur_x < base_x) cur_x = base_x;

        const char *txt = p->text_buf + t->text_off;
        uint16_t rem = t->text_len;
        uint32_t off = t->text_off;

        while (rem > 0) {
            if (!line_has_content && !is_pre) {
                while (rem > 0 && *txt == ' ') {
                    txt++;
                    off++;
                    rem--;
                }
                if (rem == 0) break;
            }

            int avail = max_x - cur_x;
            if (avail < 40 && line_has_content) {
                cur_y += cur_lh;
                cur_x = base_x;
                line_has_content = false;
                cur_lh = lh;
                continue;
            }

            uint16_t fit = 0;
            uint16_t last_space_fit = 0;
            while (fit < rem) {
                uint16_t next = (uint16_t)(fit + 1);
                int w = ns_measure_n(f, txt, next);
                if (w > avail && fit > 0) break;
                fit = next;
                if (txt[fit - 1] == ' ') last_space_fit = fit;
            }
            if (fit < rem && last_space_fit > 0 && !is_pre) {
                fit = last_space_fit;
            }

            int rw = ns_measure_n(f, txt, fit);
            if (style & NS_STYLE_QUOTE) {
                ns_add_run(p, RUN_QUOTE_BAR, NS_PAD_X + 2, cur_y, 3, lh - 2,
                           0, 0, -1, 0, TH_ACCENT_PRIMARY, 0);
            }
            if (is_pre) {
                ns_add_run(p, RUN_CODE_BG, base_x - 4, cur_y,
                           viewport_w - NS_PAD_X * 2 + 4, lh - 1,
                           0, 0, -1, 0, 0, TH_SURFACE_ALT);
            } else if (style & NS_STYLE_MONO) {
                ns_add_run(p, RUN_CODE_BG, cur_x - 2, cur_y, rw + 4, lh - 2,
                           0, 0, -1, 0, 0, TH_SURFACE_ALT);
            }
            ns_add_run(p, RUN_TEXT, cur_x, cur_y, rw, lh,
                       off, fit, t->link_idx, style, col, 0);
            cur_x += rw;
            line_has_content = true;

            txt += fit;
            off += fit;
            rem = (uint16_t)(rem - fit);

            if (rem > 0) {
                cur_y += cur_lh;
                cur_x = base_x;
                line_has_content = false;
                cur_lh = lh;
            }
        }
    }

    if (line_has_content) cur_y += cur_lh;
    p->content_h = cur_y + NS_PAD_Y;
}

ns_page_t *ns_page_parse(const char *html, size_t len, int viewport_w) {
    if (!html) return NULL;
    ns_page_t *p = (ns_page_t *)kmalloc(sizeof(ns_page_t));
    if (!p) return NULL;
    memset(p, 0, sizeof(*p));
    p->active_input = -1;

    p->text_buf = (char *)kmalloc(NS_TEXT_CAP);
    p->toks = (ns_tok_t *)kmalloc(sizeof(ns_tok_t) * NS_MAX_TOKS);
    p->runs = (ns_run_t *)kmalloc(sizeof(ns_run_t) * NS_MAX_RUNS);
    if (!p->text_buf || !p->toks || !p->runs) {
        ns_page_free(p);
        return NULL;
    }
    p->text_buf[0] = '\0';

    size_t body_len = 0;
    const char *body = ns_strip_http_headers(html, len, &body_len);
    if (body && body_len > 0) {
        ns_parse_html(p, body, body_len);
    } else {
        ns_parse_html(p, html, len);
    }
    ns_page_relayout(p, viewport_w);
    return p;
}

ns_page_t *ns_page_parse_file(const char *vfs_path, int viewport_w) {
    if (!vfs_path) return NULL;
    vfs_node_t *n = vfs_resolve_path(vfs_path);
    if (!n || n->length == 0 || n->length > 256 * 1024) return NULL;
    char *buf = (char *)kmalloc((size_t)n->length + 1);
    if (!buf) return NULL;
    int r = vfs_read(n, 0, (uint32_t)n->length, buf);
    if (r <= 0) { kfree(buf); return NULL; }
    buf[r] = '\0';
    ns_page_t *p = ns_page_parse(buf, (size_t)r, viewport_w);
    kfree(buf);
    return p;
}

void ns_page_free(ns_page_t *p) {
    if (!p) return;
    if (p->forms) kfree(p->forms);
    if (p->inputs) kfree(p->inputs);
    if (p->text_buf) kfree(p->text_buf);
    if (p->toks) kfree(p->toks);
    if (p->runs) kfree(p->runs);
    kfree(p);
}

int ns_page_height(const ns_page_t *p) {
    return p ? p->content_h : 0;
}

const char *ns_page_title(const ns_page_t *p) {
    return p ? p->title : "";
}

bool ns_page_needs_wait(void) {
    return false;
}

void ns_page_paint(ns_page_t *p, surface_t *s, const rect_t *client, int scroll_y) {
    if (!p || !s || !client) return;

    surface_fill_rect(s, client, TH_BG_DEEP);

    char tmp[256];
    for (int i = 0; i < p->run_count; i++) {
        ns_run_t *r = &p->runs[i];
        int ry = client->y + r->y - scroll_y;
        if (ry < client->y || ry + r->h > client->y + client->h) continue;
        int rx = client->x + r->x;

        if (r->kind == RUN_HR) {
            rect_t hr = { rx, ry, r->w, 1 };
            surface_fill_rect(s, &hr, r->color);
            continue;
        }
        if (r->kind == RUN_QUOTE_BAR) {
            rect_t bar = { rx, ry, r->w, r->h };
            surface_rounded_fill(s, &bar, 1, r->color);
            continue;
        }
        if (r->kind == RUN_CODE_BG) {
            rect_t bg = { rx, ry, r->w, r->h };
            surface_rounded_fill(s, &bg, 3, r->bg);
            continue;
        }
        if (r->kind == RUN_BULLET) {
            rect_t dot = { rx, ry + 6, 5, 5 };
            surface_rounded_fill(s, &dot, 2, r->color);
            continue;
        }
        if (r->kind == RUN_OL_NUM) {
            char nb[16];
            snprintf(nb, sizeof(nb), "%d.", (int)r->link_idx);
            text_draw(s, font_bold(), rx, ry, nb, r->color);
            continue;
        }
        if (r->kind == RUN_INPUT) {
            if (!p->inputs || r->link_idx < 0 || r->link_idx >= p->input_count) continue;
            ns_input_t *in = &p->inputs[r->link_idx];
            bool focused = (p->active_input == r->link_idx);
            rect_t box = { rx, ry, r->w, r->h };
            surface_rounded_fill(s, &box, 4, TH_SURFACE);
            surface_rounded_outline(s, &box, 4,
                                    focused ? TH_ACCENT_PRIMARY : TH_BORDER,
                                    focused ? 2 : 1);
            const char *shown = in->value[0] ? in->value : in->placeholder;
            color_t tc = in->value[0] ? TH_TEXT_PRIMARY : TH_TEXT_MUTED;
            text_draw_fit(s, font_ui(), box.x + 8, box.y + (box.h - 13) / 2,
                          shown, box.w - 16, tc);
            if (focused) {
                int cx = box.x + 8 + text_width(font_ui(), in->value);
                if (cx < box.x + box.w - 6) {
                    rect_t caret = { cx, box.y + 6, 1, box.h - 12 };
                    surface_fill_rect(s, &caret, TH_ACCENT_PRIMARY);
                }
            }
            continue;
        }
        if (r->kind == RUN_BUTTON) {
            if (!p->inputs || r->link_idx < 0 || r->link_idx >= p->input_count) continue;
            ns_input_t *in = &p->inputs[r->link_idx];
            rect_t box = { rx, ry, r->w, r->h };
            surface_rounded_fill(s, &box, 4, r->bg);
            const char *lbl = in->value[0] ? in->value : "Search";
            int lw = text_width(font_bold(), lbl);
            text_draw(s, font_bold(), box.x + (box.w - lw) / 2,
                      box.y + (box.h - 13) / 2, lbl, r->color);
            continue;
        }

        const baked_font_t *f = ns_font_for(r->style);
        size_t n = r->text_len < sizeof(tmp) - 1 ? r->text_len : sizeof(tmp) - 1;
        memcpy(tmp, p->text_buf + r->text_off, n);
        tmp[n] = '\0';

        if (p->find_needle[0]) {
            size_t nlen = strlen(p->find_needle);
            for (size_t k = 0; k + nlen <= n; k++) {
                if (ns_istrieq(tmp + k, p->find_needle, nlen)) {
                    int hx = rx + ns_measure_n(f, tmp, (int)k);
                    int hw = ns_measure_n(f, tmp + k, (int)nlen);
                    rect_t hl = { hx, ry, hw, r->h - 2 };
                    surface_fill_rect(s, &hl, RGB(0x66, 0x4D, 0x00));
                }
            }
        }

        text_draw_n(s, f, rx, ry, tmp, client->x + client->w - rx, r->color);
        if (r->link_idx >= 0) {
            int uy = (r->style & NS_STYLE_BIG) ? (ry + 20) : (ry + 15);
            rect_t ul = { rx, uy, r->w, 1 };
            surface_fill_rect(s, &ul, r->color);
        }
    }
}

const char *ns_page_link_at(ns_page_t *p, int x, int y) {
    if (!p) return NULL;
    for (int i = 0; i < p->run_count; i++) {
        ns_run_t *r = &p->runs[i];
        if (r->kind == RUN_TEXT && r->link_idx >= 0 && r->link_idx < p->link_count) {
            if (x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h) {
                return p->links[r->link_idx];
            }
        }
    }
    return NULL;
}

int ns_page_scroll(ns_page_t *p, int delta) {
    if (!p) return 0;
    p->scroll_y += delta;
    if (p->scroll_y < 0) p->scroll_y = 0;
    if (p->scroll_y > p->content_h) p->scroll_y = p->content_h;
    return p->scroll_y;
}

int ns_page_find(ns_page_t *p, const char *needle) {
    if (!p) return 0;
    if (!needle || !needle[0]) {
        p->find_needle[0] = '\0';
        return 0;
    }
    size_t nlen = strlen(needle);
    if (nlen >= NS_FIND_LEN) nlen = NS_FIND_LEN - 1;
    memcpy(p->find_needle, needle, nlen);
    p->find_needle[nlen] = '\0';

    int count = 0;
    if (p->text_len >= nlen) {
        for (uint32_t i = 0; i + nlen <= p->text_len; i++) {
            if (ns_istrieq(p->text_buf + i, p->find_needle, nlen)) count++;
        }
    }
    return count;
}

/* ---- Interactive GET form helpers (used by gui/browser.c) --------------- */

static bool ns_build_form_url(ns_page_t *p, int form_idx, char *out_url, int out_size) {
    if (!p || !out_url || out_size <= 0 || !p->inputs) return false;
    const char *action = "";
    if (p->forms && form_idx >= 0 && form_idx < p->form_count) {
        action = p->forms[form_idx].action;
    }
    int pos = snprintf(out_url, (size_t)out_size, "%s", action);
    if (pos < 0 || pos >= out_size) return false;

    bool has_q = (strchr(out_url, '?') != NULL);
    for (int i = 0; i < p->input_count; i++) {
        ns_input_t *in = &p->inputs[i];
        if (in->form_idx != form_idx || !in->name[0]) continue;
        if (in->kind == INP_SUBMIT) continue;

        char ek[64];
        char ev[192];
        if (http_url_encode(in->name, ek, (int)sizeof(ek)) < 0) continue;
        if (http_url_encode(in->value, ev, (int)sizeof(ev)) < 0) continue;

        int n = snprintf(out_url + pos, (size_t)(out_size - pos), "%c%s=%s",
                         has_q ? '&' : '?', ek, ev);
        if (n <= 0 || pos + n >= out_size) break;
        pos += n;
        has_q = true;
    }
    return pos > 0;
}

bool ns_page_form_active(const ns_page_t *p) {
    return p && p->inputs && p->active_input >= 0 && p->active_input < p->input_count;
}

void ns_page_form_blur(ns_page_t *p) {
    if (p) p->active_input = -1;
}

/* Returns true if the click hit a form control; if out_url[0] != '\0', submit it. */
bool ns_page_form_click(ns_page_t *p, int x, int y, char *out_url, int out_size) {
    if (out_url && out_size > 0) out_url[0] = '\0';
    if (!p || !p->inputs) return false;

    for (int i = 0; i < p->input_count; i++) {
        ns_input_t *in = &p->inputs[i];
        if (in->kind == INP_HIDDEN) continue;
        if (x >= in->x && x < in->x + in->w && y >= in->y && y < in->y + in->h) {
            if (in->kind == INP_TEXT) {
                p->active_input = i;
                return true;
            }
            if (in->kind == INP_SUBMIT) {
                p->active_input = -1;
                if (out_url && out_size > 0) {
                    ns_build_form_url(p, in->form_idx, out_url, out_size);
                }
                return true;
            }
        }
    }
    p->active_input = -1;
    return false;
}

/* Returns true if the key was consumed; if out_url[0] != '\0', submit it. */
bool ns_page_form_key(ns_page_t *p, uint16_t keycode, char ascii,
                      char *out_url, int out_size) {
    if (out_url && out_size > 0) out_url[0] = '\0';
    if (!ns_page_form_active(p)) return false;

    ns_input_t *in = &p->inputs[p->active_input];
    if (keycode == GUIKEY_ESCAPE) {
        p->active_input = -1;
        return true;
    }
    if (keycode == GUIKEY_ENTER || ascii == '\r' || ascii == '\n') {
        if (out_url && out_size > 0) {
            ns_build_form_url(p, in->form_idx, out_url, out_size);
        }
        return true;
    }
    if (keycode == GUIKEY_BACKSPACE || ascii == '\b') {
        if (in->val_len > 0) {
            in->val_len--;
            in->value[in->val_len] = '\0';
        }
        return true;
    }
    if (ascii >= 0x20 && ascii <= 0x7E) {
        if (in->val_len + 1 < (int)sizeof(in->value)) {
            in->value[in->val_len++] = ascii;
            in->value[in->val_len] = '\0';
        }
        return true;
    }
    return false;
}
