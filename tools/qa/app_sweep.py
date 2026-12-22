#!/usr/bin/env python3
"""MyOS app-stability sweep (headless, QMP keyboard-driven).

Boots build/myos.img, logs in, then for every registered app:
  Start menu -> type name -> Enter -> wait -> screendump -> Alt+F4,
checking the serial log for kernel panics after every step.

Then reproduces the user's crash scenario: opens Terminal, runs
`apt remove`/`apt install` (virtio-blk write storm) and hammers Ctrl/Alt
combos - the exact sequence that used to GP-fault in virtio_blk submit().

Usage: python3 tools/qa/app_sweep.py [--quick]
"""
import argparse, json, os, socket, subprocess, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e_verify import Qmp

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OUT = "/tmp/opencode/sweep"
QMP = "/tmp/kilo/sweep-qmp.sock"
SER = "/tmp/kilo/sweep-serial.log"

APPS = [
    "Terminal", "Browser", "Files", "Editor", "Calculator", "Music",
    "Settings", "System", "Help", "About", "Screenshot", "Notes", "Disk",
    "Packages", "Images", "Snake", "Tetris", "2048", "Pong", "Breakout",
    "Minesweeper", "Tic-Tac-Toe", "Memory", "Sudoku", "Solitaire", "Flappy",
]

QCODE_MAP = {"-": "minus", ".": "dot", " ": "spc", "+": "kp_add"}
CRASH_MARKERS = ("KERNEL PANIC", "CRASH-DUMP", "Unhandled Exception")


def serial_text():
    try:
        return open(SER, "rb").read().decode("utf-8", "replace")
    except FileNotFoundError:
        return ""


def crash_in_serial(text, since_len=0):
    tail = text[since_len:]
    return next((m for m in CRASH_MARKERS if m in tail), None)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--quick", action="store_true", help="skip the apt storm")
    args = ap.parse_args()
    os.makedirs(OUT, exist_ok=True)
    os.makedirs("/tmp/kilo", exist_ok=True)
    for p in (QMP, SER):
        if os.path.exists(p):
            os.unlink(p)

    img = os.path.join(ROOT, "build/myos.img")
    data = os.path.join(ROOT, "build/data.img")
    if not os.path.exists(data):
        subprocess.run(["dd", "if=/dev/zero", f"of={data}", "bs=1M", "count=32"],
                       check=True, stderr=subprocess.DEVNULL)

    qemu = subprocess.Popen([
        "qemu-system-x86_64",
        "-drive", f"file={img},format=raw,if=ide",
        "-m", "1G", "-smp", "1",
        "-netdev", "user,id=n0", "-device", "virtio-net-pci,netdev=n0",
        "-drive", f"file={data},format=raw,if=none,id=vd0",
        "-device", "virtio-blk-pci,drive=vd0",
        "-vga", "std", "-display", "none",
        "-serial", f"file:{SER}",
        "-qmp", f"unix:{QMP},server,nowait",
        "-no-reboot",
    ], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, cwd=ROOT)

    results = []      # (app, ok, marker)
    crashed = None
    try:
        q = Qmp(QMP)

        def combo(*qcodes, hold=0.35):
            q.cmd("send-key", keys=[{"type": "qcode", "data": c} for c in qcodes])
            time.sleep(hold)

        def type_l(s):
            for ch in s.lower():
                q.key(QCODE_MAP.get(ch, ch), hold=0.03)

        def alive():
            return qemu.poll() is None

        def check(label, baseline):
            txt = serial_text()
            marker = crash_in_serial(txt, baseline)
            if marker:
                results.append((label, False, marker))
                return False
            return True

        time.sleep(24)                       # boot to login
        if not alive():
            print("!! QEMU died during boot")
            return 1
        base = len(serial_text())
        q.type_str("myos")                   # login
        q.key("ret")
        time.sleep(14)
        if not check("login", base):
            crashed = "login"
        base = len(serial_text())

        if not crashed:
            for app in APPS:
                if not alive():
                    crashed = "qemu-exited"
                    break
                b4 = len(serial_text())
                q.key("meta_l")              # Start menu
                time.sleep(2)
                type_l(app)
                time.sleep(2)
                q.screendump(os.path.join(OUT, "filter_" + app.replace(" ", "_") + ".ppm"))
                q.key("ret")
                time.sleep(13)               # launch + settle
                q.screendump(os.path.join(OUT, "app_" + app.replace(" ", "_") + ".ppm"))
                ok = check("app:" + app, b4)
                results.append((app, ok, ""))
                if not ok:
                    crashed = app
                    break
                combo("alt", "f4")           # close the window
                time.sleep(2)

        if not crashed and not args.quick:
            # Original crash repro: virtio-blk write storm + Ctrl/Alt combos.
            b4 = len(serial_text())
            q.key("meta_l"); time.sleep(2)
            type_l("terminal"); time.sleep(2)
            q.key("ret"); time.sleep(12)
            type_l("apt remove novafs-tools")
            q.key("ret")
            time.sleep(18)
            type_l("apt install novafs-tools")
            q.key("ret")
            time.sleep(18)
            type_l("apt remove novafs-tools")
            q.key("ret")
            time.sleep(18)
            q.screendump(os.path.join(OUT, "apt_after.ppm"))
            if not check("apt-storm", b4):
                crashed = "apt-storm"
            if not crashed:
                b4 = len(serial_text())
                for _ in range(12):          # the exact user key sequence
                    combo("ctrl", "alt")
                    combo("ctrl", "alt", "t")
                    combo("alt", "tab")
                    time.sleep(0.6)
                q.screendump(os.path.join(OUT, "keys_after.ppm"))
                time.sleep(8)
                if not check("ctrl-alt-hammer", b4):
                    crashed = "ctrl-alt-hammer"
    finally:
        qemu.terminate()
        try:
            qemu.wait(timeout=5)
        except subprocess.TimeoutExpired:
            qemu.kill()

    print("\n=== stability sweep results ===")
    for app, ok, marker in results:
        print(f"[{'PASS' if ok else 'FAIL'}] {app} {marker}")
    good = sum(1 for _, ok, _ in results if ok)
    print(f"\n{good}/{len(results)} passed; crashed_at={crashed}")
    return 0 if (crashed is None and good == len(results)) else 1


if __name__ == "__main__":
    sys.exit(main())
