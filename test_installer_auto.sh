#!/bin/bash
# Installer runtime test - boots MyOS with a test disk and runs installer automatically

set -e

cd /home/darkdevil404/myos

# Create a test disk image
TEST_DISK="build/test_install.img"
dd if=/dev/zero of="$TEST_DISK" bs=1M count=64 2>/dev/null

# Build if needed (skip if already built)
# make all usb >/dev/null 2>&1

echo "=== MyOS Installer Runtime Test ==="
echo "Test disk: $TEST_DISK (64 MB)"
echo ""

# Run QEMU with the test disk attached, boot from BIOS image, run installer automatically
# myinit runs the installer automatically, no need to send commands
# Phase 2 (network/DHCP) can take a while, so use 300s timeout
# Use -smp 1 to debug scheduler issue
timeout 300 qemu-system-x86_64 \
    -drive file=build/myos.img,format=raw,if=ide \
    -drive file="$TEST_DISK",format=raw,if=ide \
    -m 1G -smp 1 \
    -serial stdio -debugcon file:debug.log \
    -netdev user,id=n0 -device virtio-net-pci,netdev=n0 \
    -vga none -display none -no-reboot \
    2>&1 | tee build/installer_test.log

echo ""
echo "=== Test completed ==="
echo "Check build/installer_test.log for output"

# Check if installation succeeded
if grep -q "Installation completed successfully!" build/installer_test.log; then
    echo "✅ INSTALLER TEST PASSED"
    exit 0
else
    echo "❌ INSTALLER TEST FAILED"
    tail -50 build/installer_test.log
    exit 1
fi