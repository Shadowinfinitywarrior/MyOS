#include "clipboard.h"
#include "../include/system.h"
#include "../lib/string.h"
#include "../kernel/heap.h"
#include "../include/spinlock.h"

/* System clipboard. One item at a time; text or raw bytes. The buffer lives
 * in the kernel heap and the lock makes it safe to touch from any process. */
static char *g_clip_text = NULL;
static size_t g_clip_len = 0;
static bool g_clip_has = false;
static spinlock_t g_clip_lock = SPINLOCK_INIT;

void clipboard_init(void) {
    uint64_t flags = spin_lock_irqsave(&g_clip_lock);
    if (g_clip_text) { kfree(g_clip_text); g_clip_text = NULL; }
    g_clip_len = 0;
    g_clip_has = false;
    spin_unlock_irqrestore(&g_clip_lock, flags);
}

bool clipboard_has(void) {
    uint64_t flags = spin_lock_irqsave(&g_clip_lock);
    bool has = g_clip_has && g_clip_text != NULL;
    spin_unlock_irqrestore(&g_clip_lock, flags);
    return has;
}

bool clipboard_set_text(const char *text) {
    if (!text) {
        clipboard_clear();
        return true;
    }
    return clipboard_set(text, strlen(text));
}

bool clipboard_set(const char *text, size_t len) {
    uint64_t flags = spin_lock_irqsave(&g_clip_lock);

    char *buf = NULL;
    if (text && len > 0) {
        buf = (char *)kmalloc(len + 1);
        if (!buf) {
            spin_unlock_irqrestore(&g_clip_lock, flags);
            return false;
        }
        memcpy(buf, text, len);
        buf[len] = '\0';
    }

    if (g_clip_text) kfree(g_clip_text);
    g_clip_text = buf;
    g_clip_len  = buf ? len : 0;
    g_clip_has  = buf != NULL;
    spin_unlock_irqrestore(&g_clip_lock, flags);
    return true;
}

const char *clipboard_get_text(void) {
    uint64_t flags = spin_lock_irqsave(&g_clip_lock);
    const char *out = (g_clip_has && g_clip_text) ? g_clip_text : NULL;
    spin_unlock_irqrestore(&g_clip_lock, flags);
    return out;
}

bool clipboard_get(char *out, size_t out_size, size_t *len_out) {
    uint64_t flags = spin_lock_irqsave(&g_clip_lock);

    if (!g_clip_has || !g_clip_text) {
        spin_unlock_irqrestore(&g_clip_lock, flags);
        if (out && out_size) out[0] = '\0';
        if (len_out) *len_out = 0;
        return false;
    }

    size_t n = g_clip_len;
    if (out) {
        if (out_size && n >= out_size) n = out_size - 1;
        memcpy(out, g_clip_text, n);
        out[n] = '\0';
    }
    if (len_out) *len_out = g_clip_len;
    spin_unlock_irqrestore(&g_clip_lock, flags);
    return true;
}

void clipboard_clear(void) {
    uint64_t flags = spin_lock_irqsave(&g_clip_lock);
    if (g_clip_text) { kfree(g_clip_text); g_clip_text = NULL; }
    g_clip_len = 0;
    g_clip_has = false;
    spin_unlock_irqrestore(&g_clip_lock, flags);
}

size_t clipboard_len(void) {
    uint64_t flags = spin_lock_irqsave(&g_clip_lock);
    size_t len = g_clip_has ? g_clip_len : 0;
    spin_unlock_irqrestore(&g_clip_lock, flags);
    return len;
}
