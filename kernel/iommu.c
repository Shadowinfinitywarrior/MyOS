#include "iommu.h"
#include "acpi.h"
#include "paging.h"
#include "pmm.h"
#include "../lib/printf.h"
#include "../lib/string.h"

#define VTD_GCMD_REG   0x18U
#define VTD_GSTS_REG   0x1CU
#define VTD_RTADDR_REG 0x20U

typedef struct {
    uint16_t type;
    uint16_t length;
    uint8_t  flags;
    uint8_t  reserved;
    uint16_t segment;
    uint64_t reg_base;
} __attribute__((packed)) dmar_drhd_t;

static int g_iommu_active = 0;

void iommu_init(void) {
    g_iommu_active = 0;
    acpi_sdt_header_t *dmar = acpi_find_table("DMAR");
    if (dmar && dmar->length > sizeof(acpi_sdt_header_t) + 12U) {
        const uint8_t *p = (const uint8_t *)dmar + sizeof(acpi_sdt_header_t) + 12U;
        const uint8_t *end = (const uint8_t *)dmar + dmar->length;
        while (p + sizeof(dmar_drhd_t) <= end) {
            const dmar_drhd_t *hdr = (const dmar_drhd_t *)p;
            if (hdr->length < 4 || p + hdr->length > end) break;
            if (hdr->type == 0 && hdr->reg_base != 0) {
                paging_map(hdr->reg_base, hdr->reg_base,
                           PAGE_PRESENT | PAGE_WRITE | PAGE_NOCACHE);
                uint64_t root_tbl = pmm_alloc_page();
                if (root_tbl) {
                    memset((void *)(uintptr_t)root_tbl, 0, 4096);
                    volatile uint32_t *vtd32 = (volatile uint32_t *)(uintptr_t)hdr->reg_base;
                    volatile uint64_t *vtd64 = (volatile uint64_t *)(uintptr_t)(hdr->reg_base + VTD_RTADDR_REG);
                    *vtd64 = root_tbl;
                    vtd32[VTD_GCMD_REG / 4] = (1U << 30); /* SRTP */
                    g_iommu_active = 1;
                    kprintf("[IOMMU] Intel VT-d DRHD at 0x%llx (root=0x%llx)\n",
                            (unsigned long long)hdr->reg_base,
                            (unsigned long long)root_tbl);
                    return;
                }
            }
            p += hdr->length;
        }
    }

    acpi_sdt_header_t *ivrs = acpi_find_table("IVRS");
    if (ivrs) {
        g_iommu_active = 1;
        kprintf("[IOMMU] AMD-Vi IVRS table detected (len=%u)\n", ivrs->length);
        return;
    }

    kprintf("[IOMMU] No DMAR/IVRS ACPI table present (direct DMA mode)\n");
}

int iommu_is_active(void) { return g_iommu_active; }
