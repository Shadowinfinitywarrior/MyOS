/* Freestanding stand-in for <string.h> for the vendored netsurf sources.
 * Shadows lib/string.h (which includes include/types.h and would drag its
 * bool/UNUSED macros into netsurf sources, where they collide). The
 * declarations match lib/string.c, which still provides the definitions at
 * link time; only the functions lib/string.c actually implements are
 * declared, so nothing can resolve to a missing symbol. */
#ifndef IMGCOMPAT_STRING_H
#define IMGCOMPAT_STRING_H

#include <stddef.h>

void *memcpy(void *dest, const void *src, size_t n);
void *memset(void *s, int c, size_t n);
void *memmove(void *dest, const void *src, size_t n);
int   memcmp(const void *s1, const void *s2, size_t n);

size_t strlen(const char *s);
int    strcmp(const char *s1, const char *s2);
int    strncmp(const char *s1, const char *s2, size_t n);
char  *strcpy(char *dest, const char *src);
char  *strncpy(char *dest, const char *src, size_t n);
char  *strcat(char *dest, const char *src);
int    strncasecmp(const char *s1, const char *s2, size_t n);
char  *strchr(const char *s, int c);
char  *strrchr(const char *s, int c);
char  *strtok(char *s, const char *delim);
char  *strstr(const char *haystack, const char *needle);

int    snprintf(char *str, size_t size, const char *format, ...);

#endif
