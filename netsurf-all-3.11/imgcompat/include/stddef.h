/* Freestanding stand-in for <stddef.h> for the vendored netsurf decoder
 * sources. Self-contained: deliberately does not include the kernel's
 * include/types.h (whose bool/UNUSED macros collide with libnsbmp.c). */
#ifndef IMGCOMPAT_STDDEF_H
#define IMGCOMPAT_STDDEF_H

typedef unsigned long long size_t;
typedef long long          ptrdiff_t;
typedef unsigned long long uintptr_t;
typedef long long          intptr_t;

#define NULL ((void *)0)
#define offsetof(type, member) __builtin_offsetof(type, member)

#endif
