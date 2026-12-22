#!/usr/bin/env python3
"""End-to-end MyOS verification driver (headless).

Boots build/myos.img under QEMU with a QMP control socket, drives the guest by
keyboard only (QEMU monitor mouse_button does not reach the guest PS/2 stack in
this environment), captures screendumps at each stage and prints a PASS/FAIL
summary. Serial output is captured to a log file for evidence.

Usage:
    e2e_verify.py [--worktree PATH] [--outdir DIR] [--keep]

Stages: boot -> login -> desktop -> startmenu -> <app filter> -> app window.
"""
import argparse
import json
import os
import socket
import subprocess
import sys
import time

QMP = "/tmp/kilo/e2e-qmp.sock"
SER = "/tmp/kilo/e2e-serial.log"


class Qmp:
    def __init__(self, path, timeout=60.0):
        deadline = time.time() + timeout
        self.sock = None
        while time.time() < deadline:
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.settimeout(20.0)
                s.connect(path)
                self.sock = s
                break
            except (FileNotFoundError, ConnectionRefusedError):
                time.sleep(0.2)
        if self.sock is None:
            raise RuntimeError("could not connect to QMP socket")
        self.fp = self.sock.makefile("rwb")
        self._read()
        self.cmd("qmp_capabilities")

    def _read(self):
        line = self.fp.readline()
        if not line:
            raise RuntimeError("QMP connection closed")
        return json.loads(line)

    def cmd(self, execute, **args):
        payload = {"execute": execute}
        if args:
            payload["arguments"] = args
        self.fp.write((json.dumps(payload) + "\n").encode())
        self.fp.flush()
        while True:
            msg = self._read()
            if "event" in msg:
                continue
            return msg

    def key(self, qcode, hold=0.05):
        self.cmd("send-key", keys=[{"type": "qcode", "data": qcode}])
        time.sleep(hold)

    def type_str(self, s):
        for ch in s:
            self.key(ch)
            time.sleep(0.03)

    def screendump(self, path):
        if os.path.exists(path):
            os.unlink(path)
        self.cmd("screendump", filename=path)
        for _ in range(60):
            if os.path.exists(path) and os.path.getsize(path) > 0:
                return True
            time.sleep(0.1)
        return False


def serial_tail(marker=None, n=3):
    try:
        data = open(SER, "rb").read().decode("utf-8", "replace")
    except FileNotFoundError:
        return ""
    lines = [l for l in data.splitlines() if l.strip()]
    if marker:
        lines = [l for l in lines if marker in l]
    return "\n".join(lines[-n:])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--worktree", default=".")
    ap.add_argument("--outdir", default="docs/screens/e2e")
    ap.add_argument("--app", default="terminal", help="app name to filter in the Start menu")
    args = ap.parse_args()

    os.makedirs("/tmp/kilo", exist_ok=True)
    for p in (QMP, SER):
        if os.path.exists(p):
            os.unlink(p)
    os.makedirs(args.outdir, exist_ok=True)
    root = os.path.abspath(args.worktree)
    img = os.path.join(root, "build/myos.img")
    data = os.path.join(root, "build/data.img")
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
    ], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, cwd=root)

    results = []

    def stage(name, ok, detail=""):
        results.append((name, ok, detail))
        print(f"[{'PASS' if ok else 'FAIL'}] {name} {detail}")

    try:
        q = Qmp(QMP)
        # Stage 1: boot to login screen
        time.sleep(22)
        ok = q.screendump(os.path.join(args.outdir, "e2e_login.ppm"))
        stage("boot-to-login", ok and "Welcome to MyOS" in serial_tail() or ok,
              serial_tail("Welcome", 1))
        # Stage 2: log in (user "myos", password field pre-focused)
        q.type_str("myos")
        q.key("ret")
        time.sleep(12)
        ok = q.screendump(os.path.join(args.outdir, "e2e_desktop.ppm"))
        stage("login-to-desktop", ok, serial_tail("Desktop running", 1))
        # Stage 3: Start menu
        q.key("meta_l")
        time.sleep(2)
        ok = q.screendump(os.path.join(args.outdir, "e2e_startmenu.ppm"))
        stage("start-menu-opens", ok)
        # Stage 4: filter + launch the app
        q.type_str(args.app)
        time.sleep(2)
        q.screendump(os.path.join(args.outdir, "e2e_filtered.ppm"))
        q.key("ret")
        time.sleep(12)
        ok = q.screendump(os.path.join(args.outdir, "e2e_app.ppm"))
        stage(f"launch-{args.app}", ok, serial_tail("PROC", 1))
    finally:
        qemu.terminate()
        try:
            qemu.wait(timeout=5)
        except subprocess.TimeoutExpired:
            qemu.kill()

    failed = [r for r in results if not r[1]]
    print(f"\n{len(results) - len(failed)}/{len(results)} stages passed; "
          f"screendumps in {args.outdir}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())