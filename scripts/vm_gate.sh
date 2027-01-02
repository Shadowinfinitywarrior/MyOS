#!/usr/bin/env bash
# MyOS Virtual Exit Gate — evaluates the six agreed virtual exit criteria
# strictly against QEMU and disposable images in /tmp/ (never touches physical
# disks). Existing quick checks are kept under Preliminary Checks only.
# Anything not actually tested prints NOT RUN, never PASS.
#
# Usage:
#   ./scripts/vm_gate.sh                 # prelim + criterion 2 (persistence + 2nd disk SHA-256)
#   ./scripts/vm_gate.sh --run-50-boots  # also execute criterion 1 (50 OVMF cold boots)
set -u

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT" || exit 1

RUN_50_BOOTS=0
for arg in "$@"; do
    case "$arg" in
        --run-50-boots) RUN_50_BOOTS=1 ;;
    esac
done

PASS_N=0
FAIL_N=0
NR_N=0
report() {
    local status="$1" label="$2" detail="${3:-}"
    printf "%-7s | %s" "$status" "$label"
    [ -n "$detail" ] && printf " -- %s" "$detail"
    printf "\n"
    case "$status" in
        PASS) PASS_N=$((PASS_N+1)) ;;
        FAIL) FAIL_N=$((FAIL_N+1)) ;;
        *)    NR_N=$((NR_N+1)) ;;
    esac
}

echo "=== MyOS Preliminary Checks (rt/scheduler @ $(git rev-parse --short HEAD)) ==="

# P1. Build (ELF64, NOBITS .bss, < 3.2 MiB)
if make -j4 build/myos.img build/myos.usb >/tmp/vm_gate_build.log 2>&1; then
    KSIZE=$(stat -c %s build/kernel.bin)
    if file build/kernel.elf | grep -q "ELF 64-bit LSB executable, x86-64" && \
       readelf -S build/kernel.elf | grep -q "\.bss.*NOBITS" && \
       [ "$KSIZE" -lt 3355443 ]; then
        report PASS "P1. Build (ELF64, NOBITS .bss, <3.2 MiB)" "kernel.bin=${KSIZE} bytes"
    else
        report FAIL "P1. Build (ELF64, NOBITS .bss, <3.2 MiB)" "binary check failed (${KSIZE} bytes)"
    fi
else
    report FAIL "P1. Build (ELF64, NOBITS .bss, <3.2 MiB)" "make failed (see /tmp/vm_gate_build.log)"
fi

# P2. BIOS KVM Boot & Self-Tests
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
    report PASS "P2. BIOS KVM Boot & Self-Tests" "zero panics, zero create errors"
else
    report FAIL "P2. BIOS KVM Boot & Self-Tests" "check /tmp/vm_gate_bios.log"
fi

# P3. Single OVMF UEFI Boot (zero #GP)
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
        GUID_NOTE="GUID unavailable (stayed RO)"
        grep -q "Boot disk GPT GUID read OK" /tmp/vm_gate_uefi.log && GUID_NOTE="parent GPT GUID read OK"
        report PASS "P3. Single OVMF UEFI Boot (zero #GP)" "$GUID_NOTE"
    else
        report FAIL "P3. Single OVMF UEFI Boot (zero #GP)" "check /tmp/vm_gate_uefi.log"
    fi
else
    report "NOT RUN" "P3. Single OVMF UEFI Boot (zero #GP)" "OVMF or build/myos.usb missing"
fi

# P4. Hardware Probes (NVMe + SMP -smp 2)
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
    report PASS "P4. Hardware Probes (NVMe + SMP -smp 2)" "nvme0n1 + 2 CPUs online"
else
    report FAIL "P4. Hardware Probes (NVMe + SMP -smp 2)" "nvme=$NVME_OK smp=$SMP_OK"
fi

# Reset counters so the Gate Summary reports strictly the 6 agreed exit criteria
PASS_N=0
FAIL_N=0
NR_N=0
echo ""
echo "=== MyOS Virtual Exit Criteria (6 Agreed Criteria) ==="

# 1. 50 consecutive OVMF cold boots with no panic
if [ "$RUN_50_BOOTS" -eq 1 ] && [ -f /usr/share/OVMF/OVMF_CODE.fd ] && [ -f build/myos.usb ]; then
    OK_BOOTS=0
    BAD_BOOT=""
    for i in $(seq 1 50); do
        L="/tmp/vm_gate_c1_${i}.log"
        timeout 20s qemu-system-x86_64 -enable-kvm -cpu qemu64 -m 1G -smp 1 \
          -drive file=/usr/share/OVMF/OVMF_CODE.fd,if=pflash,format=raw,readonly=on \
          -drive file=build/myos.usb,format=raw,if=ide \
          -netdev user,id=n0 -device e1000,netdev=n0 \
          -vga std -display none -serial "file:${L}" -no-reboot >/dev/null 2>&1 || true
        if grep -q "Desktop running" "$L" && ! grep -qE "Exception Type|#GP|PANIC" "$L"; then
            OK_BOOTS=$((OK_BOOTS+1))
            rm -f "$L"
        else
            BAD_BOOT="$i"
            break
        fi
    done
    if [ "$OK_BOOTS" -eq 50 ]; then
        report PASS "1. 50 consecutive OVMF cold boots with no panic" "50/50 clean"
    else
        report FAIL "1. 50 consecutive OVMF cold boots with no panic" "failed at boot ${BAD_BOOT} (${OK_BOOTS}/50)"
    fi
else
    report "NOT RUN" "1. 50 consecutive OVMF cold boots with no panic" "pass --run-50-boots to execute"
fi

# 2. User and setting survive reboot; a second disk's SHA-256 is unchanged
if [ -f /usr/share/OVMF/OVMF_CODE.fd ] && [ -f build/esp.img ]; then
    rm -f /tmp/vm_gate_boot.img /tmp/vm_gate_disk2.img /tmp/vm_gate_c2_b1.log /tmp/vm_gate_c2_b2.log
    python3 - <<'PYEOF'
import os, struct, zlib

# Build disposable 68 MiB GPT boot disk: P1=ESP (build/esp.img), P2=MYOS_CFG (4 MiB)
esp_path = "build/esp.img"
esp_data = open(esp_path, "rb").read()
esp_secs = (len(esp_data) + 511) // 512
total_sec = 68 * 1024 * 2  # 68 MiB in 512B sectors
buf = bytearray(total_sec * 512)
# Protective MBR
buf[446:462] = struct.pack("<B3sB3sII", 0, b"\x00\x02\x00", 0xEE, b"\xff\xff\xff", 1, total_sec - 1)
buf[510:512] = b"\x55\xaa"

esp_start = 2048
esp_end   = esp_start + esp_secs - 1
cfg_start = esp_end + 1
cfg_end   = cfg_start + 8192 - 1  # 4 MiB

# Raw GPT GUID bytes matching MYOS_CFG_TYPE_GUID_INIT / MYOS_CFG_UNIQ_GUID_INIT
esp_type = bytes.fromhex("28732ac11ff8d211ba4b00a0c93ec93b")
esp_uniq = bytes([0xE1]*16)
cfg_type = bytes([0x4D,0x59,0x4F,0x53,0x43,0x46,0x47,0x31,0x9A,0xBC,0x01,0x02,0x03,0x04,0x05,0x06])
cfg_uniq = bytes([0x55,0x4E,0x49,0x51,0x4D,0x59,0x4F,0x53,0x80,0x01,0x10,0x20,0x30,0x40,0x50,0x60])
disk_guid = bytes([0xA1,0xB2,0xC3,0xD4,0xE5,0xF6,0x47,0x18,0x99,0xAA,0xBB,0xCC,0xDD,0xEE,0xFF,0x01])

parr = bytearray(128 * 128)
parr[0:128]   = struct.pack("<16s16sQQQ72s", esp_type, esp_uniq, esp_start, esp_end, 0, "ESP".encode("utf-16le").ljust(72, b"\x00"))
parr[128:256] = struct.pack("<16s16sQQQ72s", cfg_type, cfg_uniq, cfg_start, cfg_end, 0, "MYOS_CFG".encode("utf-16le").ljust(72, b"\x00"))

buf[1024:1024+len(parr)] = parr
hdr = struct.pack("<8sIIIIQQQQ16sQIII", b"EFI PART", 0x00010000, 92, 0, 0, 1, total_sec-1, 34, total_sec-34, disk_guid, 2, 128, 128, zlib.crc32(parr)&0xFFFFFFFF)
hdr = hdr[:16] + struct.pack("<I", zlib.crc32(hdr)&0xFFFFFFFF) + hdr[20:]
buf[512:512+len(hdr)] = hdr

bk_arr_lba = total_sec - 33
buf[bk_arr_lba*512:bk_arr_lba*512+len(parr)] = parr
bhdr = struct.pack("<8sIIIIQQQQ16sQIII", b"EFI PART", 0x00010000, 92, 0, 0, total_sec-1, 1, 34, total_sec-34, disk_guid, bk_arr_lba, 128, 128, zlib.crc32(parr)&0xFFFFFFFF)
bhdr = bhdr[:16] + struct.pack("<I", zlib.crc32(bhdr)&0xFFFFFFFF) + bhdr[20:]
buf[(total_sec-1)*512:(total_sec-1)*512+len(bhdr)] = bhdr

# Copy ESP contents into partition 1
buf[esp_start*512:esp_start*512+len(esp_data)] = esp_data
open("/tmp/vm_gate_boot.img", "wb").write(buf)

# Build disposable 16 MiB second GPT disk with ESP/NTFS/ext4 + valid backup GPT
t2 = (16 * 1024 * 1024) // 512
b2 = bytearray(t2 * 512)
b2[446:462] = struct.pack("<B3sB3sII", 0, b"\x00\x02\x00", 0xEE, b"\xff\xff\xff", 1, t2 - 1)
b2[510:512] = b"\x55\xaa"
p2 = bytearray(128 * 128)
ext4_g = bytes.fromhex("af3dc60f838472478e793d69d8477de4")
ntfs_g = bytes.fromhex("a2a0d0ebe5b9334487c068b6b72699c7")
for i, (tg, ug, a, b, nm) in enumerate([(esp_type, bytes([1]*16), 2048, 6143, "ESP"), (ntfs_g, bytes([2]*16), 6144, 14335, "Windows"), (ext4_g, bytes([3]*16), 14336, 30719, "Linux")]):
    p2[i*128:(i+1)*128] = struct.pack("<16s16sQQQ72s", tg, ug, a, b, 0, nm.encode("utf-16le").ljust(72, b"\x00"))
b2[1024:1024+len(p2)] = p2
h2 = struct.pack("<8sIIIIQQQQ16sQIII", b"EFI PART", 0x00010000, 92, 0, 0, 1, t2-1, 34, t2-34, bytes(range(16)), 2, 128, 128, zlib.crc32(p2)&0xFFFFFFFF)
h2 = h2[:16] + struct.pack("<I", zlib.crc32(h2)&0xFFFFFFFF) + h2[20:]
b2[512:512+len(h2)] = h2
ba2 = t2 - 33
b2[ba2*512:ba2*512+len(p2)] = p2
bh2 = struct.pack("<8sIIIIQQQQ16sQIII", b"EFI PART", 0x00010000, 92, 0, 0, t2-1, 1, 34, t2-34, bytes(range(16)), ba2, 128, 128, zlib.crc32(p2)&0xFFFFFFFF)
bh2 = bh2[:16] + struct.pack("<I", zlib.crc32(bh2)&0xFFFFFFFF) + bh2[20:]
b2[(t2-1)*512:(t2-1)*512+len(bh2)] = bh2
open("/tmp/vm_gate_disk2.img", "wb").write(b2)
PYEOF

    SHA_BEFORE=$(sha256sum /tmp/vm_gate_disk2.img | awk '{print $1}')
    C2_RESULT=$(python3 - <<'PYEOF'
import os, select, subprocess, time

def run_boot(cmd_str, expect_str, log_path, timeout_s=28):
    proc = subprocess.Popen(
        [
            "qemu-system-x86_64", "-enable-kvm", "-cpu", "qemu64", "-m", "1G", "-smp", "1",
            "-drive", "file=/usr/share/OVMF/OVMF_CODE.fd,if=pflash,format=raw,readonly=on",
            "-drive", "file=/tmp/vm_gate_boot.img,format=raw,if=ide",
            "-device", "ich9-ahci,id=ahci",
            "-drive", "file=/tmp/vm_gate_disk2.img,format=raw,if=none,id=sata0",
            "-device", "ide-hd,drive=sata0,bus=ahci.0",
            "-netdev", "user,id=n0", "-device", "e1000,netdev=n0",
            "-vga", "std", "-display", "none", "-serial", "stdio", "-no-reboot"
        ],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, bufsize=0
    )
    buf = b""
    sent = False
    ok = False
    deadline = time.time() + timeout_s
    fd = proc.stdout.fileno()
    try:
        while time.time() < deadline:
            r, _, _ = select.select([fd], [], [], 0.2)
            if r:
                chunk = os.read(fd, 4096)
                if not chunk:
                    break
                buf += chunk
                text = buf.decode("utf-8", "replace")
                if not sent and "[GUI] Desktop running" in text:
                    time.sleep(0.5)
                    for ch in (cmd_str + "\n"):
                        proc.stdin.write(ch.encode("ascii"))
                        proc.stdin.flush()
                        time.sleep(0.02)
                    sent = True
                if sent and expect_str in text:
                    ok = True
                    break
    finally:
        open(log_path, "wb").write(buf)
        proc.terminate()
        try:
            proc.wait(timeout=3)
        except Exception:
            proc.kill()
            proc.wait(timeout=2)
    text = buf.decode("utf-8", "replace")
    if "PANIC" in text or "Exception Type" in text:
        return False
    return ok

b1 = run_boot("persistsave gateuser gatepass42 3 7", "[PERSIST] SAVE ok=1", "/tmp/vm_gate_c2_b1.log")
b2 = run_boot("persistverify gateuser gatepass42 3 7", "[PERSIST] VERIFY ok=1", "/tmp/vm_gate_c2_b2.log") if b1 else False
print(f"b1={int(b1)} b2={int(b2)}")
PYEOF
)
    SHA_AFTER=$(sha256sum /tmp/vm_gate_disk2.img | awk '{print $1}')
    if [ "$C2_RESULT" = "b1=1 b2=1" ] && [ "$SHA_BEFORE" = "$SHA_AFTER" ]; then
        report PASS "2. User and setting survive reboot; a second disk's SHA-256 is unchanged" "save=OK verify=OK disk2=${SHA_AFTER:0:16}..."
    else
        report FAIL "2. User and setting survive reboot; a second disk's SHA-256 is unchanged" "${C2_RESULT} sha_match=$([ "$SHA_BEFORE" = "$SHA_AFTER" ] && echo 1 || echo 0)"
    fi
    rm -f /tmp/vm_gate_boot.img /tmp/vm_gate_disk2.img
else
    report "NOT RUN" "2. User and setting survive reboot; a second disk's SHA-256 is unchanged" "OVMF or build/esp.img missing"
fi

# 3. Fully usable on GOP only (-vga none -device ramfb)
report "NOT RUN" "3. Fully usable on GOP only (-vga none -device ramfb)" "no automated GOP-only usability harness wired"

# 4. USB keyboard and mouse work with PS/2 disabled
report "NOT RUN" "4. USB keyboard and mouse work with PS/2 disabled" "no automated USB HID input test with PS/2 disabled wired"

# 5. A crashing ring 3 program leaves the desktop running
report "NOT RUN" "5. A crashing ring 3 program leaves the desktop running" "no automated ring 3 crash + desktop survival check wired"

# 6. 8-hour stress run plus 100 forced power-offs during writes on disposable images, with no unrecoverable filesystem
report "NOT RUN" "6. 8-hour stress run plus 100 forced power-offs during writes on disposable images, with no unrecoverable filesystem" "long-duration stress and power-cut harness not executed"

rm -f /tmp/vm_gate_build.log /tmp/vm_gate_bios.log /tmp/vm_gate_uefi.log /tmp/vm_gate_nvme.log /tmp/vm_gate_smp.log
echo ""
echo "=== Virtual Exit Criteria Summary: ${PASS_N} PASS, ${FAIL_N} FAIL, ${NR_N} NOT RUN ==="
[ "$FAIL_N" -eq 0 ]
