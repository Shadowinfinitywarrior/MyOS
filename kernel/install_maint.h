#ifndef INSTALL_MAINT_H
#define INSTALL_MAINT_H

#include "../include/types.h"

#define IM_MAX_PKGS 16

typedef enum {
    INST_STEP_WELCOME = 0,
    INST_STEP_PARTITION,
    INST_STEP_FORMAT,
    INST_STEP_COPY,
    INST_STEP_BOOTLOADER,
    INST_STEP_DONE
} inst_step_t;

typedef struct pkg_dep_node {
    uint8_t used;
    uint8_t installed;
    char    name[24];
    int     dep_idx; /* -1 if none */
} pkg_dep_node_t;

typedef struct ab_boot_meta {
    uint8_t active_slot;   /* 0=A, 1=B */
    uint8_t tries_left[2];
    uint8_t successful[2];
} ab_boot_meta_t;

typedef struct fw_esrt_entry {
    uint32_t fw_version;
    uint32_t lowest_supported;
    uint32_t staged_version;
    uint8_t  update_pending;
} fw_esrt_entry_t;

void        im_init(void);
inst_step_t im_installer_step(int advance);
void        im_set_live_usb(int active);
int         im_is_live_usb(void);

int  im_pkg_add(const char *name, int dep_idx);
int  im_pkg_install_with_deps(int pkg_idx);
int  im_pkg_is_installed(int pkg_idx);

int  im_ota_verify_signed(const uint8_t *manifest, size_t len,
                          const uint8_t *key, size_t key_len, const uint8_t mac[32]);
void im_ab_init(ab_boot_meta_t *ab);
int  im_ab_stage_update(ab_boot_meta_t *ab);
int  im_ab_boot_tick(ab_boot_meta_t *ab);
void im_ab_mark_good(ab_boot_meta_t *ab);

int  im_fw_stage_update(fw_esrt_entry_t *esrt, uint32_t new_ver);
int  im_backup_create(uint32_t snap_id, uint64_t bytes);
int  im_factory_reset(int wipe_user_data);
void im_crash_report_set_optin(int optin);
int  im_crash_report_submit(const char *summary, char *out_scrubbed, size_t cap);

#endif
