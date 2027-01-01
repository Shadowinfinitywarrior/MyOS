#ifndef BOOT_INFO_H
#define BOOT_INFO_H

#include "types.h"

#define BOOT_INFO_MAGIC 0x4D594F53  /* "MYOS" */

#define BOOT_INFO_VERSION 1

/* Memory map entry (matches UEFI EFI_MEMORY_DESCRIPTOR) */
typedef struct {
    uint32_t type;           /* EFI memory type */
    uint64_t phys_start;     /* Physical start address */
    uint64_t num_pages;      /* Number of 4KB pages */
    uint64_t attribute;      /* Memory attributes */
} boot_mmap_entry_t;

/* Framebuffer info */
typedef struct {
    uint64_t phys_addr;      /* Physical address of framebuffer */
    uint64_t virt_addr;      /* Virtual address (if mapped) */
    uint32_t width;          /* Width in pixels */
    uint32_t height;         /* Height in pixels */
    uint32_t pitch;          /* Bytes per scanline */
    uint32_t bpp;            /* Bits per pixel */
    uint32_t red_mask;       /* Red bit mask */
    uint32_t green_mask;     /* Green bit mask */
    uint32_t blue_mask;      /* Blue bit mask */
    uint32_t reserved_mask;  /* Reserved bit mask */
} boot_fb_info_t;

/* Main boot info structure passed from bootloader to kernel */
typedef struct {
    uint32_t magic;          /* BOOT_INFO_MAGIC */
    uint32_t version;        /* BOOT_INFO_VERSION */
    uint32_t size;           /* Size of this structure */

    /* Memory map */
    boot_mmap_entry_t *mmap_entries;
    uint64_t mmap_count;
    uint64_t mmap_entry_size;

    /* Framebuffer */
    boot_fb_info_t fb;

    /* ACPI RSDP physical address (0 if not available) */
    uint64_t acpi_rsdp_phys;

    /* Kernel command line (physical address of null-terminated string, 0 if none) */
    uint64_t cmdline_phys;

    /* Bootloader type: 0 = BIOS, 1 = UEFI */
    uint8_t bootloader_type;
    uint8_t secure_boot_verified;
    uint8_t measured_boot;
    uint8_t boot_mode;       /* 0=normal, 1=safe_mode, 2=recovery, 3=prev_kernel */
    uint8_t reserved[4];     /* Padding to 64-bit alignment */

    /* Initial RAM disk (physical address and byte size) */
    uint64_t initrd_phys;
    uint64_t initrd_size;

    /* Measured boot SHA-256 digest of kernel + initrd */
    uint8_t pcr_boot_hash[32];

    /* UEFI boot disk GPT disk_guid (valid=1 only when unambiguously identified) */
    uint8_t boot_disk_guid[16];
    uint8_t boot_disk_guid_valid;
    uint8_t boot_disk_pad[7];
} boot_info_t;

extern boot_info_t *g_boot_info;

boot_info_t *boot_info_get(void);
void boot_info_set(boot_info_t *info);

/* Memory type constants (UEFI spec) */
#define EFI_MEMORY_TYPE_RESERVED     0
#define EFI_MEMORY_TYPE_LOADER_CODE  1
#define EFI_MEMORY_TYPE_LOADER_DATA  2
#define EFI_MEMORY_TYPE_BOOT_CODE    3
#define EFI_MEMORY_TYPE_BOOT_DATA    4
#define EFI_MEMORY_TYPE_RUNTIME_CODE 5
#define EFI_MEMORY_TYPE_RUNTIME_DATA 6
#define EFI_MEMORY_TYPE_CONVENTIONAL 7
#define EFI_MEMORY_TYPE_UNUSABLE     8
#define EFI_MEMORY_TYPE_ACPI_RECLAIM 9
#define EFI_MEMORY_TYPE_ACPI_NVS    10
#define EFI_MEMORY_TYPE_MMIO        11
#define EFI_MEMORY_TYPE_MMIO_PORT   12
#define EFI_MEMORY_TYPE_PAL_CODE    13
#define EFI_MEMORY_TYPE_MAX         14

/* Convert UEFI memory type to string */
static inline const char *efi_mem_type_str(uint32_t type) {
    static const char *names[] = {
        "Reserved", "LoaderCode", "LoaderData", "BootCode", "BootData",
        "RuntimeCode", "RuntimeData", "Conventional", "Unusable",
        "ACPIReclaim", "ACPINVS", "MMIO", "MMIOPort", "PALCode"
    };
    if (type < EFI_MEMORY_TYPE_MAX) return names[type];
    return "Unknown";
}

#endif