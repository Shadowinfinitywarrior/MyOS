/* user/browser_shim/browser_shim.c
 * Minimal freestanding POSIX/libc runtime shim for MyOS Ring 3 browser_worker.
 * Strictly user-space (Ring 3) — uses MyOS syscalls only, never linked into kernel.bin.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdbool.h>
#include <limits.h>
#include <errno.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>
#include <fcntl.h>

/* ---- MyOS syscall bridge ------------------------------------------------ */
static inline long myos_syscall(long num, long a1, long a2, long a3,
                                long a4, long a5, long a6) {
    long ret;
    register long r10 __asm__("r10") = a4;
    register long r8  __asm__("r8")  = a5;
    register long r9  __asm__("r9")  = a6;
    __asm__ volatile(
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8), "r"(r9)
        : "rcx", "r11", "memory"
    );
    return ret;
}

#define SYS_EXIT       1
#define SYS_READ       3
#define SYS_WRITE      4
#define SYS_OPEN       5
#define SYS_CLOSE      6
#define SYS_GETPID     9
#define SYS_MMAP       14
#define SYS_MUNMAP     15
#define SYS_UNLINK     20
#define SYS_UPTIME     27
#define SYS_LSEEK      33
#define SYS_OS_CONTROL 65

int errno = 0;

long browser_os_control(long cmd, long a1, long a2, long a3) {
    return myos_syscall(SYS_OS_CONTROL, cmd, a1, a2, a3, 0, 0);
}

/* Required by -fstack-protector-strong / crt0.asm */
uint64_t __stack_chk_guard = 0x595e9fbd94fda766ULL;
void __stack_chk_fail(void) { abort(); }

void exit(int status) {
    myos_syscall(SYS_EXIT, status, 0, 0, 0, 0, 0);
    for (;;) __asm__ volatile("hlt");
}

void abort(void) {
    static const char msg[] = "[SHIM] abort() called\n";
    myos_syscall(SYS_WRITE, 1, (long)msg, (long)(sizeof(msg) - 1), 0, 0, 0);
    exit(134);
}

int read(int fd, void *buf, size_t count) {
    return (int)myos_syscall(SYS_READ, fd, (long)buf, (long)count, 0, 0, 0);
}

int write(int fd, const void *buf, size_t count) {
    return (int)myos_syscall(SYS_WRITE, fd, (long)buf, (long)count, 0, 0, 0);
}

int open(const char *path, int flags, ...) {
    return (int)myos_syscall(SYS_OPEN, (long)path, flags, 0, 0, 0, 0);
}

int close(int fd) {
    return (int)myos_syscall(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
}

pid_t getpid(void) {
    return (pid_t)myos_syscall(SYS_GETPID, 0, 0, 0, 0, 0, 0);
}

int unlink(const char *path) {
    return (int)myos_syscall(SYS_UNLINK, (long)path, 0, 0, 0, 0, 0);
}

/* ---- Size-tracked Ring 3 heap allocator backed by SYS_MMAP -------------- */
typedef struct blk_hdr {
    size_t size;          /* usable payload bytes */
    struct blk_hdr *next; /* free list pointer when free */
    uint32_t magic;
    uint32_t is_free;
} __attribute__((aligned(16))) blk_hdr_t;

#define BLK_MAGIC 0x514A534DU
static blk_hdr_t *g_free_list = NULL;
static uint8_t *g_arena = NULL;
static size_t   g_arena_off = 0;
static size_t   g_arena_cap = 0;

static int arena_grow(size_t need) {
    size_t chunk = 4 * 1024 * 1024;
    if (need > chunk) chunk = (need + 4095) & ~4095UL;
    long p = myos_syscall(SYS_MMAP, 0, (long)chunk, 3 /* RW */, 0x22 /* PRIV|ANON */, -1, 0);
    if (p == -1 || p == 0) return -1;
    g_arena = (uint8_t *)(uintptr_t)p;
    g_arena_off = 0;
    g_arena_cap = chunk;
    return 0;
}

void *malloc(size_t size) {
    if (size == 0) size = 16;
    size = (size + 15) & ~15UL;

    /* Try freelist first-fit */
    blk_hdr_t **pp = &g_free_list;
    while (*pp) {
        blk_hdr_t *b = *pp;
        if (b->size >= size) {
            *pp = b->next;
            b->is_free = 0;
            b->next = NULL;
            return (void *)(b + 1);
        }
        pp = &b->next;
    }

    size_t total = sizeof(blk_hdr_t) + size;
    if (!g_arena || g_arena_off + total > g_arena_cap) {
        if (arena_grow(total) != 0) return NULL;
    }
    blk_hdr_t *b = (blk_hdr_t *)(g_arena + g_arena_off);
    g_arena_off += total;
    b->size = size;
    b->next = NULL;
    b->magic = BLK_MAGIC;
    b->is_free = 0;
    return (void *)(b + 1);
}

void free(void *ptr) {
    if (!ptr) return;
    blk_hdr_t *b = ((blk_hdr_t *)ptr) - 1;
    if (b->magic != BLK_MAGIC || b->is_free) return;
    b->is_free = 1;
    b->next = g_free_list;
    g_free_list = b;
}

size_t malloc_usable_size(void *ptr) {
    if (!ptr) return 0;
    blk_hdr_t *b = ((blk_hdr_t *)ptr) - 1;
    if (b->magic != BLK_MAGIC) return 0;
    return b->size;
}

void *calloc(size_t nmemb, size_t size) {
    if (nmemb && size > SIZE_MAX / nmemb) return NULL;
    size_t total = nmemb * size;
    void *p = malloc(total);
    if (p) memset(p, 0, total);
    return p;
}

void *realloc(void *ptr, size_t size) {
    if (!ptr) return malloc(size);
    if (size == 0) { free(ptr); return NULL; }
    blk_hdr_t *b = ((blk_hdr_t *)ptr) - 1;
    if (b->magic == BLK_MAGIC && b->size >= size) return ptr;
    void *np = malloc(size);
    if (!np) return NULL;
    size_t copy_n = (b->magic == BLK_MAGIC && b->size < size) ? b->size : size;
    memcpy(np, ptr, copy_n);
    free(ptr);
    return np;
}

/* ---- String & memory primitives ---------------------------------------- */
size_t strlen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}
size_t strnlen(const char *s, size_t maxlen) {
    size_t n = 0;
    while (n < maxlen && s[n]) n++;
    return n;
}
int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}
int strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i]) return (int)(unsigned char)a[i] - (int)(unsigned char)b[i];
        if (!a[i]) return 0;
    }
    return 0;
}
int strcasecmp(const char *a, const char *b) {
    while (*a && tolower((unsigned char)*a) == tolower((unsigned char)*b)) { a++; b++; }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}
int strncasecmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        int ca = tolower((unsigned char)a[i]);
        int cb = tolower((unsigned char)b[i]);
        if (ca != cb) return ca - cb;
        if (!ca) return 0;
    }
    return 0;
}
char *strcpy(char *d, const char *s) {
    char *r = d;
    while ((*d++ = *s++) != '\0') {}
    return r;
}
char *strncpy(char *d, const char *s, size_t n) {
    size_t i = 0;
    for (; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = '\0';
    return d;
}
char *strcat(char *d, const char *s) {
    strcpy(d + strlen(d), s);
    return d;
}
char *strncat(char *d, const char *s, size_t n) {
    size_t dl = strlen(d);
    size_t i = 0;
    for (; i < n && s[i]; i++) d[dl + i] = s[i];
    d[dl + i] = '\0';
    return d;
}
char *strchr(const char *s, int c) {
    for (; *s; s++) if (*s == (char)c) return (char *)s;
    return c == 0 ? (char *)s : NULL;
}
char *strrchr(const char *s, int c) {
    const char *last = NULL;
    for (; *s; s++) if (*s == (char)c) last = s;
    return c == 0 ? (char *)s : (char *)last;
}
char *strstr(const char *h, const char *n) {
    if (!*n) return (char *)h;
    size_t nl = strlen(n);
    for (; *h; h++) {
        if (*h == *n && strncmp(h, n, nl) == 0) return (char *)h;
    }
    return NULL;
}
char *strdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}
char *strndup(const char *s, size_t n) {
    size_t l = strnlen(s, n);
    char *p = (char *)malloc(l + 1);
    if (p) { memcpy(p, s, l); p[l] = '\0'; }
    return p;
}
size_t strspn(const char *s, const char *acc) {
    size_t n = 0;
    while (s[n] && strchr(acc, s[n])) n++;
    return n;
}
size_t strcspn(const char *s, const char *rej) {
    size_t n = 0;
    while (s[n] && !strchr(rej, s[n])) n++;
    return n;
}
void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
    return dst;
}
void *memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d < s) {
        for (size_t i = 0; i < n; i++) d[i] = s[i];
    } else if (d > s) {
        for (size_t i = n; i > 0; i--) d[i - 1] = s[i - 1];
    }
    return dst;
}
void *memset(void *s, int c, size_t n) {
    uint8_t *p = (uint8_t *)s;
    for (size_t i = 0; i < n; i++) p[i] = (uint8_t)c;
    return s;
}
int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *x = (const uint8_t *)a, *y = (const uint8_t *)b;
    for (size_t i = 0; i < n; i++) {
        if (x[i] != y[i]) return (int)x[i] - (int)y[i];
    }
    return 0;
}
void *memchr(const void *s, int c, size_t n) {
    const uint8_t *p = (const uint8_t *)s;
    for (size_t i = 0; i < n; i++) if (p[i] == (uint8_t)c) return (void *)(p + i);
    return NULL;
}
void *memrchr(const void *s, int c, size_t n) {
    const uint8_t *p = (const uint8_t *)s;
    for (size_t i = n; i > 0; i--) if (p[i - 1] == (uint8_t)c) return (void *)(p + i - 1);
    return NULL;
}
char *strerror(int e) {
    (void)e;
    return (char *)"error";
}

/* ---- stdio -------------------------------------------------------------- */
static FILE g_stdin  = { 0 };
static FILE g_stdout = { 1 };
static FILE g_stderr = { 2 };
FILE *stdin  = &g_stdin;
FILE *stdout = &g_stdout;
FILE *stderr = &g_stderr;

int putchar(int c) {
    char ch = (char)c;
    write(1, &ch, 1);
    return c;
}
int puts(const char *s) {
    write(1, s, strlen(s));
    putchar('\n');
    return 0;
}
int fputc(int c, FILE *f) {
    char ch = (char)c;
    write(f ? f->fd : 1, &ch, 1);
    return c;
}
int fputs(const char *s, FILE *f) {
    write(f ? f->fd : 1, s, strlen(s));
    return 0;
}
size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *f) {
    size_t total = size * nmemb;
    if (!total) return 0;
    int r = write(f ? f->fd : 1, ptr, total);
    return r > 0 ? (size_t)r / (size ? size : 1) : 0;
}
size_t fread(void *ptr, size_t size, size_t nmemb, FILE *f) {
    size_t total = size * nmemb;
    if (!total) return 0;
    int r = read(f ? f->fd : 0, ptr, total);
    return r > 0 ? (size_t)r / (size ? size : 1) : 0;
}
int fflush(FILE *f) { (void)f; return 0; }
int feof(FILE *f) { (void)f; return 0; }
int ferror(FILE *f) { (void)f; return 0; }
FILE *fopen(const char *path, const char *mode) {
    int flags = O_RDONLY;
    if (mode && strchr(mode, 'w')) flags = O_WRONLY | O_CREAT | O_TRUNC;
    else if (mode && strchr(mode, 'a')) flags = O_WRONLY | O_CREAT | O_APPEND;
    else if (mode && strchr(mode, '+')) flags = O_RDWR;
    int fd = open(path, flags);
    if (fd < 0) return NULL;
    FILE *f = (FILE *)malloc(sizeof(FILE));
    if (!f) { close(fd); return NULL; }
    f->fd = fd;
    return f;
}
int fclose(FILE *f) {
    if (!f || f == stdin || f == stdout || f == stderr) return 0;
    int r = close(f->fd);
    free(f);
    return r;
}
int fseek(FILE *f, long off, int whence) {
    if (!f) return -1;
    long r = myos_syscall(SYS_LSEEK, f->fd, off, whence, 0, 0, 0);
    return r < 0 ? -1 : 0;
}
long ftell(FILE *f) {
    if (!f) return -1;
    return myos_syscall(SYS_LSEEK, f->fd, 0, SEEK_CUR, 0, 0, 0);
}
int remove(const char *p) { return unlink(p); }
int rename(const char *a, const char *b) { (void)a; (void)b; return -1; }

/* ---- Formatter (vsnprintf / snprintf / printf / fprintf) ---------------- */
static void out_ch(char *buf, size_t size, size_t *pos, char c) {
    if (*pos + 1 < size && buf) buf[*pos] = c;
    (*pos)++;
}
static int fmt_uint(char *tmp, unsigned long long v, unsigned base, int upper) {
    static const char lo[] = "0123456789abcdef";
    static const char hi[] = "0123456789ABCDEF";
    const char *dig = upper ? hi : lo;
    int n = 0;
    if (v == 0) { tmp[n++] = '0'; return n; }
    while (v) { tmp[n++] = dig[v % base]; v /= base; }
    return n;
}
int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap) {
    size_t pos = 0;
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { out_ch(buf, size, &pos, *p); continue; }
        p++;
        int left = 0, zero = 0, plus = 0, space = 0;
        while (*p == '-' || *p == '0' || *p == '+' || *p == ' ' || *p == '#') {
            if (*p == '-') left = 1;
            else if (*p == '0') zero = 1;
            else if (*p == '+') plus = 1;
            else if (*p == ' ') space = 1;
            p++;
        }
        int width = 0;
        if (*p == '*') { width = va_arg(ap, int); p++; }
        else while (isdigit((unsigned char)*p)) { width = width * 10 + (*p++ - '0'); }
        int prec = -1;
        if (*p == '.') {
            p++;
            prec = 0;
            if (*p == '*') { prec = va_arg(ap, int); p++; }
            else while (isdigit((unsigned char)*p)) { prec = prec * 10 + (*p++ - '0'); }
        }
        int lmod = 0;
        if (*p == 'l') { lmod = 1; p++; if (*p == 'l') { lmod = 2; p++; } }
        else if (*p == 'z' || *p == 'j' || *p == 't') { lmod = 2; p++; }
        else if (*p == 'h') { p++; if (*p == 'h') p++; }

        char sp = *p;
        if (!sp) break;
        if (sp == '%') { out_ch(buf, size, &pos, '%'); continue; }
        if (sp == 'c') {
            char c = (char)va_arg(ap, int);
            out_ch(buf, size, &pos, c);
        } else if (sp == 's') {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            size_t l = (prec >= 0) ? strnlen(s, (size_t)prec) : strlen(s);
            if (!left) for (int i = (int)l; i < width; i++) out_ch(buf, size, &pos, ' ');
            for (size_t i = 0; i < l; i++) out_ch(buf, size, &pos, s[i]);
            if (left) for (int i = (int)l; i < width; i++) out_ch(buf, size, &pos, ' ');
        } else if (sp == 'd' || sp == 'i' || sp == 'u' || sp == 'x' || sp == 'X' || sp == 'o' || sp == 'p') {
            char tmp[64];
            int neg = 0;
            unsigned long long uv = 0;
            unsigned base = 10;
            int upper = (sp == 'X');
            if (sp == 'p') {
                uv = (unsigned long long)(uintptr_t)va_arg(ap, void *);
                base = 16;
                out_ch(buf, size, &pos, '0');
                out_ch(buf, size, &pos, 'x');
            } else if (sp == 'd' || sp == 'i') {
                long long sv = (lmod == 2) ? va_arg(ap, long long) :
                               (lmod == 1) ? va_arg(ap, long) : va_arg(ap, int);
                if (sv < 0) { neg = 1; uv = (unsigned long long)(-sv); }
                else uv = (unsigned long long)sv;
            } else {
                uv = (lmod == 2) ? va_arg(ap, unsigned long long) :
                     (lmod == 1) ? va_arg(ap, unsigned long) : va_arg(ap, unsigned int);
                if (sp == 'x' || sp == 'X') base = 16;
                else if (sp == 'o') base = 8;
            }
            int n = fmt_uint(tmp, uv, base, upper);
            int total = n + (neg || plus || space ? 1 : 0);
            char pad = (zero && !left) ? '0' : ' ';
            if (!left && pad == ' ') for (int i = total; i < width; i++) out_ch(buf, size, &pos, ' ');
            if (neg) out_ch(buf, size, &pos, '-');
            else if (plus && (sp == 'd' || sp == 'i')) out_ch(buf, size, &pos, '+');
            else if (space && (sp == 'd' || sp == 'i')) out_ch(buf, size, &pos, ' ');
            if (!left && pad == '0') for (int i = total; i < width; i++) out_ch(buf, size, &pos, '0');
            for (int i = n - 1; i >= 0; i--) out_ch(buf, size, &pos, tmp[i]);
            if (left) for (int i = total; i < width; i++) out_ch(buf, size, &pos, ' ');
        } else if (sp == 'f' || sp == 'g' || sp == 'e' || sp == 'G' || sp == 'E' || sp == 'F') {
            double dv = va_arg(ap, double);
            if (isnan(dv)) { const char *s = "nan"; while (*s) out_ch(buf, size, &pos, *s++); }
            else if (isinf(dv)) { if (dv < 0) out_ch(buf, size, &pos, '-'); const char *s = "inf"; while (*s) out_ch(buf, size, &pos, *s++); }
            else {
                if (dv < 0) { out_ch(buf, size, &pos, '-'); dv = -dv; }
                unsigned long long ip = (unsigned long long)dv;
                char tmp[32];
                int n = fmt_uint(tmp, ip, 10, 0);
                for (int i = n - 1; i >= 0; i--) out_ch(buf, size, &pos, tmp[i]);
                double frac = dv - (double)ip;
                int dp = (prec >= 0) ? prec : 6;
                if (dp > 12) dp = 12;
                if (dp > 0 && frac > 0.0) {
                    out_ch(buf, size, &pos, '.');
                    for (int i = 0; i < dp; i++) {
                        frac *= 10.0;
                        int d = (int)frac;
                        if (d > 9) d = 9;
                        out_ch(buf, size, &pos, (char)('0' + d));
                        frac -= (double)d;
                    }
                }
            }
        } else {
            out_ch(buf, size, &pos, '%');
            out_ch(buf, size, &pos, sp);
        }
    }
    if (size > 0 && buf) buf[(pos < size) ? pos : (size - 1)] = '\0';
    return (int)pos;
}

int snprintf(char *buf, size_t size, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vsnprintf(buf, size, fmt, ap);
    va_end(ap); return r;
}
int vsprintf(char *buf, const char *fmt, va_list ap) {
    return vsnprintf(buf, 16384, fmt, ap);
}
int sprintf(char *buf, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vsnprintf(buf, 16384, fmt, ap);
    va_end(ap); return r;
}
int vfprintf(FILE *f, const char *fmt, va_list ap) {
    char tmp[1024];
    int r = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    if (r > 0) {
        size_t w = (size_t)r < sizeof(tmp) ? (size_t)r : (sizeof(tmp) - 1);
        write(f ? f->fd : 1, tmp, w);
    }
    return r;
}
int fprintf(FILE *f, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vfprintf(f, fmt, ap);
    va_end(ap); return r;
}
int printf(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vfprintf(stdout, fmt, ap);
    va_end(ap); return r;
}
int sscanf(const char *s, const char *fmt, ...) { (void)s; (void)fmt; return 0; }

/* ---- stdlib conversions & sorting --------------------------------------- */
static int digit_val(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return 99;
}
unsigned long long strtoull(const char *nptr, char **endptr, int base) {
    const char *p = nptr;
    while (isspace((unsigned char)*p)) p++;
    if (*p == '+') p++;
    else if (*p == '-') p++;
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { p += 2; base = 16; }
    if (base == 0) base = (*p == '0') ? 8 : 10;
    unsigned long long acc = 0;
    while (*p) {
        int d = digit_val((unsigned char)*p);
        if (d >= base) break;
        acc = acc * (unsigned)base + (unsigned)d;
        p++;
    }
    if (endptr) *endptr = (char *)p;
    return acc;
}
long long strtoll(const char *nptr, char **endptr, int base) {
    const char *p = nptr;
    while (isspace((unsigned char)*p)) p++;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    else if (*p == '+') p++;
    unsigned long long v = strtoull(p, endptr, base);
    return neg ? -(long long)v : (long long)v;
}
long strtol(const char *nptr, char **endptr, int base) { return (long)strtoll(nptr, endptr, base); }
unsigned long strtoul(const char *nptr, char **endptr, int base) { return (unsigned long)strtoull(nptr, endptr, base); }
int atoi(const char *s) { return (int)strtol(s, NULL, 10); }
long atol(const char *s) { return strtol(s, NULL, 10); }
double strtod(const char *nptr, char **endptr) {
    const char *p = nptr;
    while (isspace((unsigned char)*p)) p++;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    else if (*p == '+') p++;
    double v = 0.0;
    while (isdigit((unsigned char)*p)) { v = v * 10.0 + (*p++ - '0'); }
    if (*p == '.') {
        p++;
        double f = 0.1;
        while (isdigit((unsigned char)*p)) { v += (*p++ - '0') * f; f *= 0.1; }
    }
    if (*p == 'e' || *p == 'E') {
        p++;
        int eneg = 0;
        if (*p == '-') { eneg = 1; p++; }
        else if (*p == '+') p++;
        int ev = 0;
        while (isdigit((unsigned char)*p)) ev = ev * 10 + (*p++ - '0');
        double mul = 1.0;
        for (int i = 0; i < ev; i++) mul *= 10.0;
        v = eneg ? (v / mul) : (v * mul);
    }
    if (endptr) *endptr = (char *)p;
    return neg ? -v : v;
}
double atof(const char *s) { return strtod(s, NULL); }
int abs(int x) { return x < 0 ? -x : x; }
long labs(long x) { return x < 0 ? -x : x; }
long long llabs(long long x) { return x < 0 ? -x : x; }
char *getenv(const char *name) { (void)name; return NULL; }
static unsigned int g_rng = 1;
int rand(void) { g_rng = g_rng * 1103515245u + 12345u; return (int)((g_rng >> 16) & 0x7fff); }
void srand(unsigned int s) { g_rng = s; }

static void swap_bytes(uint8_t *a, uint8_t *b, size_t n) {
    for (size_t i = 0; i < n; i++) { uint8_t t = a[i]; a[i] = b[i]; b[i] = t; }
}
void qsort(void *base, size_t nmemb, size_t size, int (*cmp)(const void *, const void *)) {
    uint8_t *b = (uint8_t *)base;
    for (size_t i = 1; i < nmemb; i++) {
        size_t j = i;
        while (j > 0 && cmp(b + (j - 1) * size, b + j * size) > 0) {
            swap_bytes(b + (j - 1) * size, b + j * size, size);
            j--;
        }
    }
}
void *bsearch(const void *key, const void *base, size_t nmemb, size_t size, int (*cmp)(const void *, const void *)) {
    const uint8_t *b = (const uint8_t *)base;
    size_t lo = 0, hi = nmemb;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = cmp(key, b + mid * size);
        if (c == 0) return (void *)(b + mid * size);
        if (c < 0) hi = mid;
        else lo = mid + 1;
    }
    return NULL;
}

/* ---- Time --------------------------------------------------------------- */
time_t time(time_t *t) {
    long up = myos_syscall(SYS_UPTIME, 0, 0, 0, 0, 0, 0);
    time_t sec = 1767312000L + (up > 0 ? up / 1000 : 0);
    if (t) *t = sec;
    return sec;
}
int gettimeofday(struct timeval *tv, void *tz) {
    (void)tz;
    if (!tv) return -1;
    long ms = myos_syscall(SYS_UPTIME, 0, 0, 0, 0, 0, 0);
    if (ms < 0) ms = 0;
    tv->tv_sec = 1767312000L + ms / 1000;
    tv->tv_usec = (ms % 1000) * 1000;
    return 0;
}
int clock_gettime(clockid_t clk, struct timespec *tp) {
    (void)clk;
    if (!tp) return -1;
    long ms = myos_syscall(SYS_UPTIME, 0, 0, 0, 0, 0, 0);
    if (ms < 0) ms = 0;
    tp->tv_sec = ms / 1000;
    tp->tv_nsec = (ms % 1000) * 1000000L;
    return 0;
}
struct tm *gmtime_r(const time_t *t, struct tm *res) {
    (void)t;
    memset(res, 0, sizeof(*res));
    res->tm_year = 127; res->tm_mday = 1;
    return res;
}
struct tm *localtime_r(const time_t *t, struct tm *res) { return gmtime_r(t, res); }
time_t mktime(struct tm *tm) { (void)tm; return 1767312000L; }

/* ---- Ring 3 SSE2 math.h (strictly user-space, never linked into kernel) - */
double fabs(double x) { return x < 0.0 ? -x : x; }
double copysign(double x, double y) {
    union { double d; uint64_t u; } ux = { x }, uy = { y };
    ux.u = (ux.u & 0x7FFFFFFFFFFFFFFFULL) | (uy.u & 0x8000000000000000ULL);
    return ux.d;
}
double trunc(double x) {
    if (!isfinite(x) || fabs(x) >= 4503599627370496.0) return x;
    return (double)(int64_t)x;
}
double floor(double x) {
    double t = trunc(x);
    return (t > x) ? (t - 1.0) : t;
}
double ceil(double x) {
    double t = trunc(x);
    return (t < x) ? (t + 1.0) : t;
}
double round(double x) { return (x >= 0.0) ? floor(x + 0.5) : ceil(x - 0.5); }
double rint(double x) { return round(x); }
double nearbyint(double x) { return round(x); }
long lrint(double x) { return (long)round(x); }
double sqrt(double x) {
    if (x < 0.0) return NAN;
    double r;
    __asm__ volatile("sqrtsd %1, %0" : "=x"(r) : "x"(x));
    return r;
}
double fmin(double a, double b) { return isnan(a) ? b : isnan(b) ? a : (a < b ? a : b); }
double fmax(double a, double b) { return isnan(a) ? b : isnan(b) ? a : (a > b ? a : b); }
double fmod(double x, double y) {
    if (y == 0.0 || !isfinite(x)) return NAN;
    if (!isfinite(y)) return x;
    return x - trunc(x / y) * y;
}
double modf(double x, double *iptr) {
    double t = trunc(x);
    if (iptr) *iptr = t;
    return x - t;
}
double ldexp(double x, int e) {
    while (e > 0) { x *= 2.0; e--; }
    while (e < 0) { x *= 0.5; e++; }
    return x;
}
double scalbn(double x, int n) { return ldexp(x, n); }
double frexp(double x, int *exp) {
    if (x == 0.0 || !isfinite(x)) { if (exp) *exp = 0; return x; }
    int e = 0;
    double ax = fabs(x);
    while (ax >= 1.0) { ax *= 0.5; e++; }
    while (ax < 0.5) { ax *= 2.0; e--; }
    if (exp) *exp = e;
    return copysign(ax, x);
}
double exp(double x) {
    if (x > 709.0) return HUGE_VAL;
    if (x < -709.0) return 0.0;
    int k = 0;
    while (x > 0.5) { x *= 0.5; k++; }
    while (x < -0.5) { x *= 0.5; k++; }
    double sum = 1.0, term = 1.0;
    for (int i = 1; i < 24; i++) { term *= x / (double)i; sum += term; }
    for (int i = 0; i < k; i++) sum *= sum;
    return sum;
}
double expm1(double x) { return exp(x) - 1.0; }
double log(double x) {
    if (x < 0.0) return NAN;
    if (x == 0.0) return -HUGE_VAL;
    int e = 0;
    while (x > 1.5) { x *= 0.5; e++; }
    while (x < 0.75) { x *= 2.0; e--; }
    double y = (x - 1.0) / (x + 1.0);
    double y2 = y * y, sum = 0.0, term = y;
    for (int i = 1; i < 25; i += 2) { sum += term / (double)i; term *= y2; }
    return 2.0 * sum + (double)e * M_LN2;
}
double log1p(double x) { return log(1.0 + x); }
double log2(double x) { return log(x) / M_LN2; }
double log10(double x) { return log(x) / M_LN10; }
double pow(double x, double y) {
    if (y == 0.0) return 1.0;
    if (x == 0.0) return y > 0.0 ? 0.0 : HUGE_VAL;
    if (x > 0.0) return exp(y * log(x));
    double iy = trunc(y);
    if (iy != y) return NAN;
    double r = exp(y * log(-x));
    return (((int64_t)iy) & 1) ? -r : r;
}
double sin(double x) {
    x = fmod(x, 2.0 * M_PI);
    double sum = 0.0, term = x, x2 = x * x;
    for (int i = 1; i < 12; i++) { sum += term; term *= -x2 / (double)((2 * i) * (2 * i + 1)); }
    return sum;
}
double cos(double x) { return sin(x + M_PI * 0.5); }
double tan(double x) { return sin(x) / cos(x); }
double atan(double x) {
    if (fabs(x) > 1.0) return copysign(M_PI * 0.5, x) - atan(1.0 / x);
    double sum = 0.0, term = x, x2 = x * x;
    for (int i = 0; i < 18; i++) { sum += term / (double)(2 * i + 1); term *= -x2; }
    return sum;
}
double atan2(double y, double x) {
    if (x > 0.0) return atan(y / x);
    if (x < 0.0) return atan(y / x) + (y >= 0.0 ? M_PI : -M_PI);
    return (y > 0.0) ? M_PI * 0.5 : (y < 0.0 ? -M_PI * 0.5 : 0.0);
}
double asin(double x) { return atan2(x, sqrt(1.0 - x * x)); }
double acos(double x) { return M_PI * 0.5 - asin(x); }
double sinh(double x) { return 0.5 * (exp(x) - exp(-x)); }
double cosh(double x) { return 0.5 * (exp(x) + exp(-x)); }
double tanh(double x) { double e = exp(2.0 * x); return (e - 1.0) / (e + 1.0); }
double asinh(double x) { return log(x + sqrt(x * x + 1.0)); }
double acosh(double x) { return log(x + sqrt(x * x - 1.0)); }
double atanh(double x) { return 0.5 * log((1.0 + x) / (1.0 - x)); }
double cbrt(double x) { return x < 0.0 ? -pow(-x, 1.0 / 3.0) : pow(x, 1.0 / 3.0); }
double hypot(double x, double y) { return sqrt(x * x + y * y); }

/* ---- 128-bit unsigned division helpers required by QuickJS BigInt ------- */
typedef unsigned __int128 my_u128;
my_u128 __udivmodti4(my_u128 num, my_u128 den, my_u128 *rem_p) {
    my_u128 q = 0, r = 0;
    if (den == 0) { if (rem_p) *rem_p = 0; return 0; }
    for (int i = 127; i >= 0; i--) {
        r = (r << 1) | ((num >> i) & 1);
        if (r >= den) {
            r -= den;
            q |= ((my_u128)1 << i);
        }
    }
    if (rem_p) *rem_p = r;
    return q;
}
my_u128 __udivti3(my_u128 num, my_u128 den) {
    return __udivmodti4(num, den, NULL);
}
