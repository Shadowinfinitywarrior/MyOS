#include "install_maint.h"
#include "../lib/crypto.h"
#include "../lib/string.h"

static inst_step_t g_inst_step = INST_STEP_WELCOME;
static int g_live_usb = 0;
static pkg_dep_node_t g_pkgs[IM_MAX_PKGS];
static uint32_t g_last_backup_snap = 0;
static int g_factory_reset_done = 0;
static int g_crash_optin = 0;

void im_init(void) {
    g_inst_step = INST_STEP_WELCOME;
    g_live_usb = 0;
    memset(g_pkgs, 0, sizeof(g_pkgs));
    g_last_backup_snap = 0;
    g_factory_reset_done = 0;
    g_crash_optin = 0;
}

inst_step_t im_installer_step(int advance) {
    if (advance && g_inst_step < INST_STEP_DONE) {
        g_inst_step = (inst_step_t)(g_inst_step + 1);
    }
    return g_inst_step;
}

void im_set_live_usb(int active) { g_live_usb = active ? 1 : 0; }
int  im_is_live_usb(void) { return g_live_usb; }

int im_pkg_add(const char *name, int dep_idx) {
    if (!name) return -1;
    for (int i = 0; i < IM_MAX_PKGS; i++) {
        if (!g_pkgs[i].used) {
            g_pkgs[i].used = 1;
            g_pkgs[i].installed = 0;
            strncpy(g_pkgs[i].name, name, 23);
            g_pkgs[i].dep_idx = dep_idx;
            return i;
        }
    }
    return -1;
}

static int install_rec(int idx, int depth) {
    if (idx < 0 || idx >= IM_MAX_PKGS || !g_pkgs[idx].used || depth > IM_MAX_PKGS) return -1;
    if (g_pkgs[idx].installed) return 0;
    if (g_pkgs[idx].dep_idx >= 0) {
        if (install_rec(g_pkgs[idx].dep_idx, depth + 1) != 0) return -1;
    }
    g_pkgs[idx].installed = 1;
    return 0;
}

int im_pkg_install_with_deps(int pkg_idx) {
    return install_rec(pkg_idx, 0);
}

int im_pkg_is_installed(int pkg_idx) {
    if (pkg_idx < 0 || pkg_idx >= IM_MAX_PKGS || !g_pkgs[pkg_idx].used) return 0;
    return g_pkgs[pkg_idx].installed;
}

int im_ota_verify_signed(const uint8_t *manifest, size_t len,
                         const uint8_t *key, size_t key_len, const uint8_t mac[32]) {
    if (!manifest || !key || !mac || len == 0 || key_len == 0) return -1;
    uint8_t out[32];
    hmac_sha256(key, key_len, manifest, len, out);
    return crypto_consttime_eq(out, mac, 32) ? 0 : -1;
}

void im_ab_init(ab_boot_meta_t *ab) {
    if (!ab) return;
    memset(ab, 0, sizeof(*ab));
    ab->active_slot = 0;
    ab->successful[0] = 1;
    ab->tries_left[0] = 3;
}

int im_ab_stage_update(ab_boot_meta_t *ab) {
    if (!ab) return -1;
    uint8_t next = (uint8_t)(ab->active_slot ^ 1U);
    ab->active_slot = next;
    ab->successful[next] = 0;
    ab->tries_left[next] = 2;
    return next;
}

int im_ab_boot_tick(ab_boot_meta_t *ab) {
    if (!ab) return -1;
    uint8_t s = ab->active_slot;
    if (ab->successful[s]) return s;
    if (ab->tries_left[s] > 0) {
        ab->tries_left[s]--;
        return s;
    }
    /* Rollback to previous good slot */
    ab->active_slot = (uint8_t)(s ^ 1U);
    return ab->active_slot;
}

void im_ab_mark_good(ab_boot_meta_t *ab) {
    if (!ab) return;
    ab->successful[ab->active_slot] = 1;
}

int im_fw_stage_update(fw_esrt_entry_t *esrt, uint32_t new_ver) {
    if (!esrt || new_ver < esrt->lowest_supported || new_ver <= esrt->fw_version) return -1;
    esrt->staged_version = new_ver;
    esrt->update_pending = 1;
    return 0;
}

int im_backup_create(uint32_t snap_id, uint64_t bytes) {
    if (bytes == 0) return -1;
    g_last_backup_snap = snap_id;
    return 0;
}

int im_factory_reset(int wipe_user_data) {
    if (!wipe_user_data) return -1;
    g_factory_reset_done = 1;
    (void)g_last_backup_snap;
    return g_factory_reset_done ? 0 : -1;
}

void im_crash_report_set_optin(int optin) { g_crash_optin = optin ? 1 : 0; }

int im_crash_report_submit(const char *summary, char *out_scrubbed, size_t cap) {
    if (!g_crash_optin || !summary || !out_scrubbed || cap == 0) return -1;
    strncpy(out_scrubbed, summary, cap - 1);
    out_scrubbed[cap - 1] = '\0';
    return 0;
}
