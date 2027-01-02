#!/usr/bin/env bash
# MyOS Criterion 6 Harness: 8-hour stress run + 100 forced power-offs during
# writes on disposable images in /tmp/ (NEVER touches physical disks).
#
# Resumable & logged:
#   State directory (default: /tmp/myos_c6_state) stores:
#     - stress.log        (append-only timestamped log)
#     - stress_elapsed_s  (accumulated stress seconds, target default 28800 = 8h)
#     - poweroff_done     (completed forced power-offs, target default 100)
#     - boot.img          (disposable 68 MiB GPT image: P1=ESP, P2=MYOS_CFG)
#
# Usage:
#   ./scripts/stress_poweroff.sh                          # full 8h + 100 power-offs
#   ./scripts/stress_poweroff.sh --stress-seconds 60 --poweroffs 3  # smoke test
#   ./scripts/stress_poweroff.sh --state-dir /path/to/dir # custom resume dir
set -u

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT" || exit 1

STATE_DIR="/tmp/myos_c6_state"
STRESS_TARGET=28800   # 8 hours
POWEROFF_TARGET=100

while [ $# -gt 0 ]; do
    case "$1" in
        --state-dir)      STATE_DIR="$2"; shift 2 ;;
        --stress-seconds) STRESS_TARGET="$2"; shift 2 ;;
        --poweroffs)      POWEROFF_TARGET="$2"; shift 2 ;;
        *) echo "Unknown arg: $1"; exit 2 ;;
    esac
done

if [ ! -f /usr/share/OVMF/OVMF_CODE.fd ] || [ ! -f build/esp.img ]; then
    echo "NOT RUN | OVMF_CODE.fd or build/esp.img missing"
    exit 2
fi

mkdir -p "$STATE_DIR"
LOG="$STATE_DIR/stress.log"
BOOT_IMG="$STATE_DIR/boot.img"
ELAPSED_FILE="$STATE_DIR/stress_elapsed_s"
PO_FILE="$STATE_DIR/poweroff_done"

[ -f "$ELAPSED_FILE" ] || echo 0 > "$ELAPSED_FILE"
[ -f "$PO_FILE" ] || echo 0 > "$PO_FILE"

log() {
    printf "[%s] %s\n" "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$*" | tee -a "$LOG"
}

if [ ! -f "$BOOT_IMG" ]; then
    log "Creating disposable 68 MiB GPT image at $BOOT_IMG"
    python3 - "$BOOT_IMG" <<'PYEOF'
import struct, sys, zlib
out = sys.argv[1]
esp_data = open("build/esp.img", "rb").read()
esp_secs = (len(esp_data) + 511) // 512
total_sec = 68 * 1024 * 2
buf = bytearray(total_sec * 512)
buf[446:462] = struct.pack("<B3sB3sII", 0, b"\x00\x02\x00", 0xEE, b"\xff\xff\xff", 1, total_sec - 1)
buf[510:512] = b"\x55\xaa"
esp_start, esp_end = 2048, 2048 + esp_secs - 1
cfg_start, cfg_end = esp_end + 1, esp_end + 8192
esp_type = bytes.fromhex("28732ac11ff8d211ba4b00a0c93ec93b")
cfg_type = bytes([0x4D,0x59,0x4F,0x53,0x43,0x46,0x47,0x31,0x9A,0xBC,0x01,0x02,0x03,0x04,0x05,0x06])
cfg_uniq = bytes([0x55,0x4E,0x49,0x51,0x4D,0x59,0x4F,0x53,0x80,0x01,0x10,0x20,0x30,0x40,0x50,0x60])
disk_guid = bytes([0xA1,0xB2,0xC3,0xD4,0xE5,0xF6,0x47,0x18,0x99,0xAA,0xBB,0xCC,0xDD,0xEE,0xFF,0x01])
parr = bytearray(128 * 128)
parr[0:128]   = struct.pack("<16s16sQQQ72s", esp_type, bytes([0xE1]*16), esp_start, esp_end, 0, "ESP".encode("utf-16le").ljust(72, b"\x00"))
parr[128:256] = struct.pack("<16s16sQQQ72s", cfg_type, cfg_uniq, cfg_start, cfg_end, 0, "MYOS_CFG".encode("utf-16le").ljust(72, b"\x00"))
buf[1024:1024+len(parr)] = parr
hdr = struct.pack("<8sIIIIQQQQ16sQIII", b"EFI PART", 0x00010000, 92, 0, 0, 1, total_sec-1, 34, total_sec-34, disk_guid, 2, 128, 128, zlib.crc32(parr)&0xFFFFFFFF)
hdr = hdr[:16] + struct.pack("<I", zlib.crc32(hdr)&0xFFFFFFFF) + hdr[20:]
buf[512:512+len(hdr)] = hdr
ba = total_sec - 33
buf[ba*512:ba*512+len(parr)] = parr
bh = struct.pack("<8sIIIIQQQQ16sQIII", b"EFI PART", 0x00010000, 92, 0, 0, total_sec-1, 1, 34, total_sec-34, disk_guid, ba, 128, 128, zlib.crc32(parr)&0xFFFFFFFF)
bh = bh[:16] + struct.pack("<I", zlib.crc32(bh)&0xFFFFFFFF) + bh[20:]
buf[(total_sec-1)*512:(total_sec-1)*512+len(bh)] = bh
buf[esp_start*512:esp_start*512+len(esp_data)] = esp_data
open(out, "wb").write(buf)
PYEOF
fi

log "=== Criterion 6 start (commit=$(git rev-parse --short HEAD) state=$STATE_DIR stress_target=${STRESS_TARGET}s poweroff_target=${POWEROFF_TARGET}) ==="

# Phase A: Resumable stress run
ELAPSED=$(cat "$ELAPSED_FILE")
if [ "$ELAPSED" -lt "$STRESS_TARGET" ]; then
    REMAIN=$((STRESS_TARGET - ELAPSED))
    log "Phase A (stress): resuming at ${ELAPSED}s / ${STRESS_TARGET}s (${REMAIN}s remaining)"
    python3 - "$BOOT_IMG" "$ELAPSED_FILE" "$STRESS_TARGET" "$LOG" <<'PYEOF' || exit 1
import os, select, subprocess, sys, time
boot_img, elapsed_file, target_s, log_path = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4]
elapsed = int(open(elapsed_file).read().strip() or "0")
def llog(msg):
    line = f"[{time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())}] {msg}\n"
    open(log_path, "a").write(line)
    print(line, end="", flush=True)
def send_line(proc, s):
    for ch in (s + "\n"):
        proc.stdin.write(ch.encode("ascii"))
        proc.stdin.flush()
        time.sleep(0.03)

proc = subprocess.Popen(
    [
        "qemu-system-x86_64", "-enable-kvm", "-cpu", "qemu64", "-m", "1G", "-smp", "1",
        "-drive", "file=/usr/share/OVMF/OVMF_CODE.fd,if=pflash,format=raw,readonly=on",
        "-drive", f"file={boot_img},format=raw,if=ide",
        "-netdev", "user,id=n0", "-device", "e1000,netdev=n0",
        "-vga", "std", "-display", "none", "-serial", "stdio", "-no-reboot"
    ],
    stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, bufsize=0
)
fd = proc.stdout.fileno()
buf = b""
ready = False
start_t = time.time()
last_hb = 0.0
last_chk = start_t
pending_pong = False
pong_sent_t = 0.0
hb_n = 0
try:
    while elapsed < target_s:
        r, _, _ = select.select([fd], [], [], 0.5)
        if r:
            chunk = os.read(fd, 4096)
            if not chunk:
                llog("FAIL Phase A: QEMU exited unexpectedly")
                sys.exit(1)
            buf += chunk
            if len(buf) > 65536:
                buf = buf[-32768:]
            text = buf.decode("utf-8", "replace")
            if "KERNEL PANIC" in text or "Exception Type" in text or "#GP" in text:
                llog("FAIL Phase A: panic/#GP detected in serial output")
                sys.exit(1)
            if not ready and "[GUI] Desktop running" in text:
                ready = True
                llog("Phase A: desktop running, starting periodic stress loop")
            if pending_pong and "[DBG] pong" in text[text.rfind("ping") if "ping" in text else 0:]:
                pending_pong = False
        now = time.time()
        if ready and (now - last_hb) >= 15.0:
            hb_n += 1
            if hb_n % 4 == 0:
                send_line(proc, f"persistsave stressu stressp {hb_n % 4} {(hb_n % 8) + 1}")
            elif hb_n % 2 == 0:
                send_line(proc, "dbmem")
            else:
                send_line(proc, "ping")
                pending_pong = True
                pong_sent_t = now
            last_hb = now
        if pending_pong and (now - pong_sent_t) > 15.0:
            llog("FAIL Phase A: serial hang (no pong within 15s)")
            sys.exit(1)
        if (now - last_chk) >= 10.0:
            elapsed += int(now - last_chk)
            last_chk = now
            open(elapsed_file, "w").write(str(min(elapsed, target_s)) + "\n")
            if elapsed % 300 < 10 or elapsed >= target_s:
                llog(f"Phase A progress: {min(elapsed, target_s)}s / {target_s}s (hb={hb_n})")
finally:
    proc.terminate()
    try:
        proc.wait(timeout=3)
    except Exception:
        proc.kill()
        proc.wait(timeout=2)
open(elapsed_file, "w").write(str(min(elapsed, target_s)) + "\n")
llog(f"Phase A PASS: {min(elapsed, target_s)}s / {target_s}s completed cleanly")
PYEOF
fi

# Phase B: 100 forced power-offs during writes + recovery check
PO_DONE=$(cat "$PO_FILE")
if [ "$PO_DONE" -lt "$POWEROFF_TARGET" ]; then
    log "Phase B (power-offs): resuming at ${PO_DONE} / ${POWEROFF_TARGET}"
    python3 - "$BOOT_IMG" "$PO_FILE" "$POWEROFF_TARGET" "$LOG" <<'PYEOF' || exit 1
import os, select, subprocess, sys, time
boot_img, po_file, target_n, log_path = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4]
done = int(open(po_file).read().strip() or "0")
def llog(msg):
    line = f"[{time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())}] {msg}\n"
    open(log_path, "a").write(line)
    print(line, end="", flush=True)
def send_line(proc, s):
    for ch in (s + "\n"):
        proc.stdin.write(ch.encode("ascii"))
        proc.stdin.flush()
        time.sleep(0.03)
def launch():
    return subprocess.Popen(
        [
            "qemu-system-x86_64", "-enable-kvm", "-cpu", "qemu64", "-m", "1G", "-smp", "1",
            "-drive", "file=/usr/share/OVMF/OVMF_CODE.fd,if=pflash,format=raw,readonly=on",
            "-drive", f"file={boot_img},format=raw,if=ide",
            "-netdev", "user,id=n0", "-device", "e1000,netdev=n0",
            "-vga", "std", "-display", "none", "-serial", "stdio", "-no-reboot"
        ],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, bufsize=0
    )

for i in range(done + 1, target_n + 1):
    # Step 1: boot, commit a known-good sentinel user+setting, then SIGKILL mid-way
    # through a SECOND write to simulate a hard power-off during active I/O.
    sen_user, sen_pass, sen_theme, sen_mouse = "senuser", "senpass42", 3, 7
    new_theme, new_mouse = (i % 4), (i % 8) + 1
    p = launch()
    fd = p.stdout.fileno()
    buf = b""
    stage1 = 0
    sentinel_saved = False
    deadline = time.time() + 32
    try:
        while time.time() < deadline:
            r, _, _ = select.select([fd], [], [], 0.1)
            if r:
                c = os.read(fd, 4096)
                if not c:
                    break
                buf += c
                t = buf.decode("utf-8", "replace")
                if stage1 == 0 and "[GUI] Desktop running" in t:
                    time.sleep(0.3)
                    send_line(p, f"persistsave {sen_user} {sen_pass} {sen_theme} {sen_mouse}")
                    stage1 = 1
                elif stage1 == 1 and "[PERSIST] SAVE ok=1" in t:
                    sentinel_saved = True
                    # Start a second write (reuse 'pouser' so 100 cycles never exhaust AUTH_MAX_USERS=16)
                    send_line(p, f"persistsave pouser popass {new_theme} {new_mouse}")
                    time.sleep(0.05 + (i % 5) * 0.05)
                    p.kill()
                    break
    finally:
        if p.poll() is None:
            p.kill()
        p.wait(timeout=3)

    if not sentinel_saved:
        open(os.path.join(os.path.dirname(log_path), f"fail_po_pre_{i}.log"), "wb").write(buf)
        llog(f"FAIL Phase B cycle {i}/{target_n}: sentinel save failed before power-off")
        sys.exit(1)

    # Step 2: reboot same disposable image and STRICTLY verify:
    #   (a) sentinel user & setting survived intact (not lost or corrupted)
    #   (b) [NOVAFS] fsck OK and myos_cfg mounted cleanly
    #   (c) zero kernel panics / #GP
    #   (d) a follow-up persistsave still succeeds (storage remains writable)
    p2 = launch()
    fd2 = p2.stdout.fileno()
    buf2 = b""
    stage = 0
    verify_ok = False
    resave_ok = False
    rec_ok = False
    deadline2 = time.time() + 35
    try:
        while time.time() < deadline2:
            r, _, _ = select.select([fd2], [], [], 0.2)
            if r:
                c = os.read(fd2, 4096)
                if not c:
                    break
                buf2 += c
                t2 = buf2.decode("utf-8", "replace")
                if "KERNEL PANIC" in t2 or "Exception Type" in t2 or "#GP" in t2:
                    rec_ok = False
                    break
                if stage == 0 and "[GUI] Desktop running" in t2:
                    time.sleep(0.3)
                    send_line(p2, f"persistverify {sen_user} {sen_pass} {sen_theme} {sen_mouse}")
                    stage = 1
                elif stage == 1 and "[PERSIST] VERIFY ok=" in t2:
                    import re
                    vidx = t2.find("[PERSIST] VERIFY ok=")
                    if "\n" not in t2[vidx:]:
                        continue
                    vline = t2[vidx:t2.find("\n", vidx)].strip()
                    m = re.search(r"ok=(\d+).*?user_ok=(\d+).*?cfg_rc=(-?\d+).*?theme=(-?\d+).*?mouse=(\d+)", vline)
                    if m:
                        u_ok = int(m.group(2))
                        c_rc = int(m.group(3))
                        got_t = int(m.group(4))
                        got_m = int(m.group(5))
                        valid_cfg = (c_rc == 0) and ((got_t, got_m) in ((sen_theme, sen_mouse), (new_theme, new_mouse)))
                        if u_ok == 1 and valid_cfg:
                            verify_ok = True
                            time.sleep(0.25)
                            send_line(p2, f"persistsave {sen_user} {sen_pass} {sen_theme} {sen_mouse}")
                            stage = 2
                        else:
                            llog(f"FAIL Phase B cycle {i}/{target_n}: {vline} (expected ({sen_theme},{sen_mouse}) or ({new_theme},{new_mouse}))")
                            verify_ok = False
                            break
                    else:
                        llog(f"FAIL Phase B cycle {i}/{target_n}: unparseable verify line: {vline}")
                        verify_ok = False
                        break
                elif stage == 2 and "[PERSIST] SAVE ok=1" in t2:
                    resave_ok = True
                    rec_ok = verify_ok and resave_ok and ("[NOVAFS] fsck OK" in t2) and ("myos_cfg" in t2)
                    break
    finally:
        p2.terminate()
        try:
            p2.wait(timeout=3)
        except Exception:
            p2.kill()
            p2.wait(timeout=2)

    if not rec_ok:
        open(os.path.join(os.path.dirname(log_path), f"fail_po_{i}.log"), "wb").write(buf2)
        llog(f"FAIL Phase B cycle {i}/{target_n}: verify_ok={int(verify_ok)} resave_ok={int(resave_ok)} unrecoverable or corrupted")
        sys.exit(1)
    open(po_file, "w").write(str(i) + "\n")
    if i == 1 or i % 5 == 0 or i == target_n:
        llog(f"Phase B progress: {i} / {target_n} forced power-offs recovered (user+setting intact)")
llog(f"Phase B PASS: {target_n}/{target_n} forced power-offs recovered cleanly (user+setting intact)")
PYEOF
fi

log "=== Criterion 6 PASS (stress=${STRESS_TARGET}s poweroffs=${POWEROFF_TARGET}) ==="
