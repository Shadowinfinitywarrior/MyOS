/* Freestanding stand-in for <sys/types.h>: the few POSIX integer types the
 * vendored netsurf sources refer to (ssize_t, off_t) plus size_t. Same widths
 * as include/types.h so values cross the TU boundary unchanged. */
#ifndef IMGCOMPAT_SYS_TYPES_H
#define IMGCOMPAT_SYS_TYPES_H

#include <stddef.h>

typedef long long ssize_t;
typedef long long off_t;

#endif
