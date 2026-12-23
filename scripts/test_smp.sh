#!/usr/bin/env bash
# B4: Repeatable SMP matrix test. Boots the BIOS image headless at -smp 2,
# -smp 4 and -smp 8, captures the serial log, and checks each run:
#   PASS = kernel booted, expected AP count brought up, userspace (myinit)
#          reached, and no kernel panic / unhandled exception / SIGSEGV
#          storm / invalid syscall in the log.
# Logs are written to build/boot_logs/boot_smp<N>.log (fresh boot_smp{N}.log
# copies land in the repo root, matching the existing convention).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

IMG="$ROOT/build/myos.img"
LOGDIR="$ROOT/build/boot_logs"
RUN_SECS="${RUN_SECS:-45}"

if [[ ! -f "$IMG" ]]; then
    echo "[SMP-TEST] build/myos.img missing; building..." >&2
    make -j"$(nproc)" "$IMG" >/dev/null
fi

mkdir -p "$LOGDIR"
overall=0

for N in 2 4 8; do
    LOG="$LOGDIR/boot_smp$N.log"
    rm -f "$LOG"
    echo "[SMP-TEST] Booting -smp $N (${RUN_SECS}s)..."
    timeout -s TERM "$RUN_SECS" qemu-system-x86_64 \
        -drive file="$IMG",format=raw,if=ide \
        -m 1G -smp "$N" \
        -serial file:"$LOG" \
        -display none -no-reboot >/dev/null 2>&1 || true

    cp "$LOG" "$ROOT/boot_smp$N.log"

    fails=()
    grep -q 'Kernel loaded at 1MB' "$LOG" || fails+=("kernel did not load")
    grep -q "AP $((N-1))" "$LOG" || fails+=("AP $((N-1)) not brought up (expected $N CPUs)")
    grep -q 'PHASE4' "$LOG" || fails+=("userspace (PHASE4) not reached")
    grep -q "myinit" "$LOG" || fails+=("myinit not spawned")
    if grep -qE 'KERNEL PANIC|Unhandled Exception' "$LOG"; then
        fails+=("kernel panic / unhandled exception")
    fi
    segvs=$(grep -c 'PAGEFAULT.*SIGSEGV' "$LOG" || true)
    [[ "$segvs" -le 5 ]] || fails+=("SIGSEGV storm ($segvs faults)")
    if grep -q 'Invalid syscall number' "$LOG"; then
        fails+=("invalid syscall issued")
    fi

    if [[ ${#fails[@]} -eq 0 ]]; then
        echo "[SMP-TEST] -smp $N: PASS ($(wc -c <"$LOG") bytes, $segvs SIGSEGV)"
    else
        echo "[SMP-TEST] -smp $N: FAIL - ${fails[*]}" >&2
        overall=1
    fi
done

if [[ $overall -eq 0 ]]; then
    echo "[SMP-TEST] All SMP configurations PASSED."
else
    echo "[SMP-TEST] SMP matrix FAILED." >&2
fi
exit $overall