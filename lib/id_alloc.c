#include "id_alloc.h"

void id_alloc_init(id_alloc_t *alloc, uint32_t *storage, uint32_t max_ids) {
    if (!alloc || !storage || max_ids == 0) {
        return;
    }
    bitmap_init(&alloc->bm, storage, max_ids);
    alloc->next_hint = 0;
}

uint32_t id_alloc_alloc(id_alloc_t *alloc) {
    if (!alloc || alloc->bm.used >= alloc->bm.size) {
        return ID_ALLOC_INVALID;
    }

    uint32_t n = alloc->bm.size;
    for (uint32_t offset = 0; offset < n; offset++) {
        uint32_t id = (alloc->next_hint + offset) % n;
        if (!bitmap_test(&alloc->bm, id)) {
            bitmap_set(&alloc->bm, id);
            alloc->next_hint = (id + 1) % n;
            return id;
        }
    }
    return ID_ALLOC_INVALID;
}

void id_alloc_free(id_alloc_t *alloc, uint32_t id) {
    if (!alloc || id >= alloc->bm.size) {
        return;
    }
    if (bitmap_test(&alloc->bm, id)) {
        bitmap_clear(&alloc->bm, id);
        if (id < alloc->next_hint) {
            alloc->next_hint = id;
        }
    }
}

int id_alloc_in_use(const id_alloc_t *alloc, uint32_t id) {
    if (!alloc || id >= alloc->bm.size) {
        return 0;
    }
    return bitmap_test((bitmap_t *)&alloc->bm, id);
}
