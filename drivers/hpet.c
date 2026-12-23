#include "hpet.h"
#include "driver.h"
#include "../kernel/acpi.h"
#include "../kernel/paging.h"
#include "../kernel/timer.h"
#include "../lib/printf.h"

#define HPET_REG_CAPS      0x000
#define HPET_REG_CONF      0x010
#define HPET_REG_COUNTER   0x0F0

static hpet_t hpet;
static volatile uint8_t *hpet_mmio = NULL;
static uint32_t hpet_period_fs = 0;

static inline uint64_t hpet_r64(uint32_t off) {
    return *(volatile uint64_t *)(hpet_mmio + off);
}
static inline void hpet_w64(uint32_t off, uint64_t val) {
    *(volatile uint64_t *)(hpet_mmio + off) = val;
}

int hpet_init(void) {
    acpi_hpet_t *tbl = (acpi_hpet_t *)acpi_find_table("HPET");
    uint64_t phys = tbl ? tbl->address : 0xFED00000ULL;
    if (!tbl || !phys) {
        hpet.base_addr = 0;
        hpet.timer_count = 0;
        hpet.frequency_hz = 0;
        driver_register("hpet", "time", "fallback", "HPET ACPI table absent (LAPIC/PIT active)");
        return 0;
    }

    hpet_mmio = (volatile uint8_t *)paging_map_mmio(phys, 4096);
    if (!hpet_mmio) {
        driver_register("hpet", "time", "error", "Failed to map HPET MMIO");
        return -1;
    }

    uint64_t caps = hpet_r64(HPET_REG_CAPS);
    hpet_period_fs = (uint32_t)(caps >> 32);
    if (hpet_period_fs == 0 || hpet_period_fs > 100000000U) {
        driver_register("hpet", "time", "fallback", "HPET invalid counter period");
        hpet_mmio = NULL;
        return -1;
    }

    hpet.base_addr = (uint64_t)(uintptr_t)hpet_mmio;
    hpet.timer_count = (uint8_t)(((caps >> 8) & 0x1F) + 1);
    hpet.frequency_hz = 1000000000000000ULL / (uint64_t)hpet_period_fs;

    /* Enable main counter */
    uint64_t conf = hpet_r64(HPET_REG_CONF);
    hpet_w64(HPET_REG_CONF, conf | 0x1ULL);

    kprintf("[HPET] Initialized at phys=0x%llx virt=0x%llx (%u timers, %llu Hz)\n",
            (unsigned long long)phys, (unsigned long long)hpet.base_addr,
            hpet.timer_count, (unsigned long long)hpet.frequency_hz);
    driver_register("hpet", "time", "ready", "High Precision Event Timer (MMIO)");
    return 0;
}

uint64_t hpet_get_time_ns(void) {
    if (!hpet_mmio || hpet_period_fs == 0) {
        return timer_get_ms64() * 1000000ULL;
    }
    uint64_t cnt = hpet_r64(HPET_REG_COUNTER);
    /* period_fs / 1000000 = ns per tick (e.g. 10000000 fs = 10 ns) */
    uint64_t ns_per_tick = (uint64_t)hpet_period_fs / 1000000ULL;
    if (ns_per_tick > 0) return cnt * ns_per_tick;
    return (cnt * (uint64_t)hpet_period_fs) / 1000000ULL;
}

void hpet_delay_us(uint32_t us) {
    if (!hpet_mmio || hpet_period_fs == 0) {
        uint64_t end = timer_get_ms64() + (us / 1000U) + 1U;
        while (timer_get_ms64() < end) __asm__ volatile("pause");
        return;
    }
    uint64_t start = hpet_get_time_ns();
    uint64_t target = start + (uint64_t)us * 1000ULL;
    while (hpet_get_time_ns() < target) {
        __asm__ volatile("pause");
    }
}

int hpet_is_available(void) {
    return hpet_mmio != NULL && hpet_period_fs != 0;
}

uint64_t hpet_get_frequency(void) {
    return hpet.frequency_hz;
}