#include "adv_platform.h"
#include "../include/errno.h"
#include "../lib/string.h"

static vmx_vcpu_t      g_vcpus[VM_MAX_VCPUS];
static container_ctx_t g_ctrs[CTR_MAX];
static mdm_policy_t    g_mdm;

void adv_platform_init(void) {
    memset(g_vcpus, 0, sizeof(g_vcpus));
    memset(g_ctrs, 0, sizeof(g_ctrs));
    memset(&g_mdm, 0, sizeof(g_mdm));
    g_mdm.allow_usb_storage = 1;
}

int vmx_vcpu_create(uint64_t rip, uint64_t rsp, uint64_t ept_root) {
    for (int i = 0; i < VM_MAX_VCPUS; i++) {
        if (!g_vcpus[i].used) {
            memset(&g_vcpus[i], 0, sizeof(vmx_vcpu_t));
            g_vcpus[i].used = 1;
            g_vcpus[i].vcpu_id = (uint32_t)i;
            g_vcpus[i].guest_rip = rip;
            g_vcpus[i].guest_rsp = rsp;
            g_vcpus[i].ept_root = ept_root;
            g_vcpus[i].running = 1;
            return i;
        }
    }
    return -ENOSPC;
}

int vmx_vcpu_vmexit(int vcpu_idx, uint32_t reason) {
    if (vcpu_idx < 0 || vcpu_idx >= VM_MAX_VCPUS || !g_vcpus[vcpu_idx].used) return -EINVAL;
    g_vcpus[vcpu_idx].exit_reason = reason;
    g_vcpus[vcpu_idx].exit_count++;
    return 0;
}

const vmx_vcpu_t *vmx_vcpu_get(int vcpu_idx) {
    if (vcpu_idx < 0 || vcpu_idx >= VM_MAX_VCPUS || !g_vcpus[vcpu_idx].used) return NULL;
    return &g_vcpus[vcpu_idx];
}

int ctr_create(const char *name, uint32_t ns_mask, uint64_t mem_limit, uint8_t cpu_pct) {
    if (!name) return -EINVAL;
    for (int i = 0; i < CTR_MAX; i++) {
        if (!g_ctrs[i].used) {
            memset(&g_ctrs[i], 0, sizeof(container_ctx_t));
            g_ctrs[i].used = 1;
            strncpy(g_ctrs[i].name, name, sizeof(g_ctrs[i].name) - 1);
            g_ctrs[i].ns_mask = ns_mask;
            g_ctrs[i].mem_limit = mem_limit;
            g_ctrs[i].cpu_pct_limit = cpu_pct ? cpu_pct : 100U;
            return i;
        }
    }
    return -ENOSPC;
}

int ctr_alloc_mem(int ctr_idx, uint64_t bytes) {
    if (ctr_idx < 0 || ctr_idx >= CTR_MAX || !g_ctrs[ctr_idx].used) return -EINVAL;
    container_ctx_t *c = &g_ctrs[ctr_idx];
    if (c->mem_limit && c->mem_used + bytes > c->mem_limit) return -ENOMEM;
    c->mem_used += bytes;
    return 0;
}

const container_ctx_t *ctr_get(int ctr_idx) {
    if (ctr_idx < 0 || ctr_idx >= CTR_MAX || !g_ctrs[ctr_idx].used) return NULL;
    return &g_ctrs[ctr_idx];
}

int compat_detect_binary(const uint8_t *hdr, size_t len) {
    if (!hdr || len < 4) return COMPAT_FMT_UNKNOWN;
    if (hdr[0] == 0x7F && hdr[1] == 'E' && hdr[2] == 'L' && hdr[3] == 'F') {
        return COMPAT_FMT_LINUX_ELF;
    }
    if (hdr[0] == 'M' && hdr[1] == 'Z') {
        return COMPAT_FMT_WIN_PE;
    }
    return COMPAT_FMT_UNKNOWN;
}

long compat_linux_syscall_map(uint64_t linux_nr) {
    /* Map Linux x86_64 syscall numbers to MyOS internal syscall IDs */
    switch (linux_nr) {
        case 0:  return 3;  /* sys_read */
        case 1:  return 4;  /* sys_write */
        case 2:  return 5;  /* sys_open */
        case 3:  return 6;  /* sys_close */
        case 60: return 1;  /* sys_exit */
        default: return -ENOSYS;
    }
}

int rfb_init_session(rfb_session_t *s, uint16_t w, uint16_t h, uint8_t bpp) {
    if (!s || !w || !h || (bpp != 16 && bpp != 32)) return -1;
    memset(s, 0, sizeof(*s));
    s->connected = 1;
    s->width = w;
    s->height = h;
    s->bpp = bpp;
    return 0;
}

int rfb_encode_raw_rect(rfb_session_t *s, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                        const uint8_t *pixels, uint8_t *out, size_t cap) {
    if (!s || !s->connected || !pixels || !out) return -1;
    size_t pix_bytes = (size_t)w * h * (s->bpp / 8U);
    if (cap < 12U + pix_bytes) return -1;
    out[0] = (uint8_t)(x >> 8); out[1] = (uint8_t)(x & 0xFFU);
    out[2] = (uint8_t)(y >> 8); out[3] = (uint8_t)(y & 0xFFU);
    out[4] = (uint8_t)(w >> 8); out[5] = (uint8_t)(w & 0xFFU);
    out[6] = (uint8_t)(h >> 8); out[7] = (uint8_t)(h & 0xFFU);
    /* Raw encoding = 0 */
    out[8] = 0; out[9] = 0; out[10] = 0; out[11] = 0;
    memcpy(out + 12, pixels, pix_bytes);
    s->frames_sent++;
    return (int)(12U + pix_bytes);
}

int ssh_parse_banner(const char *banner) {
    if (!banner) return -1;
    return (strncmp(banner, "SSH-2.0-", 8) == 0) ? 0 : -1;
}

int mdm_enroll(const char *org_id, uint8_t req_enc, uint8_t min_pw, uint8_t allow_usb) {
    if (!org_id || !org_id[0]) return -1;
    g_mdm.enrolled = 1;
    strncpy(g_mdm.org_id, org_id, sizeof(g_mdm.org_id) - 1);
    g_mdm.require_disk_enc = req_enc ? 1U : 0U;
    g_mdm.min_pass_len = min_pw;
    g_mdm.allow_usb_storage = allow_usb ? 1U : 0U;
    g_mdm.remote_wiped = 0;
    return 0;
}

int mdm_check_compliance(int disk_encrypted, uint8_t pw_len) {
    if (!g_mdm.enrolled) return 0;
    if (g_mdm.require_disk_enc && !disk_encrypted) return -EACCES;
    if (pw_len < g_mdm.min_pass_len) return -EACCES;
    return 0;
}

void mdm_remote_wipe(void) {
    g_mdm.remote_wiped = 1;
}

const mdm_policy_t *mdm_get_policy(void) {
    return &g_mdm;
}
