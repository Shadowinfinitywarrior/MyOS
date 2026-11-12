/* Allocator shim for the vendored netsurf decoders (libnsbmp, libnsgif).
 *
 * libnsbmp calls malloc/calloc/free for its colour tables and libnsgif calls
 * malloc/free/realloc for its frame list and LZW context. The kernel heap has
 * no size query, so each allocation carries its requested size in a header
 * word in front of the returned pointer. kmalloc hands back page-aligned,
 * zeroed memory, which keeps the header 8-byte aligned. */

#include <stddef.h>
#include <string.h>
#include "../include/stdlib.h"
#include "../../../kernel/heap.h"

typedef struct {
    size_t size;
} imglib_alloc_hdr_t;

void *malloc(size_t size) {
    if (size > (size_t)-1 - 256) return NULL;
    imglib_alloc_hdr_t *h = (imglib_alloc_hdr_t *)kmalloc(size + sizeof(*h));
    if (!h) return NULL;
    h->size = size;
    return (void *)(h + 1);
}

void *calloc(size_t nmemb, size_t size) {
    if (nmemb != 0 && size > (size_t)-1 / nmemb) return NULL;
    size_t total = nmemb * size;
    void *p = malloc(total);
    if (p) memset(p, 0, total);
    return p;
}

void *realloc(void *ptr, size_t size) {
    if (!ptr) return malloc(size);
    imglib_alloc_hdr_t *h = ((imglib_alloc_hdr_t *)ptr) - 1;
    if (h->size >= size) {
        h->size = size;
        return ptr;
    }
    void *fresh = malloc(size);
    if (!fresh) return NULL;
    memcpy(fresh, ptr, h->size);
    free(ptr);
    return fresh;
}

void free(void *ptr) {
    if (ptr) kfree(((imglib_alloc_hdr_t *)ptr) - 1);
}
