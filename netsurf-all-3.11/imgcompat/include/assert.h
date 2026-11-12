/* Freestanding stand-in for <assert.h>. Unlike include/assert.h (which
 * compiles assertions away entirely), the netsurf libraries rely on assert()
 * for their internal invariants, so a failing assert routes to the kernel
 * panic path instead of silently continuing on corrupted state.
 * Definition lives in imgcompat/src/nscompat_assert.c. */
#ifndef IMGCOMPAT_ASSERT_H
#define IMGCOMPAT_ASSERT_H

#define assert(x) \
	((x) ? (void)0 : nscompat_assert_fail(#x, __FILE__, __LINE__))

void nscompat_assert_fail(const char *expr, const char *file, int line);

#endif
