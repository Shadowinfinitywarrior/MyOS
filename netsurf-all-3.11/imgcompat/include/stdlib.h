/* Freestanding stand-in for <stdlib.h>, shadowing include/stdlib.h for the
 * vendored netsurf decoder translations units only (the Makefile puts this
 * directory first on their include path). The kernel has no libc allocator;
 * malloc/calloc/realloc/free are implemented over kmalloc/kfree in
 * imgcompat/src/imglib_alloc.c. */
#ifndef IMGCOMPAT_STDLIB_H
#define IMGCOMPAT_STDLIB_H

#include <stddef.h>

void *malloc(size_t size);
void *calloc(size_t nmemb, size_t size);
void *realloc(void *ptr, size_t size);
void  free(void *ptr);
char  *strdup(const char *s);

void   abort(void);
int    abs(int n);
long          strtol(const char *nptr, char **endptr, int base);
unsigned long strtoul(const char *nptr, char **endptr, int base);

/* Binary search over a sorted array. The kernel has no libc, so this is
 * implemented in imgcompat/src/nscompat_stdlib.c; libparserutils's charset
 * alias table lookup depends on it. */
typedef int (*nscompat_cmp_t)(const void *key, const void *item);
void *bsearch(const void *key, const void *base, size_t nmemb, size_t size,
              nscompat_cmp_t compar);

#endif
