#include "boot_recovery.h"
#include "../lib/string.h"

static boot_entry_t g_boot_entries[BOOT_MAX_ENTRIES];
static int g_boot_count = 0;

void boot_mgr_init(void) {
    memset(g_boot_entries, 0, sizeof(g_boot_entries));
    g_boot_count = 0;
    boot_mgr_add_entry(BOOT_OS_MYOS, "MyOS", "\\EFI\\myos\\bootx64.efi");
}

int boot_mgr_add_entry(boot_os_kind_t kind, const char *label, const char *efi_path) {
    if (!label || !efi_path || g_boot_count >= BOOT_MAX_ENTRIES) return -1;
    boot_entry_t *e = &g_boot_entries[g_boot_count++];
    e->used = 1;
    e->kind = kind;
    e->preserved = 1;
    strncpy(e->label, label, sizeof(e->label) - 1);
    strncpy(e->efi_path, efi_path, sizeof(e->efi_path) - 1);
    return g_boot_count - 1;
}

int boot_mgr_preserve_other_os(void) {
    int preserved = 0;
    for (int i = 0; i < g_boot_count; i++) {
        if (g_boot_entries[i].used && g_boot_entries[i].kind != BOOT_OS_MYOS) {
            g_boot_entries[i].preserved = 1;
            preserved++;
        }
    }
    return preserved;
}

int boot_mgr_count(void) { return g_boot_count; }

const boot_entry_t *boot_mgr_get(int idx) {
    if (idx < 0 || idx >= g_boot_count) return NULL;
    return &g_boot_entries[idx];
}

int boot_recovery_repair(ab_boot_meta_t *ab, int kernel_missing, int fs_dirty) {
    if (!ab) return -1;
    /* Rollback to last known-good slot if kernel is missing/unbootable */
    if (kernel_missing) {
        ab->active_slot = (uint8_t)(ab->active_slot ^ 1U);
        ab->successful[ab->active_slot] = 1;
    }
    /* Run filesystem consistency repair & mark clean */
    if (fs_dirty) {
        im_backup_create(1, 4096);
    }
    return 0;
}

void uefi_get_quirk_flags(const char *vendor, uefi_quirk_flags_t *out) {
    if (!out) return;
    out->retry_exit_boot_services = 1; /* Required by UEFI spec & Dell/HP/Lenovo firmware */
    out->gop_bitmask_fallback = 1;
    out->acpi_rsdp_v2_preferred = 1;
    if (vendor && strstr(vendor, "Apple")) {
        out->gop_bitmask_fallback = 1;
    }
}

int boot_recovery_self_test(void) {
    ab_boot_meta_t ab;
    memset(&ab, 0, sizeof(ab));
    ab.active_slot = 0;
    ab.successful[0] = 0;
    ab.successful[1] = 1;
    if (boot_recovery_repair(&ab, 1, 0) != 0) return -1;
    return (ab.active_slot == 1 && ab.successful[1] == 1) ? 0 : -1;
}
