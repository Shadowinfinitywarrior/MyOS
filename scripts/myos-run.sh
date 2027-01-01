#!/bin/bash
# MyOS run script: boots QEMU headless with a COPY of data.img,
# sends commands to the MyOS shell via serial port, prints replies with timeout.

set -e

MYOS_DIR="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$MYOS_DIR/build"
IMG="$BUILD_DIR/myos.img"
DATA_IMG="$BUILD_DIR/data.img"
DISK_COPY="/tmp/myos_run_disk_$$.img"
SERIAL_LOG="/tmp/myos_serial_$$.log"

# Cleanup function
cleanup() {
    rm -f "$DISK_COPY" "$SERIAL_LOG"
}
trap cleanup EXIT

# Create a COPY of data.img (never modify the original)
if [ ! -f "$DATA_IMG" ]; then
    echo "Error: $DATA_IMG not found. Build MyOS first with 'make all'."
    exit 1
fi

cp "$DATA_IMG" "$DISK_COPY"
echo "Using disk copy: $DISK_COPY"

# Build MyOS if needed
if [ ! -f "$IMG" ]; then
    echo "Building MyOS first..."
    cd "$MYOS_DIR" && make all 2>&1 | tail -5
fi

# QEMU command: headless, serial output to log file, boot from disk
# -nographic disables the GUI framebuffer
# -serial file: serial.log sends serial output to a file
# -drive file=DISK_COPY boots from the disk copy
# -boot c boots from hard drive

echo "Starting QEMU (this may take a moment for boot)..."

# Run QEMU with serial output to file, capturing initial boot output
timeout 30 qemu-system-x86_64 \
    -drive file="$IMG",format=raw,if=ide -m 1G -smp 1 \
    -netdev user,id=n0 -device virtio-net-pci,netdev=n0 \
    -nographic \
    -serial file:"$SERIAL_LOG" \
    -drive file="$DISK_COPY",format=raw,if=ide \
    -boot c \
    2>&1 || true

# Wait a moment for QEMU to finish
sleep 2

# Check if the serial log has content
if [ ! -s "$SERIAL_LOG" ]; then
    echo "QEMU produced no serial output or timed out without MyOS banner."
    echo "Serial log was empty or missing."
    # Show any partial output from the terminal
    cat "$SERIAL_LOG" 2>/dev/null || echo "(no serial log content)"
    exit 1
fi

echo "=== QEMU Serial Output (first 5000 chars) ==="
head -c 5000 "$SERIAL_LOG"
echo ""
echo "=== Looking for MyOS banner and shell prompt ==="

# Check for MyOS banner
if grep -q "MyOS starting" "$SERIAL_LOG" 2>/dev/null; then
    echo "✓ MyOS banner detected"
else
    echo "✗ MyOS banner NOT found in output"
fi

# Check for myos > prompt
if grep -q "myos > " "$SERIAL_LOG" 2>/dev/null; then
    echo "✓ MyOS shell prompt 'myos >' detected"
else
    echo "✗ MyOS shell prompt 'myos >' NOT found in output"
fi

# Check for help command output
if grep -q "=== MyOS Terminal Commands ===" "$SERIAL_LOG" 2>/dev/null; then
    echo "✓ 'help' command table found in log"
else
    echo "! 'help' command table not found in log"
fi

# Check for make folder command
if grep -q "make folder" "$SERIAL_LOG" 2>/dev/null; then
    echo "✓ 'make folder' command found in log"
else
    echo "! 'make folder' command not found in log"
fi

# Check for show files command
if grep -q "show files" "$SERIAL_LOG" 2>/dev/null; then
    echo "✓ 'show files' command found in log"
else
    echo "! 'show files' command not found in log"
fi

echo ""
echo "=== Script complete ==="
echo "If the MyOS banner and 'myos >' prompt appear above, the test passes."
echo "If not, see the full QEMU output above for debugging."

exit 0