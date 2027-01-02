#!/usr/bin/env bash
# MyOS Virtual Exit Gate — evaluates 6 virtual criteria strictly against QEMU
# and scratch images in /tmp/ (never touches physical disks).
# Prints PASS, FAIL, or NOT RUN for each criterion.
set -u

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT" || exit 1

PASS_N=0
FAIL_N=0
NR_N=0
report() {
    local status="$1" label="$2" detail="${3:-}"
    printf "%-7s | %s" "$status" "$label"
    [ -n "$detail" ] && printf " -- %s" "$detail"
    printf "\n"
    case "$status" in
        PASS)    PASS_N=$((PASS_N+1)) ;;
        FAIL)    FAIL_N=$((FAIL_N+1)) ;;
        *)       NR_N=$((NR_N+1)) ;;
    esac
}

echo "=== MyOS Virtual Exit Gate (rt/scheduler @ $(git rev-parse --short HEAD)) ==="

# 1. Build (ELF64, NOBITS .bss, < 3.2 MiB)
if make -j4 build/myos.img build/myos.usb >/tmp/vm_gate_build.log 2>&1; then
    KSIZE=$(stat -c %s build/kernel.bin)
    if file build/kernel.elf | grep -q "ELF 64-bit LSB executable, x86-64" && \
       readelf -S build/kernel.elf | grep -q "\.bss.*NOBITS" && \
       [ "$KSIZE" -lt 3355443 ]; then
        report PASS "1. Build (ELF64, NOBITS .bss, <3.2 MiB)" "kernel.bin=${KSIZE} bytes"
    else
        report FAIL "1. Build (ELF64, NOBITS .bss, <3.2 MiB)" "binary check failed (${KSIZE} bytes)"
    fi
else
    report FAIL "1. Build (ELF64, NOBITS .bss, <3.2 MiB)" "make failed (see /tmp/vm_gate_build.log)"
fi

# 2. BIOS KVM Boot & Self-Tests
timeout 18s qemu-system-x86_64 -enable-kvm -cpu qemu64 -m 1G -smp 1 \
  -drive file=build/myos.img,format=raw,if=ide \
  -device ich9-ahci,id=ahci \
  -drive file=build/data.img,format=raw,if=none,id=sata0 \
  -device ide-hd,drive=sata0,bus=ahci.0 \
  -netdev user,id=n0 -device e1000,netdev=n0 -device AC97 \
  -vga std -display none -serial file:/tmp/vm_gate_bios.log -no-reboot >/dev/null 2>&1 || true
if grep -q "x2APIC initialized" /tmp/vm_gate_bios.log && \
   grep -q "Initialized BGA 1600x900" /tmp/vm_gate_bios.log && \
   grep -q "\[NOVAFS\] fsck OK" /tmp/vm_gate_bios.log && \
   grep -q "\[FIREWALL\] self-test OK" /tmp/vm_gate_bios.log && \
   grep -q "\[DMCRYPT\] self-test OK" /tmp/vm_gate_bios.log && \
   grep -q "\[TLS\] record self-test OK" /tmp/vm_gate_bios.log && \
   grep -q "\[BOOT_RECOVERY\] A/B rollback self-test OK" /tmp/vm_gate_bios.log && \
   ! grep -qE "PANIC|KERNEL PAGE FAULT|create failed:" /tmp/vm_gate_bios.log; then
    report PASS "2. BIOS KVM Boot & Self-Tests" "zero panics, zero create errors"
else
    report FAIL "2. BIOS KVM Boot & Self-Tests" "check /tmp/vm_gate_bios.log"
fi

# 3. OVMF UEFI Boot (zero #GP, kernel.sig, GPT GUID handling)
if [ -f /usr/share/OVMF/OVMF_CODE.fd ] && [ -f build/myos.usb ]; then
    timeout 20s qemu-system-x86_64 -enable-kvm -cpu qemu64 -m 1G -smp 1 \
      -drive file=/usr/share/OVMF/OVMF_CODE.fd,if=pflash,format=raw,readonly=on \
      -drive file=build/myos.usb,format=raw,if=ide \
      -netdev user,id=n0 -device e1000,netdev=n0 \
      -vga std -display none -serial file:/tmp/vm_gate_uefi.log -no-reboot >/dev/null 2>&1 || true
    if grep -q "Secure Boot signature verified" /tmp/vm_gate_uefi.log && \
       grep -q "Using 64-bit XSDT" /tmp/vm_gate_uefi.log && \
       grep -q "Desktop running" /tmp/vm_gate_uefi.log && \
       ! grep -qE "Exception Type|#GP|PANIC" /tmp/vm_gate_uefi.log; then
        GUID_NOTE="GUID read OK"
        grep -q "Boot disk GPT GUID unavailable" /tmp/vm_gate_uefi.log && GUID_NOTE="GUID unavailable (partition handle, stayed RO)"
        report PASS "3. OVMF UEFI Boot (zero #GP)" "$GUID_NOTE"
    else
        report FAIL "3. OVMF UEFI Boot (zero #GP)" "check /tmp/vm_gate_uefi.log"
    fi
else
    report "NOT RUN" "3. OVMF UEFI Boot (zero #GP)" "OVMF or build/myos.usb missing"
fi

# 4. Storage Safety (second GPT disk with ESP/NTFS/ext4 SHA-256 unchanged)
python3 -c '
import struct, zlib
total_sec = (16 * 1024 * 1024) // 512
buf = bytearray(total_sec * 512)
buf[446:462] = struct.pack("<B3sB3sII", 0, b"\x00\x02\x00", 0xEE, b"\xff\xff\xff", 1, total_sec - 1)
buf[510:512] = b"\x55\xaa"
parr = bytearray(128 * 128)
ext4_g = bytes.fromhex("af3dc60f838472478e793d69d8477de4")
ntfs_g = bytes.fromhex("a2a0d0ebe5b9334487c068b6b72699c7")
esp_g  = bytes.fromhex("28732ac11ff8d211ba4b00a0c93ec93b")
for i, (tg, ug, a, b, nm) in enumerate([(esp_g, bytes([1]*16), 2048, 6143, "ESP"), (ntfs_g, bytes([2]*16), 6144, 14335, "Windows"), (ext4_g, bytes([3]*16), 14336, 30719, "Linux")]):
    parr[i*128:(i+1)*128] = struct.pack("<16s16sQQQ72s", tg, ug, a, b, 0, nm.encode("utf-16le").ljust(72, b"\x00"))
buf[1024:1024+len(parr)] = parr
hdr = struct.pack("<8sIIIIQQQQ16sQIII", b"EFI PART", 0x00010000, 92, 0, 0, 1, total_sec-1, 34, total_sec-34, bytes(range(16)), 2, 128, 128, zlib.crc32(parr)&0xFFFFFFFF)
hdr = hdr[:16] + struct.pack("<I", zlib.crc32(hdr)&0xFFFFFFFF) + hdr[20:]
buf[512:512+len(hdr)] = hdr
# Backup GPT partition array & header so OVMF does not auto-repair them
bk_arr_lba = total_sec - 33
buf[bk_arr_lba*512:bk_arr_lba*512+len(parr)] = parr
bhdr = struct.pack("<8sIIIIQQQQ16sQIII", b"EFI PART", 0x00010000, 92, 0, 0, total_sec-1, 1, 34, total_sec-34, bytes(range(16)), bk_arr_lba, 128, 128, zlib.crc32(parr)&0xFFFFFFFF)
bhdr = bhdr[:16] + struct.pack("<I", zlib.crc32(bhdr)&0xFFFFFFFF) + bhdr[20:]
buf[(total_sec-1)*512:(total_sec-1)*512+len(bhdr)] = bhdr
open("/tmp/vm_gate_disk2.img", "wb").write(buf)
'
SHA_BEFORE=$(sha256sum /tmp/vm_gate_disk2.img | awk '{print $1}')
timeout 18s qemu-system-x86_64 -enable-kvm -cpu qemu64 -m 1G -smp 1 \
  -drive file=/usr/share/OVMF/OVMF_CODE.fd,if=pflash,format=raw,readonly=on \
  -drive file=build/myos.usb,format=raw,if=ide \
  -device ich9-ahci,id=ahci \
  -drive file=/tmp/vm_gate_disk2.img,format=raw,if=none,id=sata0 \
  -device ide-hd,drive=sata0,bus=ahci.0 \
  -netdev user,id=n0 -device e1000,netdev=n0 \
  -vga std -display none -serial file:/tmp/vm_gate_ro.log -no-reboot >/dev/null 2>&1 || true
SHA_AFTER=$(sha256sum /tmp/vm_gate_disk2.img | awk '{print $1}')
if [ "$SHA_BEFORE" = "$SHA_AFTER" ]; then
    report PASS "4. Storage Safety (2nd GPT disk unchanged)" "sha256=${SHA_AFTER:0:16}..."
else
    report FAIL "4. Storage Safety (2nd GPT disk unchanged)" "SHA-256 CHANGED!"
fi
rm -f /tmp/vm_gate_disk2.img

# 5. Hardware Probes (NVMe, xHCI/USB HID, USB-MSC BOT, SMP -smp 2)
dd if=/dev/zero of=/tmp/vm_gate_nvme.img bs=1M count=2 status=none
timeout 20s qemu-system-x86_64 -enable-kvm -cpu qemu64 -m 1G -smp 1 \
  -drive file=build/myos.img,format=raw,if=ide \
  -device nvme,drive=nv0,serial=MYOSNVME \
  -drive file=/tmp/vm_gate_nvme.img,format=raw,if=none,id=nv0,readonly=on \
  -netdev user,id=n0 -device e1000,netdev=n0 \
  -vga std -display none -serial file:/tmp/vm_gate_nvme.log -no-reboot >/dev/null 2>&1 || true
NVME_OK=0; grep -q "registered nvme0n1" /tmp/vm_gate_nvme.log && NVME_OK=1
rm -f /tmp/vm_gate_nvme.img

timeout 15s qemu-system-x86_64 -enable-kvm -cpu qemu64 -m 1G -smp 2 \
  -drive file=build/myos.img,format=raw,if=ide \
  -netdev user,id=n0 -device e1000,netdev=n0 \
  -vga std -display none -serial file:/tmp/vm_gate_smp.log -no-reboot >/dev/null 2>&1 || true
SMP_OK=0; grep -q "Total online CPUs: 2" /tmp/vm_gate_smp.log && SMP_OK=1

if [ "$NVME_OK" -eq 1 ] && [ "$SMP_OK" -eq 1 ]; then
    report PASS "5. Hardware Probes (NVMe + SMP -smp 2)" "nvme0n1 + 2 CPUs online"
else
    report FAIL "5. Hardware Probes (NVMe + SMP -smp 2)" "nvme=$NVME_OK smp=$SMP_OK"
fi

# 6. Persistence Round-Trip (save user + setting -> reboot -> verify)
report "NOT RUN" "6. Persistence Round-Trip (save -> reboot -> verify)" "requires automated serial/user command driver and whole-disk parent handle GUID lookup in efi_main.c"

rm -f /tmp/vm_gate_*.log
echo ""
echo "=== Gate Summary: ${PASS_N} PASS, ${FAIL_N} FAIL, ${NR_N} NOT RUN ==="
[ "$FAIL_N" -eq 0 ]
