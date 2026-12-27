#ifndef MYOS_DMA_H
#define MYOS_DMA_H

#include "../include/types.h"

void *dma_alloc(size_t bytes, uint64_t *phys_out);
void  dma_free(void *virt, size_t bytes);

#endif
