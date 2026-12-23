#!/bin/bash
# Installer runtime test - boots MyOS with a test disk and runs installer

set -e

cd /home/darkdevil404/myos

# Create a test disk image
TEST_DISK="build/test_install.img"
dd if=/dev/zero of="$TEST_DISK" bs=1M count=64 2>/dev/null

# Build if needed
make all usb >/dev/null 2>&1

echo "=== MyOS Installer Runtime Test ==="
echo "Test disk: $TEST_DISK (64 MB)"
echo ""

# Run QEMU with the test disk attached, boot from USB, run installer
# We'll use a script that runs the installer automatically
timeout 120 qemu-system-x86_64 \
    -drive file=/usr/share/OVMF/OVMF_CODE.fd,if=pflash,format=raw,readonly=on \
    -drive file=build/myos.usb,format=raw,if=ide \
    -drive file="$TEST_DISK",format=raw,if=ide \
    -m 1G -smp 2 \
    -serial stdio -debugcon file:debug.log \
    -netdev user,id=n0 -device virtio-net-pci,netdev=n0 \
    -vga none -display none -no-reboot \
    2>&1 | tee build/installer_test.log

echo ""
echo "=== Test completed ==="
echo "Check build/installer_test.log for output"