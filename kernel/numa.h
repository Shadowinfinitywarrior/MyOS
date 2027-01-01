#ifndef MYOS_NUMA_H
#define MYOS_NUMA_H

#include "../include/types.h"

#define NUMA_MAX_NODES 8U

typedef struct {
    uint8_t  present;
    uint32_t node_id;
    uint64_t mem_base;
    uint64_t mem_len;
} numa_node_info_t;

void numa_init(void);
uint32_t numa_node_count(void);
uint32_t numa_node_for_cpu(uint32_t cpu_id);
uint32_t numa_current_node(void);
uint64_t numa_alloc_page_on_node(uint32_t node_id);
const numa_node_info_t *numa_get_node(uint32_t node_id);

#endif
