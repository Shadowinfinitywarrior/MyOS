#include "security.h"
#include "../lib/printf.h"
#include "../lib/string.h"

#define USER_ADDR_MIN 0x40000000ULL
#define USER_ADDR_MAX 0xFFFF800000000000ULL

static void do_cpuid(uint32_t leaf, uint32_t subleaf, uint32_t *eax, uint32_t *ebx, uint32_t *ecx, uint32_t *edx) {
    __asm__ volatile("cpuid"
                     : "=a"(*eax), "=b"(*ebx), "=c"(*ecx), "=d"(*edx)
                     : "a"(leaf), "c"(subleaf));
}

static uint64_t read_msr(uint32_t msr) {
    uint32_t low, high;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
    return ((uint64_t)high << 32) | low;
}

static void write_msr(uint32_t msr, uint64_t val) {
    __asm__ volatile("wrmsr" : : "a"((uint32_t)val), "d"((uint32_t)(val >> 32)), "c"(msr));
}

int is_user_range(const void *addr, size_t len) {
    uintptr_t a = (uintptr_t)addr;
    if (len == 0) return 1;
    if (a < USER_ADDR_MIN || a >= USER_ADDR_MAX) return 0;
    uintptr_t end = a + len;
    return (end > a && end <= USER_ADDR_MAX);
}

static int g_has_ibpb = 0;
static int g_has_md_clear = 0;

void security_spectre_barrier(void) {
    if (g_has_ibpb) {
        write_msr(MSR_IA32_PRED_CMD, PRED_CMD_IBPB);
    }
    if (g_has_md_clear) {
        uint16_t ds_sel = 0x10;
        __asm__ volatile("verw %0" : : "m"(ds_sel) : "cc");
    }
    __asm__ volatile("lfence" ::: "memory");
}

void cpu_enable_security(void) {
    uint64_t cr4;
    __asm__ volatile("movq %%cr4, %0" : "=r"(cr4));

    uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
    do_cpuid(7, 0, &eax, &ebx, &ecx, &edx);

    /* CPUID.(EAX=7,ECX=0):EBX bit 7 = SMEP, bit 20 = SMAP. SMAP turns every
     * direct kernel access to a user page into a fault, so the remaining
     * direct writers (the ELF segment loader) are wrapped in stac/clac. */
    if (ebx & (1 << 7)) {
        cr4 |= CR4_SMEP;
    }
    if (ebx & (1 << 20)) {
        cr4 |= CR4_SMAP;
    }
    if (ecx & (1 << 2)) {
        cr4 |= CR4_UMIP;
    }
    if (edx & (1 << 20)) {
        cr4 |= CR4_CET;
    }

    __asm__ volatile("movq %0, %%cr4" :: "r"(cr4) : "memory");

    /* Ensure NX bit in EFER is enabled */
    uint64_t efer = read_msr(MSR_EFER);
    efer |= EFER_NXE;
    write_msr(MSR_EFER, efer);

    /* Spectre / Meltdown hardware controls (IBRS, STIBP, SSBD, IBPB, MD_CLEAR) */
    uint64_t spec_ctrl = 0;
    int has_ibrs = (edx & (1U << 26)) != 0;
    int has_stibp = (edx & (1U << 27)) != 0;
    int has_ssbd = (edx & (1U << 31)) != 0;
    g_has_ibpb = has_ibrs;
    g_has_md_clear = (edx & (1U << 10)) != 0;
    if (has_ibrs || has_stibp || has_ssbd) {
        spec_ctrl = read_msr(MSR_IA32_SPEC_CTRL);
        if (has_ibrs)  spec_ctrl |= SPEC_CTRL_IBRS;
        if (has_stibp) spec_ctrl |= SPEC_CTRL_STIBP;
        if (has_ssbd)  spec_ctrl |= SPEC_CTRL_SSBD;
        write_msr(MSR_IA32_SPEC_CTRL, spec_ctrl);
    }

    kprintf("[SECURITY] CPU security features active: SMEP=%d SMAP=%d UMIP=%d NX=1 CET=%d\n",
            (cr4 & CR4_SMEP) ? 1 : 0,
            (cr4 & CR4_SMAP) ? 1 : 0,
            (cr4 & CR4_UMIP) ? 1 : 0,
            (cr4 & CR4_CET) ? 1 : 0);
    kprintf("[SECURITY] Mitigations: retpoline=1 IBRS=%d STIBP=%d SSBD=%d MD_CLEAR=%d\n",
            has_ibrs, has_stibp, has_ssbd, g_has_md_clear);
}

int copy_from_user(void *dst, const void *user_src, size_t len) {
    if (!dst && len > 0) return -14;
    if (!user_src && len > 0) return -14;
    if (len == 0) return 0;
    if (!is_user_range(user_src, len)) return -14;

    stac();
    memcpy(dst, user_src, len);
    clac();
    return 0;
}

int copy_to_user(void *user_dst, const void *src, size_t len) {
    if (!user_dst && len > 0) return -14;
    if (!src && len > 0) return -14;
    if (len == 0) return 0;
    if (!is_user_range(user_dst, len)) return -14;

    stac();
    memcpy(user_dst, src, len);
    clac();
    return 0;
}
