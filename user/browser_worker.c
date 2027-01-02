/* user/browser_worker.c
 * MyOS Ring 3 Browser Engine Worker (browser_worker.elf).
 * Links: QuickJS (quickjs_myos.a) + stb_image (stb_image_myos.o) + browser_shim.
 * Never linked into build/kernel.bin — loaded as a standalone Ring 3 ELF from
 * /initrd/browser_worker.elf (or /esp/browser_worker.elf).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <fcntl.h>
#include "quickjs.h"

extern long browser_os_control(long cmd, long a1, long a2, long a3);
extern unsigned char *stbi_load_from_memory(const unsigned char *buffer, int len,
                                            int *x, int *y, int *channels_in_file,
                                            int desired_channels);
extern void stbi_image_free(void *retval_from_stbi_load);

#define OS_CMD_NET_HTTP_GET 66

/* ---- Minimal in-memory DOM --------------------------------------------- */
#define DOM_MAX_NODES 64
#define DOM_MAX_LS    16
#define DOM_MAX_TIMERS 16

typedef struct dom_node {
    char id[48];
    char tag[24];
    char text[256];
    JSValue js_obj;
    JSValue on_click;
    JSValue on_input;
    JSValue on_submit;
    bool used;
} dom_node_t;

typedef struct {
    char key[48];
    char val[160];
    bool used;
} ls_entry_t;

typedef struct {
    JSValue fn;
    int delay_ms;
    bool used;
} timer_entry_t;

static dom_node_t g_nodes[DOM_MAX_NODES];
static ls_entry_t g_ls[DOM_MAX_LS];
static timer_entry_t g_timers[DOM_MAX_TIMERS];
static int g_console_logs = 0;
static int g_console_errs = 0;
static int g_ipc_fd = -1;

static void ipc_write_line(const char *prefix, const char *msg) {
    if (g_ipc_fd < 0 || !msg) return;
    char line[320];
    int n = snprintf(line, sizeof(line), "%s %s\n", prefix, msg);
    if (n > 0) write(g_ipc_fd, line, (size_t)n);
}

/* Tiny valid 2x2 24-bit BMP (70 bytes) to verify stb_image in Ring 3 */
static const unsigned char g_tiny_bmp[70] = {
    'B','M', 70,0,0,0, 0,0,0,0, 54,0,0,0,
    40,0,0,0, 2,0,0,0, 2,0,0,0, 1,0, 24,0, 0,0,0,0, 16,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0,
    0xFF,0x00,0x00, 0x00,0xFF,0x00, 0x00,0x00,
    0x00,0x00,0xFF, 0xFF,0xFF,0xFF, 0x00,0x00
};

static dom_node_t *dom_find_by_id(const char *id) {
    if (!id || !id[0]) return NULL;
    for (int i = 0; i < DOM_MAX_NODES; i++) {
        if (g_nodes[i].used && strcmp(g_nodes[i].id, id) == 0)
            return &g_nodes[i];
    }
    return NULL;
}

static dom_node_t *dom_alloc_node(JSContext *ctx, const char *tag, const char *id) {
    for (int i = 0; i < DOM_MAX_NODES; i++) {
        if (!g_nodes[i].used) {
            dom_node_t *n = &g_nodes[i];
            memset(n, 0, sizeof(*n));
            n->used = true;
            strncpy(n->tag, tag ? tag : "DIV", sizeof(n->tag) - 1);
            if (id) strncpy(n->id, id, sizeof(n->id) - 1);
            n->on_click  = JS_UNDEFINED;
            n->on_input  = JS_UNDEFINED;
            n->on_submit = JS_UNDEFINED;
            n->js_obj = JS_UNDEFINED;
            (void)ctx;
            return n;
        }
    }
    return NULL;
}

static JSValue js_el_get_text(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    JSValue idv = JS_GetPropertyStr(ctx, this_val, "id");
    const char *id = JS_ToCString(ctx, idv);
    dom_node_t *n = dom_find_by_id(id);
    if (id) JS_FreeCString(ctx, id);
    JS_FreeValue(ctx, idv);
    return JS_NewString(ctx, n ? n->text : "");
}

static JSValue js_el_set_text(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    if (argc < 1) return JS_UNDEFINED;
    JSValue idv = JS_GetPropertyStr(ctx, this_val, "id");
    const char *id = JS_ToCString(ctx, idv);
    const char *txt = JS_ToCString(ctx, argv[0]);
    dom_node_t *n = dom_find_by_id(id);
    if (n && txt) {
        strncpy(n->text, txt, sizeof(n->text) - 1);
        n->text[sizeof(n->text) - 1] = '\0';
        printf("[QJS] [DOM] #%s textContent=\"%s\"\n", n->id, n->text);
        if (g_ipc_fd >= 0) {
            char dline[320];
            int dn = snprintf(dline, sizeof(dline), "DOM #%s %s\n", n->id, n->text);
            if (dn > 0) write(g_ipc_fd, dline, (size_t)dn);
        }
    }
    if (txt) JS_FreeCString(ctx, txt);
    if (id) JS_FreeCString(ctx, id);
    JS_FreeValue(ctx, idv);
    return JS_UNDEFINED;
}

static JSValue js_el_append_child(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    return (argc >= 1) ? JS_DupValue(ctx, argv[0]) : JS_UNDEFINED;
}

static JSValue js_el_add_event_listener(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    if (argc < 2 || !JS_IsFunction(ctx, argv[1])) return JS_UNDEFINED;
    JSValue idv = JS_GetPropertyStr(ctx, this_val, "id");
    const char *id = JS_ToCString(ctx, idv);
    const char *ev = JS_ToCString(ctx, argv[0]);
    dom_node_t *n = dom_find_by_id(id);
    if (n && ev) {
        if (strcmp(ev, "click") == 0) {
            if (!JS_IsUndefined(n->on_click)) JS_FreeValue(ctx, n->on_click);
            n->on_click = JS_DupValue(ctx, argv[1]);
        } else if (strcmp(ev, "input") == 0) {
            if (!JS_IsUndefined(n->on_input)) JS_FreeValue(ctx, n->on_input);
            n->on_input = JS_DupValue(ctx, argv[1]);
        } else if (strcmp(ev, "submit") == 0) {
            if (!JS_IsUndefined(n->on_submit)) JS_FreeValue(ctx, n->on_submit);
            n->on_submit = JS_DupValue(ctx, argv[1]);
        }
    }
    if (ev) JS_FreeCString(ctx, ev);
    if (id) JS_FreeCString(ctx, id);
    JS_FreeValue(ctx, idv);
    return JS_UNDEFINED;
}

static JSValue make_js_element(JSContext *ctx, dom_node_t *n) {
    if (!n) return JS_NULL;
    if (!JS_IsUndefined(n->js_obj)) return JS_DupValue(ctx, n->js_obj);

    JSValue obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, obj, "id", JS_NewString(ctx, n->id));
    JS_SetPropertyStr(ctx, obj, "tagName", JS_NewString(ctx, n->tag));
    JS_SetPropertyStr(ctx, obj, "style", JS_NewObject(ctx));
    JS_SetPropertyStr(ctx, obj, "appendChild", JS_NewCFunction(ctx, js_el_append_child, "appendChild", 1));
    JS_SetPropertyStr(ctx, obj, "addEventListener", JS_NewCFunction(ctx, js_el_add_event_listener, "addEventListener", 2));

    JSAtom a_tc = JS_NewAtom(ctx, "textContent");
    JS_DefinePropertyGetSet(ctx, obj, a_tc,
                            JS_NewCFunction(ctx, js_el_get_text, "get_textContent", 0),
                            JS_NewCFunction(ctx, js_el_set_text, "set_textContent", 1),
                            JS_PROP_CONFIGURABLE);
    JS_FreeAtom(ctx, a_tc);

    JSAtom a_ih = JS_NewAtom(ctx, "innerHTML");
    JS_DefinePropertyGetSet(ctx, obj, a_ih,
                            JS_NewCFunction(ctx, js_el_get_text, "get_innerHTML", 0),
                            JS_NewCFunction(ctx, js_el_set_text, "set_innerHTML", 1),
                            JS_PROP_CONFIGURABLE);
    JS_FreeAtom(ctx, a_ih);

    n->js_obj = JS_DupValue(ctx, obj);
    return obj;
}

static JSValue js_doc_get_by_id(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1) return JS_NULL;
    const char *id = JS_ToCString(ctx, argv[0]);
    dom_node_t *n = dom_find_by_id(id);
    if (id) JS_FreeCString(ctx, id);
    return n ? make_js_element(ctx, n) : JS_NULL;
}

static JSValue js_doc_query_selector(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1) return JS_NULL;
    const char *sel = JS_ToCString(ctx, argv[0]);
    dom_node_t *n = NULL;
    if (sel) {
        if (sel[0] == '#') n = dom_find_by_id(sel + 1);
        else {
            for (int i = 0; i < DOM_MAX_NODES; i++) {
                if (g_nodes[i].used && strcasecmp(g_nodes[i].tag, sel) == 0) {
                    n = &g_nodes[i];
                    break;
                }
            }
        }
        JS_FreeCString(ctx, sel);
    }
    return n ? make_js_element(ctx, n) : JS_NULL;
}

static JSValue js_doc_create_element(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    const char *tag = (argc >= 1) ? JS_ToCString(ctx, argv[0]) : "DIV";
    static int anon_id = 0;
    char idbuf[24];
    snprintf(idbuf, sizeof(idbuf), "_dyn%d", ++anon_id);
    dom_node_t *n = dom_alloc_node(ctx, tag ? tag : "DIV", idbuf);
    if (argc >= 1 && tag) JS_FreeCString(ctx, tag);
    return n ? make_js_element(ctx, n) : JS_NULL;
}

static JSValue js_console_log(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    g_console_logs++;
    char buf[256];
    int pos = 0;
    printf("[QJS] [CONSOLE]");
    for (int i = 0; i < argc; i++) {
        const char *s = JS_ToCString(ctx, argv[i]);
        if (s) {
            printf(" %s", s);
            if (pos + 1 < (int)sizeof(buf)) {
                int k = snprintf(buf + pos, sizeof(buf) - (size_t)pos, "%s%s", pos ? " " : "", s);
                if (k > 0) pos += k;
            }
            JS_FreeCString(ctx, s);
        }
    }
    printf("\n");
    buf[(pos < (int)sizeof(buf)) ? pos : ((int)sizeof(buf) - 1)] = '\0';
    ipc_write_line("LOG", buf);
    return JS_UNDEFINED;
}

static JSValue js_console_error(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    g_console_errs++;
    char buf[256];
    int pos = 0;
    printf("[QJS] [ERROR]");
    for (int i = 0; i < argc; i++) {
        const char *s = JS_ToCString(ctx, argv[i]);
        if (s) {
            printf(" %s", s);
            if (pos + 1 < (int)sizeof(buf)) {
                int k = snprintf(buf + pos, sizeof(buf) - (size_t)pos, "%s%s", pos ? " " : "", s);
                if (k > 0) pos += k;
            }
            JS_FreeCString(ctx, s);
        }
    }
    printf("\n");
    buf[(pos < (int)sizeof(buf)) ? pos : ((int)sizeof(buf) - 1)] = '\0';
    ipc_write_line("ERR", buf);
    return JS_UNDEFINED;
}

static JSValue js_alert(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    const char *s = (argc >= 1) ? JS_ToCString(ctx, argv[0]) : "";
    printf("[QJS] [ALERT] %s\n", s ? s : "");
    if (argc >= 1 && s) JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static JSValue js_set_timeout(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !JS_IsFunction(ctx, argv[0])) return JS_NewInt32(ctx, 0);
    int delay = 0;
    if (argc >= 2) JS_ToInt32(ctx, &delay, argv[1]);
    for (int i = 0; i < DOM_MAX_TIMERS; i++) {
        if (!g_timers[i].used) {
            g_timers[i].used = true;
            g_timers[i].delay_ms = delay;
            g_timers[i].fn = JS_DupValue(ctx, argv[0]);
            return JS_NewInt32(ctx, i + 1);
        }
    }
    return JS_NewInt32(ctx, 0);
}

static JSValue js_fetch(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1) return JS_NULL;
    const char *url = JS_ToCString(ctx, argv[0]);
    if (!url) return JS_NULL;
    char *buf = (char *)malloc(8192);
    if (!buf) { JS_FreeCString(ctx, url); return JS_NULL; }
    buf[0] = '\0';
    long n = browser_os_control(OS_CMD_NET_HTTP_GET, (long)url, (long)buf, 8191);
    JS_FreeCString(ctx, url);
    if (n < 0) { free(buf); return JS_NewString(ctx, ""); }
    buf[n] = '\0';
    JSValue res = JS_NewString(ctx, buf);
    free(buf);
    return res;
}

static void ls_save(void) {
    int fd = open("/nova/browser_storage", O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return;
    char line[224];
    for (int i = 0; i < DOM_MAX_LS; i++) {
        if (g_ls[i].used) {
            int n = snprintf(line, sizeof(line), "%s=%s\n", g_ls[i].key, g_ls[i].val);
            if (n > 0) write(fd, line, (size_t)n);
        }
    }
    close(fd);
}

static JSValue js_ls_get(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1) return JS_NULL;
    const char *k = JS_ToCString(ctx, argv[0]);
    JSValue ret = JS_NULL;
    if (k) {
        for (int i = 0; i < DOM_MAX_LS; i++) {
            if (g_ls[i].used && strcmp(g_ls[i].key, k) == 0) {
                ret = JS_NewString(ctx, g_ls[i].val);
                break;
            }
        }
        JS_FreeCString(ctx, k);
    }
    return ret;
}

static JSValue js_ls_set(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 2) return JS_UNDEFINED;
    const char *k = JS_ToCString(ctx, argv[0]);
    const char *v = JS_ToCString(ctx, argv[1]);
    if (k && v) {
        int slot = -1;
        for (int i = 0; i < DOM_MAX_LS; i++) {
            if (g_ls[i].used && strcmp(g_ls[i].key, k) == 0) { slot = i; break; }
            if (!g_ls[i].used && slot < 0) slot = i;
        }
        if (slot >= 0) {
            g_ls[slot].used = true;
            strncpy(g_ls[slot].key, k, sizeof(g_ls[slot].key) - 1);
            strncpy(g_ls[slot].val, v, sizeof(g_ls[slot].val) - 1);
            ls_save();
        }
    }
    if (k) JS_FreeCString(ctx, k);
    if (v) JS_FreeCString(ctx, v);
    return JS_UNDEFINED;
}

static void init_dom_globals(JSContext *ctx, const char *url) {
    JSValue global = JS_GetGlobalObject(ctx);

    /* document */
    JSValue doc = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, doc, "getElementById", JS_NewCFunction(ctx, js_doc_get_by_id, "getElementById", 1));
    JS_SetPropertyStr(ctx, doc, "querySelector", JS_NewCFunction(ctx, js_doc_query_selector, "querySelector", 1));
    JS_SetPropertyStr(ctx, doc, "createElement", JS_NewCFunction(ctx, js_doc_create_element, "createElement", 1));
    JS_SetPropertyStr(ctx, global, "document", doc);

    /* console */
    JSValue con = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, con, "log", JS_NewCFunction(ctx, js_console_log, "log", 1));
    JS_SetPropertyStr(ctx, con, "error", JS_NewCFunction(ctx, js_console_error, "error", 1));
    JS_SetPropertyStr(ctx, con, "warn", JS_NewCFunction(ctx, js_console_log, "warn", 1));
    JS_SetPropertyStr(ctx, global, "console", con);

    /* localStorage */
    JSValue ls = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, ls, "getItem", JS_NewCFunction(ctx, js_ls_get, "getItem", 1));
    JS_SetPropertyStr(ctx, ls, "setItem", JS_NewCFunction(ctx, js_ls_set, "setItem", 2));
    JS_SetPropertyStr(ctx, global, "localStorage", ls);

    /* window + location */
    JSValue loc = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, loc, "href", JS_NewString(ctx, url ? url : "file:///var/www/js_test.html"));
    JS_SetPropertyStr(ctx, loc, "protocol", JS_NewString(ctx, "http:"));
    JS_SetPropertyStr(ctx, loc, "host", JS_NewString(ctx, "127.0.0.1:8080"));
    JS_SetPropertyStr(ctx, global, "location", JS_DupValue(ctx, loc));
    JS_SetPropertyStr(ctx, global, "alert", JS_NewCFunction(ctx, js_alert, "alert", 1));
    JS_SetPropertyStr(ctx, global, "setTimeout", JS_NewCFunction(ctx, js_set_timeout, "setTimeout", 2));
    JS_SetPropertyStr(ctx, global, "fetch", JS_NewCFunction(ctx, js_fetch, "fetch", 1));
    JS_SetPropertyStr(ctx, global, "window", JS_DupValue(ctx, global));
    JS_FreeValue(ctx, loc);

    JS_FreeValue(ctx, global);
}

static int eval_script_caught(JSContext *ctx, const char *code, size_t len, const char *name) {
    char *copy = (char *)malloc(len + 1);
    if (!copy) return 1;
    memcpy(copy, code, len);
    copy[len] = '\0';
    JSValue res = JS_Eval(ctx, copy, len, name, JS_EVAL_TYPE_GLOBAL);
    free(copy);
    int caught = 0;
    if (JS_IsException(res)) {
        JSValue ex = JS_GetException(ctx);
        const char *msg = JS_ToCString(ctx, ex);
        g_console_errs++;
        printf("[QJS] [ERROR] %s\n", msg ? msg : "(unknown exception)");
        ipc_write_line("ERR", msg ? msg : "(unknown exception)");
        if (msg) JS_FreeCString(ctx, msg);
        JS_FreeValue(ctx, ex);
        caught = 1;
    }
    JS_FreeValue(ctx, res);
    return caught;
}

static void run_timers(JSContext *ctx) {
    for (int i = 0; i < DOM_MAX_TIMERS; i++) {
        if (g_timers[i].used) {
            JSValue r = JS_Call(ctx, g_timers[i].fn, JS_UNDEFINED, 0, NULL);
            if (JS_IsException(r)) {
                JSValue ex = JS_GetException(ctx);
                const char *msg = JS_ToCString(ctx, ex);
                g_console_errs++;
                printf("[QJS] [ERROR] timer: %s\n", msg ? msg : "error");
                if (msg) JS_FreeCString(ctx, msg);
                JS_FreeValue(ctx, ex);
            }
            JS_FreeValue(ctx, r);
            JS_FreeValue(ctx, g_timers[i].fn);
            g_timers[i].used = false;
        }
    }
}

/* Scan HTML for elements with id="..." and register them into DOM */
static void parse_dom_ids(JSContext *ctx, const char *html) {
    const char *p = html;
    while ((p = strstr(p, "id=\"")) != NULL) {
        p += 4;
        char id[48];
        int n = 0;
        while (*p && *p != '"' && n < (int)sizeof(id) - 1) id[n++] = *p++;
        id[n] = '\0';
        if (n > 0 && !dom_find_by_id(id)) {
            dom_alloc_node(ctx, "DIV", id);
        }
    }
}

int main(int argc, char **argv) {
    const char *path = (argc >= 2 && argv[1] && argv[1][0]) ? argv[1] : "/tmp/br_page.html";
    g_ipc_fd = open("/tmp/br_out.txt", O_WRONLY | O_CREAT | O_TRUNC);
    printf("[QJS] [INIT] QuickJS Ring 3 worker started (pid=%d, target=%s)\n", (int)getpid(), path);

    /* Verify stb_image BMP/PNG/JPEG decoding in Ring 3 & share RGBA buffer via /tmp/br_img.rgba */
    int iw = 0, ih = 0, ich = 0;
    unsigned char *px = stbi_load_from_memory(g_tiny_bmp, (int)sizeof(g_tiny_bmp), &iw, &ih, &ich, 4);
    if (px) {
        printf("[STB] Ring 3 decoded BMP %dx%d ch=%d px0=0x%02x%02x%02x\n",
               iw, ih, ich, px[0], px[1], px[2]);
        int ifd = open("/tmp/br_img.rgba", O_WRONLY | O_CREAT | O_TRUNC);
        if (ifd >= 0) {
            write(ifd, px, (size_t)(iw * ih * 4));
            close(ifd);
        }
        if (g_ipc_fd >= 0) {
            char iline[96];
            int in = snprintf(iline, sizeof(iline), "IMG %d %d /tmp/br_img.rgba\n", iw, ih);
            if (in > 0) write(g_ipc_fd, iline, (size_t)in);
        }
        stbi_image_free(px);
    } else {
        printf("[STB] decode failed\n");
    }

    JSRuntime *rt = JS_NewRuntime();
    if (!rt) { printf("[QJS] [ERROR] JS_NewRuntime failed\n"); return 1; }
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) { printf("[QJS] [ERROR] JS_NewContext failed\n"); JS_FreeRuntime(rt); return 1; }

    init_dom_globals(ctx, path);

    /* Read target HTML if present, otherwise use built-in smoke-test HTML */
    static const char builtin_html[] =
        "<html><body><div id=\"out\">pending</div>"
        "<script>var x = 2 + 40; console.log('calc=' + x);"
        "var el = document.getElementById('out');"
        "if (el) el.textContent = 'JS OK: ' + x;"
        "localStorage.setItem('myos_js', 'ok');"
        "setTimeout(function(){ console.log('timer=ok ls=' + localStorage.getItem('myos_js')); }, 1);"
        "</script>"
        "<script>throw new Error('boom');</script>"
        "</body></html>";

    char *html = (char *)malloc(16384);
    const char *src = builtin_html;
    if (html) {
        int fd = open(path, O_RDONLY);
        if (fd < 0) fd = open("/var/www/js_test.html", O_RDONLY);
        if (fd >= 0) {
            int n = read(fd, html, 16383);
            close(fd);
            if (n > 0) {
                html[n] = '\0';
                src = html;
                printf("[QJS] [LOAD] loaded %d bytes from %s\n", n, path);
            }
        }
    }

    parse_dom_ids(ctx, src);

    int scripts = 0, errors_caught = 0;
    const char *p = src;
    while ((p = strstr(p, "<script")) != NULL) {
        const char *gt = strchr(p, '>');
        if (!gt) break;
        gt++;
        const char *end = strstr(gt, "</script>");
        if (!end) break;
        scripts++;
        errors_caught += eval_script_caught(ctx, gt, (size_t)(end - gt), "inline.js");
        p = end + 9;
    }

    run_timers(ctx);

    dom_node_t *out = dom_find_by_id("out");
    int js_ok = (out && strcmp(out->text, "JS OK: 42") == 0) ? 1 : 0;
    printf("[QJS] [DONE] scripts=%d logs=%d errors_caught=%d js_ok=%d\n",
           scripts, g_console_logs, errors_caught, js_ok);
    if (g_ipc_fd >= 0) {
        char dline[96];
        int dn = snprintf(dline, sizeof(dline), "DONE scripts=%d logs=%d errs=%d js_ok=%d\n",
                          scripts, g_console_logs, errors_caught, js_ok);
        if (dn > 0) write(g_ipc_fd, dline, (size_t)dn);
        close(g_ipc_fd);
        g_ipc_fd = -1;
    }

    if (html) free(html);
    for (int i = 0; i < DOM_MAX_NODES; i++) {
        if (g_nodes[i].used) {
            if (!JS_IsUndefined(g_nodes[i].js_obj)) JS_FreeValue(ctx, g_nodes[i].js_obj);
            if (!JS_IsUndefined(g_nodes[i].on_click)) JS_FreeValue(ctx, g_nodes[i].on_click);
            if (!JS_IsUndefined(g_nodes[i].on_input)) JS_FreeValue(ctx, g_nodes[i].on_input);
            if (!JS_IsUndefined(g_nodes[i].on_submit)) JS_FreeValue(ctx, g_nodes[i].on_submit);
        }
    }
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return (js_ok && errors_caught > 0) ? 0 : 1;
}
