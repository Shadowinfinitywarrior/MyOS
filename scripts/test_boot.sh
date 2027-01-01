#!/usr/bin/env bash
# B1/B2: Repeatable boot verification and recording. Runs two headless boot
# checks and stores the full logs under build/boot_logs/:
#   BIOS  - boot/boot_sector_min.asm + stage2/3 via build/myos.img (SeaBIOS)
#   UEFI  - boot/efi_main.c via build/uefi.img under OVMF
# Each run PASSes when it reports the bootloader handoff markers, reaches
# userspace (PHASE4 / myinit), and shows no kernel panic, no unhandled
# exception, no invalid syscall and no SIGSEGV storm. Compact extracts
# (boot markers only) are copied to the repo root as boot_*_verified.log.
#
# Real-hardware boot (B1) is not covered here: that needs the physical
# machine and is recorded manually when it happens.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

BIOS_IMG="$ROOT/build/myos.img"
UEFI_IMG="$ROOT/build/uefi.img"
LOGDIR="$ROOT/build/boot_logs"
RUN_SECS="${RUN_SECS:-90}"

OVMF_CODE="/usr/share/OVMF/OVMF_CODE.fd"
OVMF_VARS_SRC="/usr/share/OVMF/OVMF_VARS.fd"
[[ -f "$OVMF_CODE" ]] || OVMF_CODE="/usr/share/ovmf/OVMF_CODE.fd"

mkdir -p "$LOGDIR"
overall=0

check_log() {
    local log="$1" loader_marker="$2"
    [[ -s "$log" ]] || { echo "log missing or empty: $log" >&2; return 1; }
    grep -q "$loader_marker" "$log" || { echo "bootloader marker '$loader_marker' not found" >&2; return 1; }
    grep -q 'Kernel loaded at 1MB' "$log" || { echo "kernel did not load" >&2; return 1; }
    grep -q 'PHASE4' "$log" || { echo "userspace (PHASE4) not reached" >&2; return 1; }
    grep -q 'myinit' "$log" || { echo "myinit not spawned" >&2; return 1; }
    if grep -qE 'KERNEL PANIC|Unhandled Exception' "$log"; then
        echo "kernel panic / unhandled exception" >&2; return 1
    fi
    if grep -q 'Invalid syscall number' "$log"; then
        echo "invalid syscall issued" >&2; return 1
    fi
    local segvs
    segvs=$(grep -c 'PAGEFAULT.*SIGSEGV' "$log" || true)
    [[ "$segvs" -le 5 ]] || { echo "SIGSEGV storm ($segvs faults)" >&2; return 1; }
    return 0
}

report() {
    local name="$1" log="$2"
    local out="$ROOT/boot_${name}_verified.log"
    grep -aE 'MyOS|Kernel loaded|GOP|RSDP|ACPI.*RSDP|SMP.*CPU|AP [0-9]|PHASE[0-9]|PROC.*myinit|myinit|PANIC|Unhandled|SIGSEGV|Invalid syscall' \
        "$log" > "$out" || true
    echo "[BOOT-TEST] extract written: $out ($(wc -c <"$out") bytes)"
}

echo "[BOOT-TEST] Building images..."
make -C "${BIOS_IMG%/build/*}" -j"$(nproc)" build/myos.img build/uefi.img >/dev/null

echo "[BOOT-TEST] BIOS boot (SeaBIOS, ${RUN_SECS}s)..."
BIOS_LOG="$LOGDIR/boot_bios.log"
rm -f "$BIOS_LOG"
timeout -s TERM "$RUN_SECS" qemu-system-x86_64 \
    -drive file="$BIOS_IMG",format=raw,if=ide \
    -m 1G -smp 1 \
    -serial file:"$BIOS_LOG" \
    -display none -no-reboot >/dev/null 2>&1 || true
if check_log "$BIOS_LOG" 'MyOS starting...'; then
    echo "[BOOT-TEST] BIOS: PASS ($(wc -c <"$BIOS_LOG") bytes)"
    report bios "$BIOS_LOG"
else
    echo "[BOOT-TEST] BIOS: FAIL - $(check_log "$BIOS_LOG" 'MyOS starting...' 2>&1)" >&2
    overall=1
fi

if [[ -f "$OVMF_CODE" ]]; then
    VARS="$LOGDIR/ovmf_vars.fd"
    cp "$OVMF_VARS_SRC" "$VARS"
    echo "[BOOT-TEST] UEFI boot (OVMF, ${RUN_SECS}s)..."
    UEFI_LOG="$LOGDIR/boot_uefi.log"
    rm -f "$UEFI_LOG"
    timeout -s TERM "$RUN_SECS" qemu-system-x86_64 \
        -drive file="$OVMF_CODE",if=pflash,format=raw,readonly=on \
        -drive file="$VARS",if=pflash,format=raw \
        -drive file="$UEFI_IMG",format=raw,if=ide \
        -m 1G -smp 1 \
        -serial file:"$UEFI_LOG" \
        -display none -no-reboot >/dev/null 2>&1 || true
    if check_log "$UEFI_LOG" 'MyOS UEFI Loader'; then
        echo "[BOOT-TEST] UEFI: PASS ($(wc -c <"$UEFI_LOG") bytes)"
        report uefi "$UEFI_LOG"
    else
        echo "[BOOT-TEST] UEFI: FAIL - $(check_log "$UEFI_LOG" 'MyOS UEFI Loader' 2>&1)" >&2
        overall=1
    fi
else
    echo "[BOOT-TEST] UEFI: SKIP (OVMF not installed)" >&2
fi

if [[ $overall -eq 0 ]]; then
    echo "[BOOT-TEST] Recorded boot results: BIOS+PASS, UEFI (see above)."
else
    echo "[BOOT-TEST] Boot verification FAILED." >&2
fi
exit $overall