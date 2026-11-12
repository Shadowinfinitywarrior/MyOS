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

#endif
