#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

IMG="$ROOT/build/myos.img"
ELF="$ROOT/build/kernel.elf"
PORT="${GDB_PORT:-1234}"

if [[ ! -f "$IMG" || ! -f "$ELF" ]]; then
    make -j"$(nproc)" all >/dev/null
fi

qemu-system-x86_64 \
    -drive file="$IMG",format=raw,if=ide \
    -m 1G -smp 1 \
    -display none -no-reboot \
    -gdb tcp::"$PORT" -S &
QEMU_PID=$!
trap 'kill "$QEMU_PID" >/dev/null 2>&1 || true; wait "$QEMU_PID" >/dev/null 2>&1 || true' EXIT

sleep 1

GDB_OUT=$(gdb -batch \
    -ex "file $ELF" \
    -ex "set architecture i386:x86-64" \
    -ex "target remote localhost:$PORT" \
    -ex "hbreak kernel_main_64" \
    -ex "continue" \
    -ex "info registers rip rsp" \
    -ex "kill" \
    2>&1)

echo "$GDB_OUT"
if echo "$GDB_OUT" | grep -q "kernel_main_64"; then
    echo "[GDB-TEST] PASS: breakpoint at kernel_main_64 hit"
else
    echo "[GDB-TEST] FAIL: breakpoint at kernel_main_64 not hit" >&2
    exit 1
fi
