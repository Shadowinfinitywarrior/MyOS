#ifndef ID_ALLOC_H
#define ID_ALLOC_H

#include "bitmap.h"

#define ID_ALLOC_INVALID 0xFFFFFFFFU

/* Monotonic-hinted bitmap ID allocator that never yields duplicate IDs. */
typedef struct id_alloc {
    bitmap_t bm;
    uint32_t next_hint;
} id_alloc_t;

void     id_alloc_init(id_alloc_t *alloc, uint32_t *storage, uint32_t max_ids);
uint32_t id_alloc_alloc(id_alloc_t *alloc);
void     id_alloc_free(id_alloc_t *alloc, uint32_t id);
int      id_alloc_in_use(const id_alloc_t *alloc, uint32_t id);

#endif
