#!/usr/bin/env bash
echo "=== MYOS Verification Script ==="
echo ""

# 1. Clean build with latency support
echo "--- Step 1: Clean build with MYOS_LATENCY=1 ---"
make -C /home/darkdevil404/myos clean 2>&1 | tail -1
if make -C /home/darkdevil404/myos -j"$(nproc)" build/myos.img MYOS_LATENCY=1 >/dev/null 2>&1; then
    echo "PASS: Build succeeded"
else
    echo "FAIL: Build failed"
fi

# 2. Boot verification
echo "--- Step 2: Boot verification ---"
out=$(bash /home/darkdevil404/myos/scripts/test_boot.sh 2>&1)
if echo "$out" | grep -q "PASS"; then
    echo "PASS: Boot verification passed"
else
    echo "FAIL: Boot verification failed"
fi

# 3. Latency test code check
echo "--- Step 3: Latency test code check ---"
if grep -q 'latency_test_main' /home/darkdevil404/myos/kernel/kernel.c && \
   grep -q 'process_sleep' /home/darkdevil404/myos/kernel/latency.c; then
    echo "PASS: Latency test code present"
else
    echo "FAIL: Latency test code missing"
fi

# 3b. Check latency results from previous run if log exists
if [ -f /home/darkdevil404/myos/build/boot_logs/boot_latency.log ]; then
    if grep -q '\[LAT\]' /home/darkdevil404/myos/build/boot_logs/boot_latency.log 2>/dev/null; then
        MAX_US=$(grep '\[LAT\]' /home/darkdevil404/myos/build/boot_logs/boot_latency.log \
            | grep 'Latency results.*us' | awk '{print $5}' | tr -d ',')
        if [ -n "$MAX_US" ] && [ "$MAX_US" -le 100 ]; then
            echo "PASS: Max latency <= 100us from previous run ($MAX_US us)"
        else
            echo "FAIL: Max latency > 100us from previous run ($MAX_US us)"
        fi
    else
        echo "No [LATENCY] results in log"
    fi
fi

echo ""
echo "=== DONE ==="
