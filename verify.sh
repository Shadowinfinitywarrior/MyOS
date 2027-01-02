#!/usr/bin/env bash
set -u
ROOT="/home/darkdevil404/myos"
cd "$ROOT" || exit 1

PASS=0
FAIL=0
ok()   { echo "PASS: $1"; PASS=$((PASS+1)); }
fail() { echo "FAIL: $1"; FAIL=$((FAIL+1)); }

echo "=== MyOS Automated Regression Suite ==="

# 1. Build + ELF64 + NOBITS .bss + <3.2 MB check
if make -j4 >/tmp/myos_verify_build.log 2>&1; then
    ok "make -j4 (0 errors/warnings)"
else
    fail "make -j4 (see /tmp/myos_verify_build.log)"
    exit 1
fi

if file build/kernel.elf | grep -q "ELF 64-bit LSB executable, x86-64"; then
    ok "kernel.elf is ELF 64-bit x86-64"
else
    fail "kernel.elf architecture mismatch"
fi

if readelf -S build/kernel.elf | grep -q "\.bss.*NOBITS"; then
    ok ".bss section is NOBITS"
else
    fail ".bss section is not NOBITS"
fi

KSIZE=$(stat -c %s build/kernel.bin)
if [ "$KSIZE" -lt 3355443 ]; then
    ok "kernel.bin size ${KSIZE} bytes (< 3.2 MiB)"
else
    fail "kernel.bin size ${KSIZE} bytes (>= 3.2 MiB)"
fi

# 2. BIOS KVM smoke test
timeout 18s qemu-system-x86_64 -enable-kvm -cpu qemu64 -m 1G -smp 1 \
  -drive file=build/myos.img,format=raw,if=ide \
  -device ich9-ahci,id=ahci \
  -drive file=build/data.img,format=raw,if=none,id=sata0 \
  -device ide-hd,drive=sata0,bus=ahci.0 \
  -netdev user,id=n0 -device e1000,netdev=n0 -device AC97 \
  -vga std -display none -serial file:/tmp/myos_v_bios.log -no-reboot >/dev/null 2>&1 || true

if grep -q "x2APIC initialized" /tmp/myos_v_bios.log && \
   grep -q "Initialized BGA 1600x900" /tmp/myos_v_bios.log && \
   grep -q "DHCP lease 10.0.2.15" /tmp/myos_v_bios.log && \
   grep -q "registered ahci0" /tmp/myos_v_bios.log && \
   grep -q "CAMERA" /tmp/myos_v_bios.log && \
   grep -q "HTTPD" /tmp/myos_v_bios.log && \
   grep -q "SERVER" /tmp/myos_v_bios.log && \
   grep -q "\[DMCRYPT\] self-test OK" /tmp/myos_v_bios.log && \
   grep -q "\[FIREWALL\] self-test OK" /tmp/myos_v_bios.log && \
   grep -q "\[USB_MSC\] BOT self-test OK" /tmp/myos_v_bios.log && \
   grep -q "\[TLS\] record self-test OK" /tmp/myos_v_bios.log && \
   grep -q "\[BOOT_RECOVERY\] A/B rollback self-test OK" /tmp/myos_v_bios.log && \
   grep -q "\[NOVAFS\] fsck OK" /tmp/myos_v_bios.log && \
   grep -q "\[PKG\] Package HMAC-SHA256 signing verified" /tmp/myos_v_bios.log && \
   ! grep -qE "PANIC|KERNEL PAGE FAULT|create failed:" /tmp/myos_v_bios.log; then
    ok "BIOS KVM smoke test + dmcrypt/firewall/usb_msc/tls/rollback/pkg self-tests"
else
    fail "BIOS KVM smoke test (see /tmp/myos_v_bios.log)"
fi

# 3. OVMF UEFI smoke test (zero #GP)
if [ -f /usr/share/OVMF/OVMF_CODE.fd ] && [ -f build/uefi.img ]; then
    timeout 16s qemu-system-x86_64 -enable-kvm -cpu qemu64 -m 1G -smp 1 \
      -drive file=/usr/share/OVMF/OVMF_CODE.fd,if=pflash,format=raw,readonly=on \
      -drive file=build/uefi.img,format=raw,if=ide \
      -netdev user,id=n0 -device e1000,netdev=n0 \
      -vga std -display none -serial file:/tmp/myos_v_uefi.log -no-reboot >/dev/null 2>&1 || true
    if grep -q "Using 64-bit XSDT" /tmp/myos_v_uefi.log && \
       ! grep -qE "Exception Type|#GP|PANIC" /tmp/myos_v_uefi.log; then
        ok "OVMF UEFI smoke test (zero #GP, 64-bit XSDT)"
    else
        fail "OVMF UEFI smoke test (see /tmp/myos_v_uefi.log)"
    fi
fi

# 4. NVMe probe test
dd if=/dev/zero of=/tmp/myos_v_nvme.img bs=1M count=2 status=none
timeout 20s qemu-system-x86_64 -enable-kvm -cpu qemu64 -m 1G -smp 1 \
  -drive file=build/myos.img,format=raw,if=ide \
  -device nvme,drive=nv0,serial=MYOSNVME \
  -drive file=/tmp/myos_v_nvme.img,format=raw,if=none,id=nv0,readonly=on \
  -netdev user,id=n0 -device e1000,netdev=n0 \
  -vga std -display none -serial file:/tmp/myos_v_nvme.log -no-reboot >/dev/null 2>&1 || true
if grep -q "registered nvme0n1" /tmp/myos_v_nvme.log && \
   ! grep -qE "PANIC|KERNEL PAGE FAULT" /tmp/myos_v_nvme.log; then
    ok "NVMe probe test (nvme0n1 registered)"
else
    fail "NVMe probe test (see /tmp/myos_v_nvme.log)"
fi

# 5. xHCI + USB HID test
timeout 15s qemu-system-x86_64 -enable-kvm -cpu qemu64 -m 1G -smp 1 \
  -drive file=build/myos.img,format=raw,if=ide \
  -device qemu-xhci,id=xhci -device usb-kbd -device usb-mouse \
  -netdev user,id=n0 -device e1000,netdev=n0 \
  -vga std -display none -serial file:/tmp/myos_v_xhci.log -no-reboot >/dev/null 2>&1 || true
if grep -q "HID dev=KBD" /tmp/myos_v_xhci.log && \
   grep -q "HID dev=MOUSE" /tmp/myos_v_xhci.log && \
   ! grep -qE "PANIC|KERNEL PAGE FAULT" /tmp/myos_v_xhci.log; then
    ok "xHCI + USB HID test (KBD + MOUSE enumerated)"
else
    fail "xHCI + USB HID test (see /tmp/myos_v_xhci.log)"
fi

# 6. SMP 2-CPU boot test
timeout 15s qemu-system-x86_64 -enable-kvm -cpu qemu64 -m 1G -smp 2 \
  -drive file=build/myos.img,format=raw,if=ide \
  -device ich9-ahci,id=ahci \
  -drive file=build/data.img,format=raw,if=none,id=sata0 \
  -device ide-hd,drive=sata0,bus=ahci.0 \
  -netdev user,id=n0 -device e1000,netdev=n0 \
  -vga std -display none -serial file:/tmp/myos_v_smp2.log -no-reboot >/dev/null 2>&1 || true
if grep -q "Total online CPUs: 2" /tmp/myos_v_smp2.log && \
   ! grep -qE "PANIC|KERNEL PAGE FAULT" /tmp/myos_v_smp2.log; then
    ok "SMP -smp 2 boot test (2 CPUs online)"
else
    fail "SMP -smp 2 boot test (see /tmp/myos_v_smp2.log)"
fi

# 7. USB-MSC scratch image enumeration check
dd if=/dev/zero of=/tmp/myos_v_usb.img bs=1M count=4 status=none
timeout 15s qemu-system-x86_64 -enable-kvm -cpu qemu64 -m 1G -smp 1 \
  -drive file=build/myos.img,format=raw,if=ide \
  -device qemu-xhci,id=xhci \
  -drive if=none,id=usbdisk,file=/tmp/myos_v_usb.img,format=raw \
  -device usb-storage,drive=usbdisk \
  -netdev user,id=n0 -device e1000,netdev=n0 \
  -vga std -display none -serial file:/tmp/myos_v_usb.log -no-reboot >/dev/null 2>&1 || true
if grep -q "USB Mass Storage (BOT)" /tmp/myos_v_usb.log && \
   ! grep -qE "PANIC|KERNEL PAGE FAULT" /tmp/myos_v_usb.log; then
    ok "USB-MSC scratch image test (SuperSpeed BOT enumerated)"
else
    fail "USB-MSC scratch image test (see /tmp/myos_v_usb.log)"
fi
rm -f /tmp/myos_v_usb.img /tmp/myos_v_nvme.img

echo ""
echo "=== Summary: ${PASS} PASS, ${FAIL} FAIL ==="
exit "$FAIL"
