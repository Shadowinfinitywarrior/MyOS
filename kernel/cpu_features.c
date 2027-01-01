#include "cpu_features.h"
#include "../lib/printf.h"

#define MSR_IA32_BIOS_UPDT_TRIG 0x00000079
#define MSR_IA32_BIOS_SIGN_ID   0x0000008B
#define MSR_IA32_MCG_CAP        0x00000179
#define MSR_IA32_MCG_STATUS     0x0000017A
#define MSR_IA32_PERF_STATUS    0x00000198
#define MSR_IA32_PERF_CTL       0x00000199
#define MSR_IA32_MC0_CTL        0x00000400

uint32_t g_xsave_enabled = 0;

static int g_has_mwait = 0;
static int g_has_eist = 0;
static int g_has_mce = 0;
static uint32_t g_mce_banks = 0;
static uint32_t g_base_mhz = 0;

static inline void cpuid_ex(uint32_t leaf, uint32_t sub,
                            uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) {
    __asm__ volatile("cpuid"
                     : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d)
                     : "a"(leaf), "c"(sub));
}

static inline uint64_t rdmsr64(uint32_t msr) {
    uint32_t lo = 0, hi = 0;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

static inline void wrmsr64(uint32_t msr, uint64_t val) {
    __asm__ volatile("wrmsr"
                     :
                     : "a"((uint32_t)val), "d"((uint32_t)(val >> 32)), "c"(msr));
}

void cpu_fpu_avx_init(void) {
    uint64_t cr0 = 0, cr4 = 0;
    __asm__ volatile("movq %%cr0, %0" : "=r"(cr0));
    cr0 &= ~(1ULL << 2); /* Clear EM */
    cr0 |= (1ULL << 1);  /* Set MP */
    cr0 |= (1ULL << 5);  /* Set NE */
    __asm__ volatile("movq %0, %%cr0" :: "r"(cr0) : "memory");

    __asm__ volatile("movq %%cr4, %0" : "=r"(cr4));
    cr4 |= (1ULL << 9) | (1ULL << 10); /* OSFXSR | OSXMMEXCPT */

    uint32_t a = 0, b = 0, c = 0, d = 0;
    cpuid_ex(1, 0, &a, &b, &c, &d);
    int has_xsave = (c & (1U << 26)) != 0;
    int has_avx   = (c & (1U << 28)) != 0;

    if (has_xsave) {
        cr4 |= (1ULL << 18); /* OSXSAVE */
        __asm__ volatile("movq %0, %%cr4" :: "r"(cr4) : "memory");
        uint64_t xcr0 = 0x3ULL; /* x87 + SSE */
        if (has_avx) xcr0 |= 0x4ULL; /* AVX YMM */
        __asm__ volatile("xsetbv"
                         :
                         : "c"(0), "a"((uint32_t)xcr0), "d"((uint32_t)(xcr0 >> 32)));
        g_xsave_enabled = 1;
    } else {
        __asm__ volatile("movq %0, %%cr4" :: "r"(cr4) : "memory");
        g_xsave_enabled = 0;
    }
    __asm__ volatile("fninit");
    kprintf("[CPU] FPU/SSE/AVX active: xsave=%u avx=%d\n",
            g_xsave_enabled, has_avx);
}

void mce_init(void) {
    uint32_t a = 0, b = 0, c = 0, d = 0;
    cpuid_ex(1, 0, &a, &b, &c, &d);
    g_has_mce = ((d & (1U << 7)) != 0) && ((d & (1U << 14)) != 0);
    if (!g_has_mce) {
        kprintf("[MCE] Machine-check architecture not reported by CPUID\n");
        return;
    }
    uint64_t cap = rdmsr64(MSR_IA32_MCG_CAP);
    g_mce_banks = (uint32_t)(cap & 0xFFU);
    if (g_mce_banks > 32) g_mce_banks = 32;

    for (uint32_t i = 0; i < g_mce_banks; i++) {
        wrmsr64(MSR_IA32_MC0_CTL + i * 4U, ~0ULL);
        wrmsr64(MSR_IA32_MC0_CTL + i * 4U + 1U, 0ULL); /* clear MCi_STATUS */
    }
    uint64_t cr4 = 0;
    __asm__ volatile("movq %%cr4, %0" : "=r"(cr4));
    cr4 |= (1ULL << 6); /* CR4.MCE */
    __asm__ volatile("movq %0, %%cr4" :: "r"(cr4) : "memory");
    kprintf("[MCE] Machine-check enabled (%u banks)\n", g_mce_banks);
}

void mce_handle_exception(uint64_t rip) {
    if (!g_has_mce) {
        kprintf("[MCE] #MC at rip=0x%lx (MCA disabled)\n", (unsigned long)rip);
        return;
    }
    uint64_t mcg_status = rdmsr64(MSR_IA32_MCG_STATUS);
    kprintf("[MCE] Machine-Check Exception rip=0x%lx MCG_STATUS=0x%lx\n",
            (unsigned long)rip, (unsigned long)mcg_status);
    for (uint32_t i = 0; i < g_mce_banks; i++) {
        uint64_t st = rdmsr64(MSR_IA32_MC0_CTL + i * 4U + 1U);
        if (st & (1ULL << 63)) { /* VAL bit */
            uint64_t addr = (st & (1ULL << 58)) ? rdmsr64(MSR_IA32_MC0_CTL + i * 4U + 2U) : 0;
            kprintf("[MCE] Bank %u: STATUS=0x%lx ADDR=0x%lx\n",
                    i, (unsigned long)st, (unsigned long)addr);
            wrmsr64(MSR_IA32_MC0_CTL + i * 4U + 1U, 0ULL);
        }
    }
    wrmsr64(MSR_IA32_MCG_STATUS, 0ULL);
}

uint32_t cpu_microcode_revision(void) {
    wrmsr64(MSR_IA32_BIOS_SIGN_ID, 0ULL);
    uint32_t a = 0, b = 0, c = 0, d = 0;
    cpuid_ex(1, 0, &a, &b, &c, &d);
    uint64_t sig = rdmsr64(MSR_IA32_BIOS_SIGN_ID);
    uint32_t rev = (uint32_t)(sig >> 32);
    kprintf("[UCODE] CPU microcode revision=0x%x\n", rev);
    return rev;
}

int cpu_apply_microcode(const void *ucode, size_t len) {
    if (!ucode || len < 48) return -22;
    /* Intel SDM microcode payload starts 48 bytes into the update blob. */
    uint64_t payload_addr = (uint64_t)(uintptr_t)ucode + 48ULL;
    wrmsr64(MSR_IA32_BIOS_UPDT_TRIG, payload_addr);
    cpu_microcode_revision();
    return 0;
}

void cpuidle_init(void) {
    uint32_t a = 0, b = 0, c = 0, d = 0;
    cpuid_ex(1, 0, &a, &b, &c, &d);
    g_has_mwait = (c & (1U << 3)) != 0;
    if (g_has_mwait) {
        cpuid_ex(5, 0, &a, &b, &c, &d);
        kprintf("[CPUIDLE] MONITOR/MWAIT active (cstates=0x%x)\n", d);
    } else {
        kprintf("[CPUIDLE] Using HLT idle state\n");
    }
}

void cpuidle_enter(uint32_t cstate_hint) {
    if (g_has_mwait) {
        static volatile uint64_t mwait_dummy = 0;
        __asm__ volatile("monitor" :: "a"(&mwait_dummy), "c"(0), "d"(0) : "memory");
        __asm__ volatile("mwait" :: "a"(cstate_hint), "c"(0) : "memory");
    } else {
        (void)cstate_hint;
        __asm__ volatile("hlt");
    }
}

void cpufreq_init(void) {
    uint32_t a = 0, b = 0, c = 0, d = 0;
    cpuid_ex(1, 0, &a, &b, &c, &d);
    g_has_eist = (c & (1U << 7)) != 0;

    uint32_t max_leaf = 0;
    cpuid_ex(0, 0, &max_leaf, &b, &c, &d);
    if (max_leaf >= 0x16) {
        cpuid_ex(0x16, 0, &a, &b, &c, &d);
        g_base_mhz = a & 0xFFFFU;
    }
    if (g_base_mhz == 0) g_base_mhz = 2000;
    kprintf("[CPUFREQ] EIST=%d base_mhz=%u\n", g_has_eist, g_base_mhz);
}

int cpufreq_set_pstate(uint8_t ratio) {
    if (!g_has_eist) return -1;
    uint64_t ctl = rdmsr64(MSR_IA32_PERF_CTL);
    ctl = (ctl & ~0xFFFFULL) | ((uint64_t)ratio << 8);
    wrmsr64(MSR_IA32_PERF_CTL, ctl);
    return 0;
}

uint32_t cpufreq_get_mhz(void) {
    if (!g_has_eist) return g_base_mhz;
    uint64_t st = rdmsr64(MSR_IA32_PERF_STATUS);
    uint32_t ratio = (uint32_t)((st >> 8) & 0xFFU);
    return ratio ? (ratio * 100U) : g_base_mhz;
}
