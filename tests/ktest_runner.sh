#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

make -j"$(nproc 2>/dev/null || echo 4)" build/myos.img build/data.img >/dev/null

log=/tmp/myos-ktest.log
debug=/tmp/myos-ktest-debug.log
rm -f "$log" "$debug"
timeout 15s qemu-system-x86_64 \
    -drive file=build/myos.img,format=raw,if=ide \
    -m 1G -smp 1 \
    -netdev user,id=n0 -device virtio-net-pci,netdev=n0 \
    -drive file=build/data.img,format=raw,if=none,id=vd0 \
    -device virtio-blk-pci,drive=vd0 \
    -vga std -display none \
    -serial file:"$log" -debugcon file:"$debug" \
    -no-reboot >/dev/null 2>&1 || true

for expected in \
    'SYSCALL/SYSRET configured' \
    "Created user process 'hello'" \
    "Process 'hello' (PID 1) exited with code 0" \
    '[DESKTOP] desktop_main entered!'; do
    grep -F "$expected" "$log" >/dev/null || {
        echo "KTEST FAIL: missing '$expected'" >&2
        tail -80 "$log" >&2 || true
        exit 1
    }
done

echo "KTEST passed: 64-bit boot, syscall path, ELF64 user process, desktop init"
