#include "types.h"
#include "process.h"
#include "scheduler.h"
#include "timer.h"
#include "../lib/printf.h"

extern void process_set_current(process_t *proc);

/* Simple TSC reader */
static inline uint64_t rdtsc(void) {
    uint32_t lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

/* Calibrate cycles per millisecond using the PIT timer (1000 Hz) */
static uint64_t calibrate_cycles_per_ms(void) {
    uint64_t start = rdtsc();
    uint64_t t0 = timer_get_ticks();
    /* Wait exactly 100 ms by polling timer_get_ticks */
    while (timer_get_ticks() - t0 < 100) { /* busy wait */ }
    uint64_t end = rdtsc();
    return (end - start) / 100;   // cycles per ms
}

/* Buffer for measured intervals (in cycles) */
#define MAX_SAMPLES 1000
static uint64_t samples[MAX_SAMPLES];
static int sample_cnt = 0;

/* Latency task: priority 0, sleeps 1 ms repeatedly */
void latency_task(void) {
    uint64_t prev = rdtsc();
    for (;;) {
        process_sleep(1);   // sleep 1 ms
        uint64_t now = rdtsc();
        uint64_t elapsed = now - prev;
        prev = now;
        if (sample_cnt < MAX_SAMPLES) {
            samples[sample_cnt++] = elapsed;
        }
    }
}

/* Two busy tasks: run a empty loop forever */
void busy_task1(void) {
    for (;;) { /* intentionally empty */ }
}
void busy_task2(void) {
    for (;;) { /* intentionally empty */ }
}

/* Simple main for the test – called from kernel entry after init */
void latency_test_main(void) {
    /* Set priority of current process to 0 (highest) */
    process_set_current(process_get_current());
    /* Create busy tasks with priority 2 */
    process_t *b1 = process_create_kernel("busy1", busy_task1);
    if (b1) {
        b1->priority = 2;
        scheduler_add(b1);
    }
    process_t *b2 = process_create_kernel("busy2", busy_task2);
    if (b2) {
        b2->priority = 2;
        scheduler_add(b2);
    }

    /* Create latency task with priority 0 */
    process_t *lat = process_create_kernel("latency", latency_task);
    if (lat) {
        lat->priority = 0;
        scheduler_add(lat);
    }

    /* Calibrate cycles per ms */
    uint64_t cycles_per_ms = calibrate_cycles_per_ms();
    kprintf("[LAT] Cycles per ms calibrated: %llu\n", (unsigned long long)cycles_per_ms);

    /* Run test for a while (e.g., 5 seconds of real time) */
    uint64_t start_ticks = timer_get_ticks();
    while (timer_get_ticks() - start_ticks < 5000) { /* 5 seconds */ }
    /* Stop collecting new samples after the window */
    (void)sample_cnt; // we already have samples up to point

    /* Compute min, avg, max from collected samples */
    if (sample_cnt == 0) {
        kprintf("[LAT] No samples collected.\n");
        return;
    }
    uint64_t min_el = samples[0];
    uint64_t sum = 0;
    uint64_t max_el = samples[0];
    for (int i = 0; i < sample_cnt; i++) {
        if (samples[i] < min_el) min_el = samples[i];
        if (samples[i] > max_el) max_el = samples[i];
        sum += samples[i];
    }
    uint64_t avg_el = sum / sample_cnt;

    kprintf("[LAT] Latency results (cycles): min=%llu avg=%llu max=%llu\n",
            (unsigned long long)min_el,
            (unsigned long long)avg_el,
            (unsigned long long)max_el);

    /* Convert to microseconds using calibrated cycles/ms -> cycles/us = cycles_per_ms/1000 */
    uint64_t cycles_per_us = cycles_per_ms / 1000;
    uint64_t min_us = min_el / cycles_per_us;
    uint64_t avg_us = avg_el / cycles_per_us;
    uint64_t max_us = max_el / cycles_per_us;

    kprintf("[LAT] Latency results (us):   min=%llu avg=%llu max=%llu\n",
            (unsigned long long)min_us,
            (unsigned long long)avg_us,
            (unsigned long long)max_us);
}