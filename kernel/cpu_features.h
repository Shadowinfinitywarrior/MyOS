#ifndef MYOS_CPU_FEATURES_H
#define MYOS_CPU_FEATURES_H

#include "../include/types.h"

extern uint32_t g_xsave_enabled;

void cpu_fpu_avx_init(void);
void mce_init(void);
void mce_handle_exception(uint64_t rip);
uint32_t cpu_microcode_revision(void);
int cpu_apply_microcode(const void *ucode, size_t len);
void cpuidle_init(void);
void cpuidle_enter(uint32_t cstate_hint);
void cpufreq_init(void);
int cpufreq_set_pstate(uint8_t ratio);
uint32_t cpufreq_get_mhz(void);

#endif
