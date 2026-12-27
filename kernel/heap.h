#ifndef HEAP_H
#define HEAP_H

#include "../include/types.h"

void heap_init(uint32_t start, uint32_t size);
void *kmalloc(size_t size);
void *kzalloc(size_t size);
void kfree(void *ptr);
/* Payload totals of the used and free heap blocks (dbgcmd memory readout). */
void heap_stats(size_t *used_bytes, size_t *free_bytes);
void *kmalloc_tagged(size_t size, uint32_t tag);
size_t heap_leak_report(char *buf, size_t buf_size);
uint32_t heap_check_corruption(void);
uint32_t heap_get_corruption_count(void);

/* Allocation tags for leak tracking (C2). 0 = untagged legacy allocation. */
enum {
    HEAP_TAG_NONE     = 0,
    HEAP_TAG_VTTY     = 1,
    HEAP_TAG_TERM     = 2,
    HEAP_TAG_WM       = 3,
    HEAP_TAG_GUI      = 4,
    HEAP_TAG_VFS      = 5,
    HEAP_TAG_PROC     = 6,
    HEAP_TAG_SYSCALL  = 7,
    HEAP_TAG_DRIVER   = 8,
    HEAP_TAG_PROCFS   = 9,
    HEAP_TAG_SWAP     = 10,
};

#endif
