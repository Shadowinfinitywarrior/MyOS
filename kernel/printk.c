#include "printk.h"
#include "../include/types.h"
#include "../include/spinlock.h"
#include "../lib/string.h"
#include "../lib/printf.h"
#include "../drivers/serial.h"
#include <stdarg.h>

#define PRINTK_BUF_SIZE 65536

/* Log severity levels */
#define LOG_EMERG   0   /* System is unusable */
#define LOG_ALERT   1   /* Action must be taken immediately */
#define LOG_CRIT    2   /* Critical conditions */
#define LOG_ERR     3   /* Error conditions */
#define LOG_WARNING 4   /* Warning conditions */
#define LOG_NOTICE  5   /* Normal but significant condition */
#define LOG_INFO    6   /* Informational */
#define LOG_DEBUG   7   /* Debug-level messages */

static char printk_buf[PRINTK_BUF_SIZE];
static uint32_t printk_head = 0;
static uint32_t printk_len = 0;
static spinlock_t printk_lock = SPINLOCK_INIT;
static int console_loglevel = LOG_INFO;  /* Default: show INFO and above on console */

/* Minimal vsnprintf implementation */
static int vsnprintf(char *buf, size_t size, const char *fmt, va_list args) {
    if (!buf || size == 0) return 0;
    char *p = buf;
    char *end = buf + size - 1;
    while (*fmt && p < end) {
        if (*fmt == '%') {
            fmt++;
            int zero_pad = 0, width = 0;
            if (*fmt == '0') { zero_pad = 1; fmt++; }
            while (*fmt >= '0' && *fmt <= '9') {
                width = width * 10 + (*fmt - '0');
                fmt++;
            }
            int is_long = 0;
            while (*fmt == 'l' || *fmt == 'z' || *fmt == 't') { is_long = 1; fmt++; }
            char spec = *fmt;
            if (spec == '\0') { if (p < end) *p++ = '%'; break; }
            switch (spec) {
                case 's': {
                    char *s = va_arg(args, char *);
                    if (!s) s = "(null)";
                    while (*s && p < end) *p++ = *s++;
                    break;
                }
                case 'd':
                case 'i': {
                    long long v = is_long ? va_arg(args, long long) : va_arg(args, int);
                    if (v < 0) {
                        if (p < end) *p++ = '-';
                        v = -v;
                    }
                    char nbuf[32];
                    int ni = 0;
                    if (v == 0) nbuf[ni++] = '0';
                    while (v > 0 && ni < 31) {
                        nbuf[ni++] = '0' + (v % 10);
                        v /= 10;
                    }
                    while (zero_pad && ni < 31 && ni < width) nbuf[ni++] = '0';
                    while (ni > 0 && p < end) *p++ = nbuf[--ni];
                    break;
                }
                case 'u': {
                    unsigned long long v = is_long ? va_arg(args, unsigned long long) : va_arg(args, unsigned int);
                    char nbuf[32];
                    int ni = 0;
                    if (v == 0) nbuf[ni++] = '0';
                    while (v > 0 && ni < 31) {
                        nbuf[ni++] = '0' + (v % 10);
                        v /= 10;
                    }
                    while (zero_pad && ni < 31 && ni < width) nbuf[ni++] = '0';
                    while (ni > 0 && p < end) *p++ = nbuf[--ni];
                    break;
                }
                case 'x':
                case 'X': {
                    unsigned long long v = is_long ? va_arg(args, unsigned long long) : va_arg(args, unsigned int);
                    char nbuf[32];
                    int ni = 0;
                    if (v == 0) nbuf[ni++] = '0';
                    while (v > 0 && ni < 31) {
                        int d = v % 16;
                        nbuf[ni++] = (d < 10) ? '0' + d : (spec == 'X' ? 'A' + d - 10 : 'a' + d - 10);
                        v /= 16;
                    }
                    while (zero_pad && ni < 31 && ni < width) nbuf[ni++] = '0';
                    while (ni > 0 && p < end) *p++ = nbuf[--ni];
                    break;
                }
                case 'p': {
                    void *pv = va_arg(args, void *);
                    if (p + 3 < end) {
                        *p++ = '0'; *p++ = 'x';
                        uintptr_t v = (uintptr_t)pv;
                        char nbuf[16];
                        int ni = 0;
                        if (v == 0) nbuf[ni++] = '0';
                        while (v > 0 && ni < 15) {
                            int d = v % 16;
                            nbuf[ni++] = (d < 10) ? '0' + d : 'a' + d - 10;
                            v /= 16;
                        }
                        while (ni > 0 && p < end) *p++ = nbuf[--ni];
                    }
                    break;
                }
                case 'c': if (p < end) *p++ = va_arg(args, int); else (void)va_arg(args, int); break;
                case '%': if (p < end) *p++ = '%'; break;
                default: if (p + 1 < end) { *p++ = '%'; *p++ = *fmt; } break;
            }
        } else {
            if (p < end) *p++ = *fmt;
        }
        fmt++;
    }
    *p = '\0';
    return (int)(p - buf);
}

void printk_init(void) {
    spinlock_init(&printk_lock);
    printk_head = 0;
    printk_len = 0;
    memset(printk_buf, 0, PRINTK_BUF_SIZE);
}

static inline void printk_buf_write(const char *str, uint32_t len) {
    uint32_t i;
    for (i = 0; i < len; i++) {
        uint32_t pos = (printk_head + printk_len) % PRINTK_BUF_SIZE;
        printk_buf[pos] = str[i];
        if (printk_len < PRINTK_BUF_SIZE) {
            printk_len++;
        } else {
            printk_head = (printk_head + 1) % PRINTK_BUF_SIZE;
        }
    }
}

/* Internal: write formatted string to ring buffer */
int vprintk_emit(int level, const char *fmt, va_list args) {
    char buf[512];
    int n = vsnprintf(buf, sizeof(buf), fmt, args);
    if (n <= 0) return 0;

    /* Add level prefix if needed */
    static const char *level_names[] = {
        "[EMERG]   ", "[ALERT]   ", "[CRIT]    ", "[ERR]     ",
        "[WARN]    ", "[NOTICE]  ", "[INFO]    ", "[DEBUG]   "
    };
    const char *lvl = (level >= 0 && level <= 7) ? level_names[level] : "";

    uint64_t flags = spin_lock_irqsave(&printk_lock);
    printk_buf_write(lvl, strlen(lvl));
    printk_buf_write(buf, n);
    spin_unlock_irqrestore(&printk_lock, flags);

    /* Also output to console if level is visible */
    if (level <= console_loglevel) {
        const char *p = lvl;
        while (*p) serial_write(*p++);
        p = buf;
        while (*p) serial_write(*p++);
        /* TODO: Also send to framebuffer console when available */
    }
    return n;
}

int printk(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int n = vprintk_emit(LOG_INFO, fmt, args);
    va_end(args);
    return n;
}

int printk_level(int level, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int n = vprintk_emit(level, fmt, args);
    va_end(args);
    return n;
}

#define printk_emerg(fmt, ...)    printk_level(LOG_EMERG, fmt, ##__VA_ARGS__)
#define printk_alert(fmt, ...)    printk_level(LOG_ALERT, fmt, ##__VA_ARGS__)
#define printk_crit(fmt, ...)     printk_level(LOG_CRIT, fmt, ##__VA_ARGS__)
#define printk_err(fmt, ...)      printk_level(LOG_ERR, fmt, ##__VA_ARGS__)
#define printk_warn(fmt, ...)     printk_level(LOG_WARNING, fmt, ##__VA_ARGS__)
#define printk_notice(fmt, ...)   printk_level(LOG_NOTICE, fmt, ##__VA_ARGS__)
#define printk_info(fmt, ...)     printk_level(LOG_INFO, fmt, ##__VA_ARGS__)
#define printk_debug(fmt, ...)    printk_level(LOG_DEBUG, fmt, ##__VA_ARGS__)

/* Read log into user buffer */
int printk_read(char *buf, size_t size, size_t *offset) {
    if (!buf || size == 0) return 0;

    uint64_t flags = spin_lock_irqsave(&printk_lock);
    size_t available = printk_len;
    if (*offset >= available) {
        spin_unlock_irqrestore(&printk_lock, flags);
        return 0;
    }

    size_t to_copy = available - *offset;
    if (to_copy > size) to_copy = size;

    size_t start = (printk_head + *offset) % PRINTK_BUF_SIZE;
    if (start + to_copy <= PRINTK_BUF_SIZE) {
        memcpy(buf, printk_buf + start, to_copy);
    } else {
        size_t first = PRINTK_BUF_SIZE - start;
        memcpy(buf, printk_buf + start, first);
        memcpy(buf + first, printk_buf, to_copy - first);
    }
    *offset += to_copy;
    spin_unlock_irqrestore(&printk_lock, flags);
    return (int)to_copy;
}

/* Get total log size */
size_t printk_size(void) {
    uint64_t flags = spin_lock_irqsave(&printk_lock);
    size_t sz = printk_len;
    spin_unlock_irqrestore(&printk_lock, flags);
    return sz;
}

/* Set console loglevel (messages <= level go to console) */
void printk_set_loglevel(int level) {
    if (level >= LOG_EMERG && level <= LOG_DEBUG) {
        console_loglevel = level;
    }
}

int printk_get_loglevel(void) {
    return console_loglevel;
}

/* Dump entire log to serial (for crash dumps) */
void printk_dump_serial(void) {
    uint64_t flags = spin_lock_irqsave(&printk_lock);
    size_t i;
    for (i = 0; i < printk_len; i++) {
        char c = printk_buf[(printk_head + i) % PRINTK_BUF_SIZE];
        serial_write(c);
    }
    spin_unlock_irqrestore(&printk_lock, flags);
}

/* Copy up to the last max_lines lines of the ring buffer into out (for on-screen panic dumps). */
size_t printk_tail(char *out, size_t max_bytes, int max_lines) {
    if (!out || max_bytes == 0 || max_lines <= 0) return 0;
    uint64_t flags = spin_lock_irqsave(&printk_lock);
    size_t total = printk_len;
    size_t start = 0;
    int lines = 0;
    for (size_t i = total; i > 0; i--) {
        char c = printk_buf[(printk_head + i - 1) % PRINTK_BUF_SIZE];
        if (c == '\n') {
            lines++;
            if (lines > max_lines) { start = i; break; }
        }
    }
    size_t copy = total - start;
    if (copy >= max_bytes) {
        start = total - (max_bytes - 1);
        copy = max_bytes - 1;
    }
    for (size_t i = 0; i < copy; i++) {
        out[i] = printk_buf[(printk_head + start + i) % PRINTK_BUF_SIZE];
    }
    out[copy] = '\0';
    spin_unlock_irqrestore(&printk_lock, flags);
    return copy;
}