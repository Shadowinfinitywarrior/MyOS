#ifndef BOOT_RECOVERY_H
#define BOOT_RECOVERY_H

#include "../include/types.h"
#include "install_maint.h"

#define BOOT_MAX_ENTRIES 8

typedef enum {
    BOOT_OS_MYOS = 0,
    BOOT_OS_LINUX,
    BOOT_OS_WINDOWS,
    BOOT_OS_OTHER_EFI
} boot_os_kind_t;

typedef struct boot_entry {
    uint8_t        used;
    boot_os_kind_t kind;
    char           label[32];
    char           efi_path[64];
    uint8_t        preserved;
} boot_entry_t;

typedef struct uefi_quirk_flags {
    uint8_t retry_exit_boot_services;
    uint8_t gop_bitmask_fallback;
    uint8_t acpi_rsdp_v2_preferred;
} uefi_quirk_flags_t;

void boot_mgr_init(void);
int  boot_mgr_add_entry(boot_os_kind_t kind, const char *label, const char *efi_path);
int  boot_mgr_preserve_other_os(void);
int  boot_mgr_count(void);
const boot_entry_t *boot_mgr_get(int idx);

int  boot_recovery_repair(ab_boot_meta_t *ab, int kernel_missing, int fs_dirty);
void uefi_get_quirk_flags(const char *vendor, uefi_quirk_flags_t *out);

#endif
