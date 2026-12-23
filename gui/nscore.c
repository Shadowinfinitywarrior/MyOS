#include "nscore.h"
#include "text.h"
#include "theme.h"
#include "../kernel/heap.h"
#include "../fs/vfs.h"
#include "../lib/string.h"
#include "../lib/printf.h"

/* =========================================================================
 * Built-in lightweight HTML/CSS render core for MyOS Browser.
 *
 * Self-contained parser, word-wrapping block/inline layout engine, and
 * surface painter with clickable links, headings, code blocks, lists,
 * horizontal rules, find-in-page highlights, and responsive relayout.
 * ====================================================================== */

#define NS_MAX_RUNS     2048
#define NS_MAX_LINKS    256
#define NS_TITLE_LEN    128
#define NS_HREF_LEN     192
#define NS_TEXT_CAP     32768
#define NS_FIND_LEN     64
#define NS_PAD_X        16
#define NS_PAD_Y        14

typedef enum {
    RUN_TEXT = 0,
    RUN_HR,
    RUN_CODE_BG
} ns_run_kind_t;

typedef struct {
    ns_run_kind_t kind;
    int           x, y, w, h;
    uint32_t      text_off;
    uint16_t      text_len;
    int16_t       link_idx;   /* -1 if not a link */
    uint8_t       style;      /* bit 0: bold, bit 1: mono, bit 2: heading, bit 3: quote */
    color_t       color;
    color_t       bg;
} ns_run_t;

/* Token stream produced by HTML parser so ns_page_relayout() can re-wrap
 * without re-parsing the raw HTML. */
typedef enum {
    TOK_TEXT = 0,
    TOK_BR,
    TOK_PARA_END,
    TOK_HR,
    TOK_BULLET
} ns_tok_kind_t;

typedef struct {
    ns_tok_kind_t kind;
    uint32_t      text_off;
    uint16_t      text_len;
    int16_t       link_idx;
    uint8_t       heading;    /* 0 = body, 1..6 = h1..h6 */
    bool          bold;
    bool          mono;
    bool          pre;
    bool          quote;
} ns_tok_t;

#define NS_MAX_TOKS 2048

struct ns_page {
    char     *raw_html;
    size_t    raw_len;
    char      title[NS_TITLE_LEN];

    char     *text_buf;
    uint32_t  text_len;

    char      links[NS_MAX_LINKS][NS_HREF_LEN];
    int       link_count;

    ns_tok_t *toks;
    int       tok_count;

    ns_run_t *runs;
    int       run_count;

    int       viewport_w;
    int       content_h;
    int       scroll_y;
    char      find_needle[NS_FIND_LEN];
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
    if (style & 2) return font_mono();
    if (style & 1) return font_bold();
    return font_ui();
}

static int ns_line_h(uint8_t heading, uint8_t style) {
    (void)style;
    if (heading == 1) return 26;
    if (heading == 2) return 22;
    if (heading >= 3) return 20;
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
    size_t n = len < NS_HREF_LEN - 1 ? len : NS_HREF_LEN - 1;
    memcpy(p->links[idx], href, n);
    p->links[idx][n] = '\0';
    return idx;
}

static void ns_emit_tok(ns_page_t *p, ns_tok_kind_t kind, uint32_t off, uint16_t len,
                        int16_t link_idx, uint8_t heading, bool bold, bool mono,
                        bool pre, bool quote) {
    if (p->tok_count >= NS_MAX_TOKS) return;
    ns_tok_t *t = &p->toks[p->tok_count++];
    t->kind = kind;
    t->text_off = off;
    t->text_len = len;
    t->link_idx = link_idx;
    t->heading = heading;
    t->bold = bold;
    t->mono = mono;
    t->pre = pre;
    t->quote = quote;
}

static char ns_decode_entity(const char *s, size_t rem, size_t *consumed) {
    if (rem >= 5 && strncmp(s, "&amp;", 5) == 0)  { *consumed = 5; return '&'; }
    if (rem >= 4 && strncmp(s, "&lt;", 4) == 0)   { *consumed = 4; return '<'; }
    if (rem >= 4 && strncmp(s, "&gt;", 4) == 0)   { *consumed = 4; return '>'; }
    if (rem >= 6 && strncmp(s, "&quot;", 6) == 0) { *consumed = 6; return '"'; }
    if (rem >= 6 && strncmp(s, "&apos;", 6) == 0) { *consumed = 6; return '\''; }
    if (rem >= 5 && strncmp(s, "&#39;", 5) == 0)  { *consumed = 5; return '\''; }
    if (rem >= 6 && strncmp(s, "&nbsp;", 6) == 0) { *consumed = 6; return ' '; }
    if (rem >= 7 && strncmp(s, "&mdash;", 7) == 0){ *consumed = 7; return '-'; }
    if (rem >= 7 && strncmp(s, "&ndash;", 7) == 0){ *consumed = 7; return '-'; }
    if (rem >= 6 && strncmp(s, "&copy;", 6) == 0) { *consumed = 6; return 'c'; }
    *consumed = 1;
    return '&';
}

static void ns_parse_html(ns_page_t *p, const char *html, size_t len) {
    bool in_head = false, in_style = false, in_script = false, in_title = false;
    bool bold = false, mono = false, pre = false, quote = false;
    uint8_t heading = 0;
    int16_t cur_link = -1;
    size_t title_len = 0;

    uint32_t run_start = p->text_len;
    bool last_space = true;

    for (size_t i = 0; i < len; i++) {
        char c = html[i];
        if (c == '<') {
            /* Flush accumulated text token */
            if (!in_head && !in_style && !in_script && !in_title && p->text_len > run_start) {
                ns_emit_tok(p, TOK_TEXT, run_start, (uint16_t)(p->text_len - run_start),
                            cur_link, heading, bold || heading > 0, mono || pre, pre, quote);
            }

            size_t j = i + 1;
            while (j < len && html[j] != '>') j++;
            if (j >= len) break;

            const char *tag = html + i + 1;
            size_t tlen = j - (i + 1);
            bool closing = false;
            if (tlen > 0 && tag[0] == '/') {
                closing = true;
                tag++;
                tlen--;
            }
            /* Extract tag name */
            size_t nlen = 0;
            while (nlen < tlen && tag[nlen] != ' ' && tag[nlen] != '\t' &&
                   tag[nlen] != '\n' && tag[nlen] != '\r' && tag[nlen] != '/') {
                nlen++;
            }

            if (nlen == 4 && ns_istrieq(tag, "head", 4)) {
                in_head = !closing;
            } else if (nlen == 5 && ns_istrieq(tag, "style", 5)) {
                in_style = !closing;
            } else if (nlen == 6 && ns_istrieq(tag, "script", 6)) {
                in_script = !closing;
            } else if (nlen == 5 && ns_istrieq(tag, "title", 5)) {
                in_title = !closing;
                if (!closing) title_len = 0;
            } else if (!in_style && !in_script) {
                if (nlen == 2 && ns_lower(tag[0]) == 'h' && tag[1] >= '1' && tag[1] <= '6') {
                    if (!closing) {
                        ns_emit_tok(p, TOK_PARA_END, 0, 0, -1, 0, false, false, false, false);
                        heading = (uint8_t)(tag[1] - '0');
                    } else {
                        heading = 0;
                        ns_emit_tok(p, TOK_PARA_END, 0, 0, -1, 0, false, false, false, false);
                    }
                    last_space = true;
                } else if ((nlen == 1 && ns_istrieq(tag, "p", 1)) ||
                           (nlen == 3 && ns_istrieq(tag, "div", 3)) ||
                           (nlen == 7 && ns_istrieq(tag, "section", 7)) ||
                           (nlen == 6 && ns_istrieq(tag, "header", 6)) ||
                           (nlen == 6 && ns_istrieq(tag, "footer", 6)) ||
                           (nlen == 2 && ns_istrieq(tag, "tr", 2))) {
                    ns_emit_tok(p, TOK_PARA_END, 0, 0, -1, 0, false, false, false, false);
                    last_space = true;
                } else if (nlen == 2 && ns_istrieq(tag, "br", 2)) {
                    ns_emit_tok(p, TOK_BR, 0, 0, -1, 0, false, false, false, false);
                    last_space = true;
                } else if (nlen == 2 && ns_istrieq(tag, "hr", 2)) {
                    ns_emit_tok(p, TOK_HR, 0, 0, -1, 0, false, false, false, false);
                    last_space = true;
                } else if (nlen == 2 && ns_istrieq(tag, "li", 2)) {
                    if (!closing) {
                        ns_emit_tok(p, TOK_BR, 0, 0, -1, 0, false, false, false, false);
                        ns_emit_tok(p, TOK_BULLET, 0, 0, -1, 0, false, false, false, false);
                    } else {
                        ns_emit_tok(p, TOK_BR, 0, 0, -1, 0, false, false, false, false);
                    }
                    last_space = true;
                } else if ((nlen == 2 && ns_istrieq(tag, "ul", 2)) ||
                           (nlen == 2 && ns_istrieq(tag, "ol", 2))) {
                    ns_emit_tok(p, TOK_PARA_END, 0, 0, -1, 0, false, false, false, false);
                    last_space = true;
                } else if ((nlen == 1 && ns_istrieq(tag, "b", 1)) ||
                           (nlen == 6 && ns_istrieq(tag, "strong", 6))) {
                    bold = !closing;
                } else if ((nlen == 4 && ns_istrieq(tag, "code", 4)) ||
                           (nlen == 3 && ns_istrieq(tag, "kbd", 3))) {
                    mono = !closing;
                } else if (nlen == 3 && ns_istrieq(tag, "pre", 3)) {
                    if (!closing) ns_emit_tok(p, TOK_PARA_END, 0, 0, -1, 0, false, false, false, false);
                    pre = !closing;
                    if (closing) ns_emit_tok(p, TOK_PARA_END, 0, 0, -1, 0, false, false, false, false);
                    last_space = true;
                } else if (nlen == 10 && ns_istrieq(tag, "blockquote", 10)) {
                    if (!closing) ns_emit_tok(p, TOK_PARA_END, 0, 0, -1, 0, false, false, false, false);
                    quote = !closing;
                    if (closing) ns_emit_tok(p, TOK_PARA_END, 0, 0, -1, 0, false, false, false, false);
                    last_space = true;
                } else if (nlen == 1 && ns_istrieq(tag, "a", 1)) {
                    if (closing) {
                        cur_link = -1;
                    } else {
                        /* Find href="..." or href='...' */
                        cur_link = -1;
                        for (size_t k = 1; k + 5 < tlen; k++) {
                            if (ns_istrieq(tag + k, "href=", 5)) {
                                size_t v = k + 5;
                                char q = (tag[v] == '"' || tag[v] == '\'') ? tag[v++] : 0;
                                size_t vs = v;
                                while (v < tlen && (q ? tag[v] != q : (tag[v] != ' ' && tag[v] != '>'))) v++;
                                cur_link = (int16_t)ns_add_link(p, tag + vs, v - vs);
                                break;
                            }
                        }
                    }
                }
            }

            i = j;
            run_start = p->text_len;
            continue;
        }

        if (in_style || in_script) continue;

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

        if (in_head) continue;

        if (pre) {
            if (ch == '\r') continue;
            if (ch == '\n') {
                if (p->text_len > run_start) {
                    ns_emit_tok(p, TOK_TEXT, run_start, (uint16_t)(p->text_len - run_start),
                                cur_link, heading, bold, true, true, quote);
                }
                ns_emit_tok(p, TOK_BR, 0, 0, -1, 0, false, true, true, quote);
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

    if (!in_head && !in_style && !in_script && !in_title && p->text_len > run_start) {
        ns_emit_tok(p, TOK_TEXT, run_start, (uint16_t)(p->text_len - run_start),
                    cur_link, heading, bold || heading > 0, mono || pre, pre, quote);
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
            ns_add_run(p, RUN_HR, NS_PAD_X, cur_y + 4, viewport_w - NS_PAD_X * 2, 1,
                       0, 0, -1, 0, TH_BORDER, 0);
            cur_y += 12;
            continue;
        }
        if (t->kind == TOK_BULLET) {
            cur_x = NS_PAD_X + 12;
            ns_add_run(p, RUN_TEXT, NS_PAD_X + 2, cur_y, 10, 18,
                       0, 0, -1, 1, TH_ACCENT_PRIMARY, 0);
            line_has_content = true;
            continue;
        }

        /* TOK_TEXT: word-wrap across lines */
        uint8_t style = (t->bold ? 1 : 0) | (t->mono ? 2 : 0) |
                        (t->heading ? 4 : 0) | (t->quote ? 8 : 0);
        const baked_font_t *f = ns_font_for(style);
        int lh = ns_line_h(t->heading, style);
        if (lh > cur_lh) cur_lh = lh;

        color_t col = TH_TEXT_PRIMARY;
        if (t->link_idx >= 0) col = TH_ACCENT_PRIMARY;
        else if (t->heading == 1) col = RGB(0xE8, 0xF0, 0xFF);
        else if (t->heading >= 2) col = RGB(0xA8, 0xC8, 0xFF);
        else if (t->quote) col = TH_TEXT_SECONDARY;
        else if (t->mono) col = RGB(0x9C, 0xE5, 0xB8);

        int base_x = t->quote ? (NS_PAD_X + 14) : NS_PAD_X;
        if (cur_x < base_x) cur_x = base_x;

        const char *txt = p->text_buf + t->text_off;
        uint16_t rem = t->text_len;
        uint32_t off = t->text_off;

        while (rem > 0) {
            /* Trim leading spaces at start of a fresh line */
            if (!line_has_content && !t->pre) {
                while (rem > 0 && *txt == ' ') {
                    txt++;
                    off++;
                    rem--;
                }
                if (rem == 0) break;
            }

            /* Find how many characters fit in (max_x - cur_x) */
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
                uint16_t next = fit + 1;
                int w = ns_measure_n(f, txt, next);
                if (w > avail && fit > 0) break;
                fit = next;
                if (txt[fit - 1] == ' ') last_space_fit = fit;
            }
            if (fit < rem && last_space_fit > 0 && !t->pre) {
                fit = last_space_fit;
            }

            int rw = ns_measure_n(f, txt, fit);
            if (t->pre || t->mono) {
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

    p->text_buf = (char *)kmalloc(NS_TEXT_CAP);
    p->toks = (ns_tok_t *)kmalloc(sizeof(ns_tok_t) * NS_MAX_TOKS);
    p->runs = (ns_run_t *)kmalloc(sizeof(ns_run_t) * NS_MAX_RUNS);
    if (!p->text_buf || !p->toks || !p->runs) {
        ns_page_free(p);
        return NULL;
    }
    p->text_buf[0] = '\0';

    ns_parse_html(p, html, len);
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
    if (p->raw_html) kfree(p->raw_html);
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
        if (r->kind == RUN_CODE_BG) {
            rect_t bg = { rx, ry, r->w, r->h };
            surface_rounded_fill(s, &bg, 3, r->bg);
            continue;
        }
        if (r->text_len == 0 && (r->style & 1)) {
            /* List bullet */
            rect_t dot = { rx, ry + 6, 4, 4 };
            surface_rounded_fill(s, &dot, 2, r->color);
            continue;
        }

        const baked_font_t *f = ns_font_for(r->style);
        size_t n = r->text_len < sizeof(tmp) - 1 ? r->text_len : sizeof(tmp) - 1;
        memcpy(tmp, p->text_buf + r->text_off, n);
        tmp[n] = '\0';

        /* Find-in-page highlight */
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
            rect_t ul = { rx, ry + 15, r->w, 1 };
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
