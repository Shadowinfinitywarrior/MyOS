#ifndef ASSERT_H
#define ASSERT_H

#ifndef MYOS_HOST_TEST
extern int kprintf(const char *fmt, ...);
extern void kernel_panic(const char *msg, const char *file, int line);

#define KASSERT_MSG(expr, msg) do { \
    if (__builtin_expect(!(expr), 0)) { \
        kprintf("[ASSERT] %s:%d: %s (%s)\n", __FILE__, __LINE__, #expr, (msg)); \
        kernel_panic((msg), __FILE__, __LINE__); \
    } \
} while (0)
#else
extern void test_report_failure(const char *file, int line, const char *expr);

#define KASSERT_MSG(expr, msg) do { \
    if (__builtin_expect(!(expr), 0)) { \
        test_report_failure(__FILE__, __LINE__, (msg)); \
    } \
} while (0)
#endif

#define KASSERT(expr) KASSERT_MSG((expr), #expr)
#define assert(expr)  KASSERT(expr)

#ifdef MYOS_DEBUG
#define KASSERT_DEBUG(expr) KASSERT(expr)
#else
#define KASSERT_DEBUG(expr) ((void)0)
#endif

#define STATIC_ASSERT(expr, msg) _Static_assert(expr, msg)

#endif
