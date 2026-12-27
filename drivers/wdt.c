#include "wdt.h"
#include "../kernel/timer.h"
#include "../kernel/scheduler.h"
#include "../lib/printf.h"

static wdt_t wdt;
static volatile uint64_t last_kick_tick = 0;
static volatile uint64_t wdt_hang_count = 0;
static volatile int wdt_armed = 0;

int wdt_init(void) {
    wdt.base_io = 0;
    wdt.timeout_ms = 5000;
    __atomic_store_n(&last_kick_tick, timer_get_ticks(), __ATOMIC_RELEASE);
    __atomic_store_n(&wdt_hang_count, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&wdt_armed, 1, __ATOMIC_RELEASE);
    kprintf("[WDT] Soft watchdog armed (timeout=%u ms)\n", wdt.timeout_ms);
    return 0;
}

void wdt_reset(void) {
    if (!__atomic_load_n(&wdt_armed, __ATOMIC_ACQUIRE)) return;
    __atomic_store_n(&last_kick_tick, timer_get_ticks(), __ATOMIC_RELEASE);
}

void wdt_set_timeout(uint32_t ms) {
    if (ms < 100) ms = 100;
    wdt.timeout_ms = ms;
}

void wdt_tick(void) {
    if (!__atomic_load_n(&wdt_armed, __ATOMIC_ACQUIRE)) return;
    if (!scheduler_is_running()) return;

    uint64_t now = timer_get_ticks();
    uint64_t last = __atomic_load_n(&last_kick_tick, __ATOMIC_ACQUIRE);
    if (now > last && (now - last) >= (uint64_t)wdt.timeout_ms) {
        __atomic_add_fetch(&wdt_hang_count, 1, __ATOMIC_RELAXED);
        __atomic_store_n(&last_kick_tick, now, __ATOMIC_RELEASE);
        kprintf("[WDT] Hang detected: no scheduler kick for >= %u ms\n",
                wdt.timeout_ms);
    }
}

uint64_t wdt_get_hangs(void) {
    return __atomic_load_n(&wdt_hang_count, __ATOMIC_ACQUIRE);
}
