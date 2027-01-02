#ifndef _SHIM_ASSERT_H
#define _SHIM_ASSERT_H
void abort(void) __attribute__((noreturn));
#ifdef NDEBUG
#define assert(expr) ((void)0)
#else
#define assert(expr) ((expr) ? (void)0 : abort())
#endif
#endif
