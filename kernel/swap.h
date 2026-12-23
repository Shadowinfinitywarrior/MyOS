#ifndef KERNEL_SWAP_H
#define KERNEL_SWAP_H

#include "../include/types.h"

/* Swap device backing a GPT Linux-swap partition on virtio-blk (C10). */
bool   swap_init(void);
bool   swap_available(void);
bool   swap_page_in(uint64_t fault_addr);      /* page-in on fault */
uint32_t swap_out_batch(uint32_t want);        /* page-out under pressure */
uint64_t swap_slot_count(void);

#endif