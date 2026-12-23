#include "../lib/printf.h"
#include "../include/system.h"
#include "smp.h"
#include "apic.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

#define MSR_EFER            0xC0000080
#define MSR_STAR            0xC0000081
#define MSR_LSTAR           0xC0000082
#define MSR_FMASK           0xC0000084
#define MSR_GS_BASE         0xC0000101
#define MSR_KERNEL_GS_BASE  0xC0000102

#define EFER_SCE            (1ULL << 0)
#define EFER_NXE            (1ULL << 11)
#define CR4_SMEP            (1UL << 20)
#define CR4_SMAP            (1UL << 21)

extern void serial_printf(const char *fmt, ...);

/* SYSCALL entry point (context_switch.asm). */
extern void syscall_entry64(void);

#include "spinlock.h"

/* Per-CPU SYSCALL data.  syscall_cpu[cpu][0] = kernel stack top (written by
 * the scheduler on that CPU); [1..4] = entry scratch filled by
 * syscall_entry64.  The entry prologue is serialized by syscall_entry_lock
 * because the APIC-id discovery (CPUID) clobbers registers whose user values
 * must be stashed first; GS-relative addressing is not reliable in this
 * kernel, so a fixed lock + absolute cells are used instead. */
uint64_t syscall_cpu[MAX_CPUS][8] __attribute__((aligned(16)));
spinlock_t syscall_entry_lock = SPINLOCK_INIT;
uint64_t syscall_entry_stash[8];

void syscall_set_kernel_stack(uintptr_t stack_top) {
    uint32_t cpu = apic_get_id();
    if (cpu >= MAX_CPUS) cpu = 0;
    syscall_cpu[cpu][0] = stack_top;
}

static inline void wrmsr(uint32_t msr, uint64_t value) {
    uint32_t lo = (uint32_t)value;
    uint32_t hi = (uint32_t)(value >> 32);
    __asm__ __volatile__("wrmsr" : : "c"(msr), "a"(lo), "d"(hi));
}

static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ __volatile__("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

void syscall_init_64(void) {
    /* Phase 2.4 CPU feature gating: never set an unsupported EFER/CR4 bit or
     * the write itself #GPs (e.g. qemu64 has no SMEP). Detect via CPUID. */
    uint32_t feat_edx = 0, feat_ebx = 0;
    {
        uint32_t a, b, c, d;
        __asm__ __volatile__("cpuid"
                             : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                             : "a"(0x80000001), "c"(0));
        feat_edx = d;                       /* bit20 = NX (XD)  */
        __asm__ __volatile__("cpuid"
                             : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                             : "a"(7), "c"(0));
        feat_ebx = b;                       /* bit7 = SMEP, bit20 = SMAP */
    }

    /* SCE always; NXE only when the CPU exposes it. */
    uint64_t efer = rdmsr(MSR_EFER);
    efer |= EFER_SCE;
    if (feat_edx & (1U << 20)) efer |= EFER_NXE;
    wrmsr(MSR_EFER, efer);

    /* SMEP on when supported. SMAP deliberately deferred (Phase 2.5): it
     * requires stac/clac discipline around every user-memory access in the
     * supervisor (copy_from/to_user, status write-back, etc.). */
    uint64_t cr4;
    __asm__ __volatile__("mov %%cr4, %0" : "=r"(cr4));
    if (feat_ebx & (1U << 7)) cr4 |= CR4_SMEP;
    __asm__ __volatile__("mov %0, %%cr4" :: "r"(cr4) : "memory");
    serial_printf("[CPU] NX=%d SMEP=%d SMAP=%d (deferred)\n",
                  (feat_edx >> 20) & 1, (feat_ebx >> 7) & 1,
                  (feat_ebx >> 20) & 1);

    /* STAR[47:32] = kernel CS base (SYSCALL uses CS=0x08, SS=0x10).
     * STAR[63:48] = user CS base (SYSRET computes user CS = base+16, SS = base+8).
     * GDT: user code index 4 (0x20|RPL3 = 0x23), user data index 3 (0x18|RPL3 = 0x1B).
     * For SYSRET: CS = 0x13+16 = 0x23, SS = 0x13+8 = 0x1B. */
    uint64_t star = ((uint64_t)0x13 << 48) | ((uint64_t)0x08 << 32);
    wrmsr(MSR_STAR, star);

    /* SYSCALL entry point */
    wrmsr(MSR_LSTAR, (uint64_t)syscall_entry64);

    /* Mask TF|IF|DF|NT|AC on SYSCALL entry (0x44700) */
    wrmsr(MSR_FMASK, 0x44700);

    /* SWAPGS pairs are not used by this kernel (see note above); the MSR values
     * are still programmed so a future per-CPU GS base works on hardware that
     * honors WRMSR for the active base. */
    wrmsr(MSR_GS_BASE, (uint64_t)syscall_cpu);
    wrmsr(MSR_KERNEL_GS_BASE, 0);

    kprintf("[SYSCALL] SYSCALL/SYSRET configured\n");
}