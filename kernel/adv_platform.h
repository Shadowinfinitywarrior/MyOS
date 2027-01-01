#ifndef ADV_PLATFORM_H
#define ADV_PLATFORM_H

#include "../include/types.h"

/* 1. Virtualization Host (VMX/SVM + EPT) */
#define VM_MAX_VCPUS 8

typedef struct vmx_vcpu {
    uint8_t  used;
    uint8_t  running;
    uint32_t vcpu_id;
    uint64_t guest_rip;
    uint64_t guest_rsp;
    uint64_t ept_root;
    uint32_t exit_reason;
    uint64_t exit_count;
} vmx_vcpu_t;

/* 2. Containers (Namespaces + cgroups) */
#define CTR_MAX 8
#define NS_PID  (1U << 0)
#define NS_NET  (1U << 1)
#define NS_MNT  (1U << 2)
#define NS_UTS  (1U << 3)

typedef struct container_ctx {
    uint8_t  used;
    char     name[24];
    uint32_t ns_mask;
    uint64_t mem_limit;
    uint64_t mem_used;
    uint8_t  cpu_pct_limit;
} container_ctx_t;

/* 3. Linux / Windows Compatibility Layer */
#define COMPAT_FMT_UNKNOWN 0
#define COMPAT_FMT_LINUX_ELF 1
#define COMPAT_FMT_WIN_PE    2

/* 4. Remote Desktop (RFB/VNC) & Remote Shell (SSH) */
typedef struct rfb_session {
    uint8_t  connected;
    uint16_t width;
    uint16_t height;
    uint8_t  bpp;
    uint32_t frames_sent;
} rfb_session_t;

/* 5. Organization Device Management (MDM) */
typedef struct mdm_policy {
    uint8_t enrolled;
    char    org_id[32];
    uint8_t require_disk_enc;
    uint8_t min_pass_len;
    uint8_t allow_usb_storage;
    uint8_t remote_wiped;
} mdm_policy_t;

void adv_platform_init(void);

int  vmx_vcpu_create(uint64_t rip, uint64_t rsp, uint64_t ept_root);
int  vmx_vcpu_vmexit(int vcpu_idx, uint32_t reason);
const vmx_vcpu_t *vmx_vcpu_get(int vcpu_idx);

int  ctr_create(const char *name, uint32_t ns_mask, uint64_t mem_limit, uint8_t cpu_pct);
int  ctr_alloc_mem(int ctr_idx, uint64_t bytes);
const container_ctx_t *ctr_get(int ctr_idx);

int  compat_detect_binary(const uint8_t *hdr, size_t len);
long compat_linux_syscall_map(uint64_t linux_nr);

int  rfb_init_session(rfb_session_t *s, uint16_t w, uint16_t h, uint8_t bpp);
int  rfb_encode_raw_rect(rfb_session_t *s, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                         const uint8_t *pixels, uint8_t *out, size_t cap);
int  ssh_parse_banner(const char *banner);

int  mdm_enroll(const char *org_id, uint8_t req_enc, uint8_t min_pw, uint8_t allow_usb);
int  mdm_check_compliance(int disk_encrypted, uint8_t pw_len);
void mdm_remote_wipe(void);
const mdm_policy_t *mdm_get_policy(void);

#endif
