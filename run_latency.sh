#!/usr/bin/env bash
# MYOS baseline: how regularly does a priority-0 task wake from process_sleep(1)
# while two busy tasks run? Makes no commits; restores kernel.c when it exits.
set -u
cd "${MYOS_DIR:-$HOME/myos}" || exit 1
[ "$(git branch --show-current)" = "snapshot/current" ] || { echo "Run first: git switch snapshot/current"; exit 1; }
git diff --quiet HEAD -- kernel Makefile || { echo "Uncommitted changes in kernel/ or Makefile; stopping."; exit 1; }
if pgrep -a qemu-system; then echo "Stop the QEMU above first."; exit 1; fi
trap 'git restore kernel/kernel.c; rm -f kernel/lat_test.inc' EXIT

cat > kernel/lat_test.inc <<'EOF'
#include "process.h"
#include "timer.h"
extern void serial_printf(const char *fmt, ...);

static uint64_t lt_tsc(void) {
    uint32_t lo, hi;
    __asm__ volatile("lfence; rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}
static void lt_busy(void) { for (;;) __asm__ volatile("" ::: "memory"); }

static void lt_measure(void) {
    uint64_t t = timer_get_ticks();
    while (timer_get_ticks() == t) { }
    uint64_t c0 = lt_tsc();
    t = timer_get_ticks();
    while (timer_get_ticks() - t < 1000) { }
    uint64_t per_us = (lt_tsc() - c0) / 1000000;
    if (!per_us) per_us = 1;

    uint64_t min = ~0ULL, max = 0, sum = 0, n = 0, late = 0;
    uint64_t start = timer_get_ticks();
    process_sleep(1);
    uint64_t prev = lt_tsc();
    while (timer_get_ticks() - start < 60000) {
        process_sleep(1);
        uint64_t now = lt_tsc(), us = (now - prev) / per_us;
        prev = now;
        if (us < min) min = us;
        if (us > max) max = us;
        if (us > 1100) late++;
        sum += us;
        n++;
    }
    serial_printf("[LATENCY] wakes=%lu min_us=%lu avg_us=%lu max_us=%lu over_1100us=%lu\n",
        (unsigned long)n, (unsigned long)min, (unsigned long)(n ? sum / n : 0),
        (unsigned long)max, (unsigned long)late);
    for (;;) process_sleep(1000);
}

void lat_start(void) {
    process_t *p = process_create_kernel("lat", lt_measure);
    if (p) p->priority = 0;
    process_create_kernel("busy_a", lt_busy);
    process_create_kernel("busy_b", lt_busy);
}
EOF
sed -i '/BSP: calling scheduler_start/i\    { extern void lat_start(void); lat_start(); }' kernel/kernel.c
echo '#include "lat_test.inc"' >> kernel/kernel.c

echo "Building..."
make clean >/dev/null
make build/myos.img > build.log 2>&1 || { echo "FAIL: build"; grep -m10 -i error build.log; exit 1; }
echo "Running for about 90 seconds..."
rm -f latency.log
timeout 90 qemu-system-x86_64 -drive file=build/myos.img,format=raw,if=ide \
  -m 1G -smp 1 -display none -no-reboot -serial file:latency.log
echo "QEMU_EXIT=$? (124 is normal)"
grep -a LATENCY latency.log || { echo "FAIL: no result"; tail -30 latency.log; exit 1; }
