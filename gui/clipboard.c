#include "clipboard.h"
#include "../include/system.h"
#include "../lib/string.h"
#include "../kernel/heap.h"

/* System clipboard. One item at a time; text or raw bytes. */
static char *g_clip_text = NULL;
static size_t g_clip_len = 0;
static bool g_clip_has = false;

void clipboard_init(void) {
    g_clip_text = NULL;
    g_clip_len = 0;
    g_clip_has = false;
}

bool clipboard_has(void) {
    return g_clip_has;
}

bool clipboard_set(const char *text, size_t len) {
    if (!text || len == 0) {
        clipboard_clear();
        return true;
    }
    char *buf = (char *)kmalloc(len + 1);
    if (!buf) return false;
    memcpy(buf, text, len);
    buf[len] = '\0';
    if (g_clip_text) kfree(g_clip_text);
    g_clip_text = buf;
    g_clip_len = len;
    g_clip_has = true;
    return true;
}

bool clipboard_get(char *out, size_t out_size, size_t *len_out) {
    if (!g_clip_has || !g_clip_text) {
        if (out_size) out[0] = '\0';
        if (len_out) *len_out = 0;
        return false;
    }
    size_t n = g_clip_len;
    if (out) {
        if (n >= out_size) n = out_size - 1;
        memcpy(out, g_clip_text, n);
        out[n] = '\0';
    }
    if (len_out) *len_out = g_clip_len;
    return true;
}

void clipboard_clear(void) {
    if (g_clip_text) { kfree(g_clip_text); g_clip_text = NULL; }
    g_clip_len = 0;
    g_clip_has = false;
}

size_t clipboard_len(void) {
    return g_clip_has ? g_clip_len : 0;
}
