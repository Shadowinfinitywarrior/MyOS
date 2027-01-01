#include "libc.h"

int errno;

/* ==========================================
 * Syscall wrapper (SYSCALL / SysV args) - 6 args matching kernel
 * ========================================== */
long _syscall(long num, long a1, long a2, long a3, long a4, long a5, long a6) {
    register long r10 __asm__("r10") = a4;
    register long r8  __asm__("r8")  = a5;
    register long r9  __asm__("r9")  = a6;
    long ret;
    __asm__ __volatile__(
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8), "r"(r9)
        : "rcx", "r11", "memory"
    );
    if (ret < 0 && ret >= -4096) {
        errno = (int)(-ret);
        return -1;
    }
    return ret;
}

long os_control(long cmd, long a1, long a2, long a3) {
    return _syscall(SYS_OS_CONTROL, cmd, a1, a2, a3, 0, 0);
}

/* ==========================================
 * Process control
 * ========================================== */
void exit(int code) {
    _syscall(SYS_EXIT, code, 0, 0, 0, 0, 0);
    __builtin_unreachable();
}

pid_t fork(void) {
    return _syscall(SYS_FORK, 0, 0, 0, 0, 0, 0);
}

pid_t exec(const char *path) {
    return _syscall(SYS_EXECVE, (long)path, 0, 0, 0, 0, 0);
}

pid_t execv(const char *path, char *const argv[]) {
    return _syscall(SYS_EXECVE, (long)path, (long)argv, 0, 0, 0, 0);
}

pid_t execve(const char *path, char *const argv[], char *const envp[]) {
    return _syscall(SYS_EXECVE, (long)path, (long)argv, (long)envp, 0, 0, 0);
}

pid_t getpid(void) {
    return _syscall(SYS_GETPID, 0, 0, 0, 0, 0, 0);
}

ssize_t getrandom(void *buf, size_t len, unsigned int flags) {
    return (ssize_t)_syscall(SYS_GETRANDOM, (long)buf, (long)len, (long)flags, 0, 0, 0);
}

uint32_t getuid(void) { return (uint32_t)_syscall(SYS_GETUID, 0, 0, 0, 0, 0, 0); }
int setuid(uint32_t uid) { return (int)_syscall(SYS_SETUID, (long)uid, 0, 0, 0, 0, 0); }
uint32_t getgid(void) { return (uint32_t)_syscall(SYS_GETGID, 0, 0, 0, 0, 0, 0); }
int setgid(uint32_t gid) { return (int)_syscall(SYS_SETGID, (long)gid, 0, 0, 0, 0, 0); }
uint32_t geteuid(void) { return (uint32_t)_syscall(SYS_GETEUID, 0, 0, 0, 0, 0, 0); }
uint32_t getegid(void) { return (uint32_t)_syscall(SYS_GETEGID, 0, 0, 0, 0, 0, 0); }
int elevate_admin(const char *username, const char *password) {
    /* Pack username:password into a single buffer */
    char cred[128];
    int ulen = 0, plen = 0;
    const char *u = username;
    const char *p = password;
    while (u[ulen]) ulen++;
    while (p[plen]) plen++;
    if (ulen + plen + 2 > 128) return -1;
    cred[0] = '\0';
    for (int i = 0; i < ulen; i++) cred[i] = u[i];
    cred[ulen] = ':';
    for (int i = 0; i <= plen; i++) cred[ulen + 1 + i] = p[i];
    return (int)_syscall(SYS_ELEVATE, (long)cred, 0, 0, 0, 0, 0);
}
int sandbox_enter(uint32_t caps) {
    return (int)_syscall(SYS_SANDBOX, (long)caps, 0, 0, 0, 0, 0);
}
int perm_request_res(const char *app, uint32_t resource) {
    return (int)_syscall(SYS_PERM_REQUEST, (long)app, (long)resource, 0, 0, 0, 0);
}

void ps(void) {
    _syscall(SYS_PS, 0, 0, 0, 0, 0, 0);
}

int uptime(void) {
    return _syscall(SYS_UPTIME, 0, 0, 0, 0, 0, 0);
}

int reboot(void) {
    return _syscall(SYS_REBOOT, 0, 0, 0, 0, 0, 0);
}

int shutdown(void) {
    return _syscall(SYS_SHUTDOWN, 0, 0, 0, 0, 0, 0);
}

void meminfo(void) {
    _syscall(SYS_MEMINFO, 0, 0, 0, 0, 0, 0);
}

pid_t wait(pid_t pid, int *status) {
    long ret = _syscall(SYS_WAIT, pid, status ? (long)status : 0, 0, 0, 0, 0);
    return (pid_t)ret;
}

int kill(pid_t pid, int sig) {
    long ret = _syscall(SYS_KILL, pid, sig, 0, 0, 0, 0);
    return (int)ret;
}

int dmesg(char *buf, size_t len) {
    long ret = _syscall(SYS_DMESG, (long)buf, (long)len, 0, 0, 0, 0);
    return (int)ret;
}

/* ==========================================
 * File I/O
 * ========================================== */
int read(int fd, void *buf, size_t count) {
    long ret = _syscall(SYS_READ, fd, (long)buf, (long)count, 0, 0, 0);
    return (int)ret;
}

int write(int fd, const void *buf, size_t count) {
    long ret = _syscall(SYS_WRITE, fd, (long)buf, (long)count, 0, 0, 0);
    return (int)ret;
}

int open(const char *path, int flags) {
    long ret = _syscall(SYS_OPEN, (long)path, flags, 0, 0, 0, 0);
    return (int)ret;
}

int close(int fd) {
    long ret = _syscall(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
    return (int)ret;
}

int readdir(int fd, int index, char *name_buf) {
    /* Syscall expects: fd, index, name_buf (matches signature in libc.h) */
    long ret = _syscall(SYS_READDIR, fd, (long)index, (long)name_buf, 0, 0, 0);
    return (int)ret;
}

int getcwd(char *buf, size_t size) {
    long ret = _syscall(SYS_GETCWD, (long)buf, (long)size, 0, 0, 0, 0);
    return (int)ret;
}

int chdir(const char *path) {
    long ret = _syscall(SYS_CHDIR, (long)path, 0, 0, 0, 0, 0);
    return (int)ret;
}

int mkdir(const char *path, int mode) {
    long ret = _syscall(SYS_MKDIR, (long)path, (long)mode, 0, 0, 0, 0);
    return (int)ret;
}

int unlink(const char *path) {
    long ret = _syscall(SYS_UNLINK, (long)path, 0, 0, 0, 0, 0);
    return (int)ret;
}

/* ==========================================
 * Misc
 * ========================================== */
void sleep_ms(unsigned int ms) {
    _syscall(SYS_SLEEP, (long)ms, 0, 0, 0, 0, 0);
}

void yield(void) {
    _syscall(SYS_YIELD, 0, 0, 0, 0, 0, 0);
}

void putchar(char c) {
    _syscall(SYS_PUTCHAR, c, 0, 0, 0, 0, 0);
}

char getchar(void) {
    long ret = _syscall(SYS_GETCHAR, 0, 0, 0, 0, 0, 0);
    return (char)ret;
}

/* ==========================================
 * String functions
 * ========================================== */
size_t strlen(const char *s) {
    size_t len = 0;
    while (s[len]) len++;
    return len;
}

int strcmp(const char *s1, const char *s2) {
    while (*s1 && (*s1 == *s2)) { s1++; s2++; }
    return *(unsigned char *)s1 - *(unsigned char *)s2;
}

char *strcpy(char *dest, const char *src) {
    char *d = dest;
    while ((*d++ = *src++));
    return dest;
}

void *memset(void *s, int c, size_t n) {
    unsigned char *p = (unsigned char *)s;
    while (n--) *p++ = (unsigned char)c;
    return s;
}

void *memcpy(void *dest, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dest;
    const unsigned char *s = (const unsigned char *)src;
    while (n--) *d++ = *s++;
    return dest;
}

void *memmove(void *dest, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dest;
    const unsigned char *s = (const unsigned char *)src;
    if (d < s) while (n--) *d++ = *s++;
    else { d += n-1; s += n-1; while (n--) *d-- = *s--; }
    return dest;
}

char *strncpy(char *dest, const char *src, size_t n) {
    size_t i;
    for (i = 0; i < n && src[i]; i++) dest[i] = src[i];
    for (; i < n; i++) dest[i] = '\0';
    return dest;
}

char *strcat(char *dest, const char *src) {
    char *d = dest + strlen(dest);
    while ((*d++ = *src++));
    return dest;
}

char *strchr(const char *s, int c) {
    while (*s) { if (*s == c) return (char *)s; s++; }
    return NULL;
}

char *strstr(const char *haystack, const char *needle) {
    if (!*needle) return (char *)haystack;
    for (; *haystack; haystack++) {
        const char *h = haystack;
        const char *n = needle;
        while (*h && *n && *h == *n) { h++; n++; }
        if (!*n) return (char *)haystack;
    }
    return NULL;
}

int memcmp(const void *s1, const void *s2, size_t n) {
    const unsigned char *p1 = s1, *p2 = s2;
    while (n--) { if (*p1 != *p2) return *p1 - *p2; p1++; p2++; }
    return 0;
}

int strncmp(const char *s1, const char *s2, size_t n) {
    while (n && *s1 && (*s1 == *s2)) { s1++; s2++; n--; }
    if (n == 0) return 0;
    return *(unsigned char *)s1 - *(unsigned char *)s2;
}

char *strrchr(const char *s, int c) {
    char *last = NULL;
    do {
        if (*s == (char)c) last = (char *)s;
    } while (*s++);
    return last;
}

char *strtok(char *s, const char *delim) {
    static char *next = NULL;
    if (s) next = s;
    if (!next) return NULL;
    
    while (*next && strchr(delim, *next)) next++;
    if (!*next) return NULL;
    
    char *start = next;
    while (*next && !strchr(delim, *next)) next++;
    if (*next) *next++ = '\0';
    return start;
}

int snprintf(char *str, size_t size, const char *format, ...) {
    __builtin_va_list args;
    __builtin_va_start(args, format);
    
    int written = 0;
    while (*format && written < (int)size - 1) {
        if (*format != '%') {
            str[written++] = *format++;
            continue;
        }
        format++;
        switch (*format) {
            case 'd': {
                int n = __builtin_va_arg(args, int);
                char buf[12];
                int i = 0, neg = 0;
                unsigned int un;
                if (n < 0) { neg = 1; un = (unsigned int)(-(long)n); }
                else un = (unsigned int)n;
                if (un == 0) { buf[i++] = '0'; }
                while (un > 0 && i < 11) { buf[i++] = '0' + (un % 10); un /= 10; }
                if (neg) buf[i++] = '-';
                while (i > 0 && written < (int)size - 1) str[written++] = buf[--i];
                break;
            }
            case 'x': {
                unsigned int n = __builtin_va_arg(args, unsigned int);
                const char *hex = "0123456789abcdef";
                if (written + 2 < (int)size) {
                    str[written++] = '0'; str[written++] = 'x';
                }
                for (int i = 28; i >= 0 && written < (int)size - 1; i -= 4)
                    str[written++] = hex[(n >> i) & 0xF];
                break;
            }
            case 's': {
                const char *s = __builtin_va_arg(args, const char *);
                if (!s) s = "(null)";
                while (*s && written < (int)size - 1) str[written++] = *s++;
                break;
            }
            case 'c': {
                char c = (char)__builtin_va_arg(args, int);
                if (written < (int)size - 1) str[written++] = c;
                break;
            }
            case '%':
                if (written < (int)size - 1) str[written++] = '%';
                break;
            case 'u': {
                unsigned int n = __builtin_va_arg(args, unsigned int);
                char buf[12];
                int i = 0;
                if (n == 0) { buf[i++] = '0'; }
                while (n > 0 && i < 11) { buf[i++] = '0' + (n % 10); n /= 10; }
                while (i > 0 && written < (int)size - 1) str[written++] = buf[--i];
                break;
            }
            default:
                if (written + 1 < (int)size) { str[written++] = '%'; str[written++] = *format; }
                break;
        }
        format++;
    }
    if (size > 0) str[written < (int)size ? written : (int)size - 1] = '\0';
    __builtin_va_end(args);
    return written;
}

/* ==========================================
 * I/O helpers
 * ========================================== */
void puts(const char *s) {
    write(1, s, strlen(s));
    putchar('\n');
}

void print_int(int n) {
    char buf[12];
    int i = 0;
    int neg = 0;

    if (n < 0) { neg = 1; n = -n; }
    if (n == 0) { putchar('0'); return; }

    while (n > 0) {
        buf[i++] = '0' + (n % 10);
        n /= 10;
    }
    if (neg) buf[i++] = '-';

    while (i > 0) putchar(buf[--i]);
}

void print_hex(unsigned int n) {
    const char *hex = "0123456789abcdef";
    putchar('0'); putchar('x');
    for (int i = 28; i >= 0; i -= 4)
        putchar(hex[(n >> i) & 0xF]);
}

/* Minimal printf (supports %d, %x, %s, %c, %%) */
void printf_simple(const char *fmt, ...) {
    __builtin_va_list args;
    __builtin_va_start(args, fmt);
    int written = 0;

    while (*fmt) {
        if (*fmt != '%') {
            putchar(*fmt++);
            written++;
            continue;
        }
        fmt++;
        switch (*fmt) {
            case 'd':
                print_int(__builtin_va_arg(args, int));
                break;
            case 'x':
                print_hex(__builtin_va_arg(args, unsigned int));
                break;
            case 's': {
                const char *s = __builtin_va_arg(args, const char *);
                if (!s) s = "(null)";
                while (*s) { putchar(*s++); written++; }
                break;
            }
            case 'c':
                putchar((char)__builtin_va_arg(args, int));
                written++;
                break;
            case '%':
                putchar('%');
                written++;
                break;
            default:
                putchar('%');
                putchar(*fmt);
                written += 2;
                break;
        }
        fmt++;
    }

    __builtin_va_end(args);
}

int printf(const char *fmt, ...) {
    __builtin_va_list args;
    __builtin_va_start(args, fmt);
    int written = 0;

    while (*fmt) {
        if (*fmt != '%') {
            putchar(*fmt++);
            written++;
            continue;
        }
        fmt++;

        /* Parse optional flags and width */
        int left_align = 0;
        int width = 0;
        while (*fmt == '-' || (*fmt >= '0' && *fmt <= '9')) {
            if (*fmt == '-') left_align = 1;
            else if (*fmt >= '0' && *fmt <= '9') {
                width = width * 10 + (*fmt - '0');
            }
            fmt++;
        }

        switch (*fmt) {
            case 'd': {
                int n = __builtin_va_arg(args, int);
                char nb[12];
                int ni = 0, nneg = 0;
                unsigned int un;
                if (n < 0) { nneg = 1; un = (unsigned int)(-(long)n); }
                else un = (unsigned int)n;
                if (un == 0) nb[ni++] = '0';
                while (un > 0 && ni < 11) { nb[ni++] = '0' + (un % 10); un /= 10; }
                if (nneg) nb[ni++] = '-';
                int ndigits = ni;
                while (ni > 0) putchar(nb[--ni]);
                written += ndigits;
                /* Pad with spaces if needed */
                if (!left_align) {
                    for (int i = 0; i < width - ndigits; i++) { putchar(' '); written++; }
                } else {
                    for (int i = 0; i < width - ndigits; i++) { putchar(' '); written++; }
                }
                break;
            }
            case 'x': {
                unsigned int n = __builtin_va_arg(args, unsigned int);
                const char *hx = "0123456789abcdef";
                putchar('0'); putchar('x');
                for (int i = 28; i >= 0; i -= 4) putchar(hx[(n >> i) & 0xF]);
                written += 10;
                break;
            }
            case 's': {
                const char *s = __builtin_va_arg(args, const char *);
                if (!s) s = "(null)";
                int slen = 0;
                while (s[slen]) slen++;
                /* Pad with spaces if needed and right-aligned (default) */
                if (width > slen && !left_align) {
                    int pad = width - slen;
                    for (int i = 0; i < pad; i++) putchar(' ');
                    written += pad;
                }
                /* Print string */
                for (int i = 0; i < slen; i++) putchar(s[i]);
                written += slen;
                /* Pad with spaces if needed and left-aligned */
                if (width > slen && left_align) {
                    int pad = width - slen;
                    for (int i = 0; i < pad; i++) putchar(' ');
                    written += pad;
                }
                break;
            }
            case 'c': {
                char c = (char)__builtin_va_arg(args, int);
                putchar(c);
                written++;
                /* Pad with spaces if needed */
                if (width > 1) {
                    for (int i = 1; i < width; i++) putchar(' ');
                    written += width - 1;
                }
                break;
            }
            case '%':
                putchar('%');
                written++;
                break;
            default:
                putchar('%');
                putchar(*fmt);
                written += 2;
                break;
        }
        fmt++;
    }

    __builtin_va_end(args);
    return written;
}

/* ==========================================
 * Memory mapping
 * ========================================== */
void *mmap(void *addr, size_t length, int prot, int flags, int fd, off_t offset) {
    return (void *)_syscall(SYS_MMAP, (long)addr, (long)length, (long)prot,
                            (long)flags, (long)fd, (long)offset);
}

int munmap(void *addr, size_t length) {
    return (int)_syscall(SYS_MUNMAP, (long)addr, (long)length, 0, 0, 0, 0);
}

int mprotect(void *addr, size_t length, int prot) {
    return (int)_syscall(SYS_MPROTECT, (long)addr, (long)length, (long)prot, 0, 0, 0);
}

/* ==========================================
 * Shared memory
 * ========================================== */
int shmget(const char *name, size_t size, int flags) {
    return (int)_syscall(SYS_SHMGET, (long)name, (long)size, (long)flags, 0, 0, 0);
}

int shmctl(int fd, int cmd, void *arg) {
    return (int)_syscall(SYS_SHMCTL, (long)fd, (long)cmd, (long)arg, 0, 0, 0);
}

/* ==========================================
 * Signal handling
 * ========================================== */
int sigaction(int signum, const struct sigaction *act, struct sigaction *oldact) {
    return (int)_syscall(SYS_SIGACTION, (long)signum, (long)act, (long)oldact, 0, 0, 0);
}

int sigprocmask(int how, const uint32_t *set, uint32_t *oldset) {
    return (int)_syscall(SYS_SIGPROCMASK, (long)how, (long)set, (long)oldset, 0, 0, 0);
}

int sigreturn(void *saved_regs) {
    return (int)_syscall(SYS_SIGRETURN, (long)saved_regs, 0, 0, 0, 0, 0);
}

/* ==========================================
 * Memory allocation (simple bump allocator via mmap)
 * ========================================== */
static void *heap_base = NULL;
static void *heap_end = NULL;
static void *heap_top = NULL;

static void heap_init(void) {
    if (heap_base) return;
    /* Allocate 1MB initial heap */
    heap_base = mmap(NULL, 1024 * 1024, 3, 0x22, -1, 0); /* PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS */
    heap_end = (char *)heap_base + 1024 * 1024;
    heap_top = heap_base;
}

void *malloc(size_t size) {
    if (size == 0) return NULL;
    heap_init();
    size = (size + 7) & ~7; /* 8-byte align */
    if ((char *)heap_top + size > (char *)heap_end) {
        /* Expand heap */
        size_t new_size = 1024 * 1024;
        void *new_heap = mmap(NULL, new_size, 3, 0x22, -1, 0);
        if (new_heap == (void *)-1) return NULL;
        /* For simplicity, just use new allocation */
        heap_top = new_heap;
        heap_end = (char *)new_heap + new_size;
    }
    void *ptr = heap_top;
    heap_top = (char *)heap_top + size;
    return ptr;
}

void free(void *ptr) {
    (void)ptr; /* Simple allocator - no free implementation */
}

void *calloc(size_t nmemb, size_t size) {
    size_t total = nmemb * size;
    void *ptr = malloc(total);
    if (ptr) memset(ptr, 0, total);
    return ptr;
}

void *realloc(void *ptr, size_t size) {
    void *new_ptr = malloc(size);
    if (new_ptr && ptr) {
        /* We don't track allocation sizes, so just copy a reasonable amount */
        memcpy(new_ptr, ptr, size);
    }
    return new_ptr;
}

/* ==========================================
 * Simple sscanf implementation
 * ========================================== */
int sscanf(const char *str, const char *format, ...) {
    __builtin_va_list args;
    __builtin_va_start(args, format);

    int matched = 0;
    const char *s = str;
    const char *f = format;

    while (*f && *s) {
        if (*f != '%') {
            if (*f == *s) { f++; s++; continue; }
            break;
        }
        f++;
        if (*f == '0' && *(f+1) == '2' && *(f+2) == 'x') {
            f += 3;
            /* %02x - parse two hex digits */
            uint8_t *out = __builtin_va_arg(args, uint8_t *);
            int val = 0;
            for (int i = 0; i < 2; i++) {
                char c = *s++;
                if (c >= '0' && c <= '9') val = (val << 4) | (c - '0');
                else if (c >= 'a' && c <= 'f') val = (val << 4) | (c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') val = (val << 4) | (c - 'A' + 10);
                else break;
            }
            *out = (uint8_t)val;
            matched++;
        } else if (*f == 'x') {
            f++;
            /* %x - parse hex */
            unsigned int *out = __builtin_va_arg(args, unsigned int *);
            unsigned int val = 0;
            while (*s) {
                char c = *s;
                if (c >= '0' && c <= '9') val = (val << 4) | (c - '0');
                else if (c >= 'a' && c <= 'f') val = (val << 4) | (c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') val = (val << 4) | (c - 'A' + 10);
                else break;
                s++;
            }
            *out = val;
            matched++;
        } else if (*f == 'd') {
            f++;
            int *out = __builtin_va_arg(args, int *);
            int val = 0;
            int neg = 0;
            if (*s == '-') { neg = 1; s++; }
            while (*s >= '0' && *s <= '9') {
                val = val * 10 + (*s - '0');
                s++;
            }
            *out = neg ? -val : val;
            matched++;
        } else {
            break;
        }
    }

    __builtin_va_end(args);
    return matched;
}

/* ==========================================
 * lseek
 * ========================================== */
off_t lseek(int fd, off_t offset, int whence) {
    return (off_t)_syscall(SYS_LSEEK, (long)fd, offset, whence, 0, 0, 0);
}

unsigned long __stack_chk_guard = 0x595e9fbd94fda700UL;

__attribute__((noreturn))
void __stack_chk_fail(void) {
    printf_simple("PANIC: user stack smashing detected\n");
    exit(134);
    for (;;) {}
}

#define USER_SYS_CLONE 160
static void user_pthread_trampoline(void) {
    /* On clone entry, arg pointer is passed in RDI by kernel threads.c */
    pthread_t *t = NULL;
    __asm__ volatile("movq %%rdi, %0" : "=r"(t));
    if (t && t->start) {
        t->ret = t->start(t->arg);
    }
    if (t) {
        __atomic_store_n(&t->done, 1, __ATOMIC_RELEASE);
    }
    exit(0);
}

int pthread_create(pthread_t *thread, const void *attr,
                   void *(*start_routine)(void *), void *arg) {
    (void)attr;
    if (!thread || !start_routine) return -1;
    uint8_t *stk = (uint8_t *)malloc(16384);
    if (!stk) return -1;
    thread->done = 0;
    thread->start = start_routine;
    thread->arg = arg;
    thread->ret = NULL;
    thread->stack = stk;
    long tid = _syscall(USER_SYS_CLONE, (long)user_pthread_trampoline,
                        (long)(stk + 16384), (long)thread, 0, 0, 0);
    if (tid < 0) {
        free(stk);
        thread->stack = NULL;
        return -1;
    }
    thread->tid = (int)tid;
    return 0;
}

int pthread_join(pthread_t *thread, void **retval) {
    if (!thread) return -1;
    while (!__atomic_load_n(&thread->done, __ATOMIC_ACQUIRE)) {
        _syscall(SYS_YIELD, 0, 0, 0, 0, 0, 0);
    }
    if (retval) *retval = thread->ret;
    if (thread->stack) {
        free(thread->stack);
        thread->stack = NULL;
    }
    return 0;
}

static char g_locale[32] = "en_US.UTF-8";
static int  g_tz_offset_min = 0;
static char g_tz_name[16] = "UTC";

const char *setlocale(int category, const char *locale) {
    (void)category;
    if (locale && locale[0]) {
        strncpy(g_locale, locale, sizeof(g_locale) - 1);
        g_locale[sizeof(g_locale) - 1] = '\0';
    }
    return g_locale;
}

void tz_set(int offset_minutes, const char *name) {
    g_tz_offset_min = offset_minutes;
    if (name && name[0]) {
        strncpy(g_tz_name, name, sizeof(g_tz_name) - 1);
        g_tz_name[sizeof(g_tz_name) - 1] = '\0';
    }
}

int tz_get_offset(void) { return g_tz_offset_min; }
const char *tz_get_name(void) { return g_tz_name; }

