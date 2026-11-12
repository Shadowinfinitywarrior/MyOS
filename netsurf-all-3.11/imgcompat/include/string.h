/* Freestanding stand-in for <string.h> for the vendored netsurf decoder
 * sources. Shadows lib/string.h (which includes include/types.h and would
 * drag its bool/UNUSED macros into libnsbmp.c, where they collide). The
 * declarations match lib/string.c, which still provides the definitions
 * at link time. */
#ifndef IMGCOMPAT_STRING_H
#define IMGCOMPAT_STRING_H

#include <stddef.h>

void *memcpy(void *dest, const void *src, size_t n);
void *memset(void *s, int c, size_t n);
void *memmove(void *dest, const void *src, size_t n);
int   memcmp(const void *s1, const void *s2, size_t n);
int   strncmp(const char *s1, const char *s2, size_t n);

#endif
