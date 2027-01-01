#ifndef SECURITY_H
#define SECURITY_H

#include "../include/types.h"
#include "../include/system.h"

#define CR4_UMIP (1UL << 11)
#define CR4_SMEP (1UL << 20)
#define CR4_SMAP (1UL << 21)
#define CR4_CET  (1UL << 23)

#define MSR_EFER          0xC0000080
#define EFER_NXE          (1ULL << 11)
#define MSR_IA32_SPEC_CTRL 0x00000048
#define MSR_IA32_PRED_CMD  0x00000049
#define SPEC_CTRL_IBRS    (1ULL << 0)
#define SPEC_CTRL_STIBP   (1ULL << 1)
#define SPEC_CTRL_SSBD    (1ULL << 2)
#define PRED_CMD_IBPB     (1ULL << 0)

void cpu_enable_security(void);
void security_spectre_barrier(void);
int copy_from_user(void *dst, const void *user_src, size_t len);
int copy_to_user(void *user_dst, const void *src, size_t len);
int is_user_range(const void *addr, size_t len);

void stack_protector_init(void);

#endif
