#include "numa.h"
#include "acpi.h"
#include "pmm.h"
#include "smp.h"
#include "../lib/printf.h"
#include "../lib/string.h"

typedef struct {
    uint8_t type;
    uint8_t length;
} __attribute__((packed)) srat_subhdr_t;

typedef struct {
    uint8_t  type;
    uint8_t  length;
    uint32_t domain;
    uint8_t  reserved0[2];
    uint32_t base_lo;
    uint32_t base_hi;
    uint32_t len_lo;
    uint32_t len_hi;
    uint32_t reserved1;
    uint32_t flags;
    uint64_t reserved2;
} __attribute__((packed)) srat_mem_affinity_t;

typedef struct {
    uint8_t  type;
    uint8_t  length;
    uint8_t  domain_lo;
    uint8_t  apic_id;
    uint32_t flags;
    uint8_t  sapic_eid;
    uint8_t  domain_hi[3];
    uint32_t clock_domain;
} __attribute__((packed)) srat_lapic_affinity_t;

static numa_node_info_t numa_nodes[NUMA_MAX_NODES];
static uint32_t cpu_to_node[MAX_CPUS];
static uint32_t g_numa_nodes = 1;

void numa_init(void) {
    memset(numa_nodes, 0, sizeof(numa_nodes));
    for (uint32_t i = 0; i < MAX_CPUS; i++) cpu_to_node[i] = 0;

    acpi_sdt_header_t *srat = acpi_find_table("SRAT");
    if (!srat || srat->length <= sizeof(acpi_sdt_header_t) + 12U) {
        numa_nodes[0].present = 1;
        numa_nodes[0].node_id = 0;
        numa_nodes[0].mem_base = 0;
        numa_nodes[0].mem_len = pmm_get_total_pages() * 4096ULL;
        g_numa_nodes = 1;
        kprintf("[NUMA] No SRAT table; single UMA node 0 (%llu MiB)\n",
                (unsigned long long)(numa_nodes[0].mem_len >> 20));
        return;
    }

    uint32_t max_node = 0;
    const uint8_t *ptr = (const uint8_t *)srat + sizeof(acpi_sdt_header_t) + 12U;
    const uint8_t *end = (const uint8_t *)srat + srat->length;
    while (ptr + sizeof(srat_subhdr_t) <= end) {
        const srat_subhdr_t *sub = (const srat_subhdr_t *)ptr;
        if (sub->length < sizeof(srat_subhdr_t) || ptr + sub->length > end) break;
        if (sub->type == 0 && sub->length >= sizeof(srat_lapic_affinity_t)) {
            const srat_lapic_affinity_t *la = (const srat_lapic_affinity_t *)ptr;
            if (la->flags & 1U) {
                uint32_t dom = (uint32_t)la->domain_lo;
                if (dom < NUMA_MAX_NODES) {
                    cpu_to_node[la->apic_id] = dom;
                    if (dom > max_node) max_node = dom;
                }
            }
        } else if (sub->type == 1 && sub->length >= sizeof(srat_mem_affinity_t)) {
            const srat_mem_affinity_t *ma = (const srat_mem_affinity_t *)ptr;
            if ((ma->flags & 1U) && ma->domain < NUMA_MAX_NODES) {
                uint32_t dom = ma->domain;
                uint64_t base = ((uint64_t)ma->base_hi << 32) | ma->base_lo;
                uint64_t len = ((uint64_t)ma->len_hi << 32) | ma->len_lo;
                if (!numa_nodes[dom].present || base < numa_nodes[dom].mem_base) {
                    numa_nodes[dom].mem_base = base;
                }
                numa_nodes[dom].present = 1;
                numa_nodes[dom].node_id = dom;
                numa_nodes[dom].mem_len += len;
                if (dom > max_node) max_node = dom;
            }
        }
        ptr += sub->length;
    }
    g_numa_nodes = max_node + 1U;
    kprintf("[NUMA] SRAT parsed: %u node(s)\n", g_numa_nodes);
}

uint32_t numa_node_count(void) { return g_numa_nodes; }

uint32_t numa_node_for_cpu(uint32_t cpu_id) {
    return (cpu_id < MAX_CPUS) ? cpu_to_node[cpu_id] : 0;
}

uint32_t numa_current_node(void) {
    return numa_node_for_cpu((uint32_t)smp_get_current_id());
}

uint64_t numa_alloc_page_on_node(uint32_t node_id) {
    (void)node_id;
    return pmm_alloc_page();
}

const numa_node_info_t *numa_get_node(uint32_t node_id) {
    return (node_id < NUMA_MAX_NODES && numa_nodes[node_id].present) ? &numa_nodes[node_id] : NULL;
}
