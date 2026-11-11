# MyOS — STATUS (running log)

## Wave 1 (2026-11-11) — kickoff
- Environment verified: qemu-system-x86_64, gcc, nasm, make, xorriso, mtools, socat/nc TBD.
  No X server → QEMU runs `-display none`; screendumps via QMP/monitor (native 1024x768 = 100%).
- This wave: Phase 0 baseline coder (main tree) + 7 read-only role agents + 3 phase scouts.
  Results land in docs/ARCH_REVIEW.md, docs/OS_DESIGN.md, docs/UIUX_SPEC.md, docs/APPS_AUDIT.md,
  docs/SECURITY_AUDIT.md, docs/AUDIO_PLAN.md, docs/KERNEL_MATRIX.md, docs/PLAN_P1..P3.md,
  docs/screens/before/, and the Phase 0 report below.

## Phases
1. BASELINE
2. RENDERING QUALITY
3. RICH THEME (both light/dark)
4. FLAT TOKENS & SURFACES
5. WIDGET TOOLKIT & PANEL
6. START MENU, DOCK, TRAY
7. COMPOSITOR/WM A11Y
8. WINDOW MANAGER
9. APPLICATIONS
10. GAMES
11. BROWSER

## Phase 0 — BASELINE: DONE (2026-11-11)
- Build: `make clean && make -j8` EXIT=0 (full rebuild incl. font bake, Rust lib). data.img
  built separately via `make build/data.img` (not part of `all`).
- Boot evidence: headless (`-display none`), serial log /tmp/boot0_serial.log — 113 lines:
  FB BGA 1024x768 pitch=4096 phys=0xFD000000 double-buffered (line 77), NovaFS mounted
  /nova, DEB pkg db 8 pkgs, virtio-blk 65536 sectors + virtio-net MAC 52:54:00:12:34:56,
  AC97 absent → PC speaker fallback, ACPI 1 CPU → uniprocessor, APIC timer ~1000Hz.
- Screendumps (all 1024x768 native = 100% zoom, no X server): docs/screens/before/
  login.png, login_filled.png, desktop.png, startmenu.png, terminal_open.png,
  terminal_window.png, about.png.
- Two-shell startup (serial lines 90-113, DOCUMENTED, not fixed): init_phase8 spawns CLI
  shell `sh` (PID 4) with the /bin user binaries; the compositor (PID 5) then spawns a
  second GUI shell `sh` (PID 6) alongside the kernel desktop process (PID 7). PID 3 init
  and PID 5 compositor exit cleanly after handoff; PID 1/2 hello/forkdemo demo processes
  exit with codes (one at line 111 lost its tag: "[PROC[PROC] Process 'hello'...] wait:" —
  serial-printf race, cosmetic, LOGGED). No conflict observed beyond the duplicate
  terminal windows below.
- NEW debug serial console (kernel/dbgcmd.c + Makefile + hooks in gui/desktop.c frame
  loop): `help dbfb dbwin dbtime dbgon dbgoff` over COM1. Verified evidence
  (/tmp/guest_out):
    [DBG][FB] 1024x768x32 pitch=4096 depth=32 refresh=60Hz back=sw damage=2 vsync_frames=173
    [DBG][WIN] count=3 — About MyOS 602,45 416x480; MyOS Terminal 112,55 490x460 x2
    [DBG][TIME] frames=141 last=10964ms min=7549ms avg=10168ms n=32
- KNOWN ISSUES logged from Phase 0 (not fixed, carried forward):
  1. TIMER CLOCK BUG: dbtime reports ~7-12s frame deltas while the real frame rate is
     ~4-5 fps (~200-250ms). timer_get_ms() is inflated ~44x (APIC timer calibrated
     "approx"). Phase 7 fix.
  2. DUPLICATE TERMINAL WINDOWS: opening Terminal from the Start menu with the GUI shell
     (PID 6) already running shows 2 stacked identical 'MyOS Terminal' windows
     (dbwin count=3, identical rects). Related to the two-shell startup.
  3. ABOUT PANEL FALSE CLAIMS (apps.c about_paint + desktop.c:969 "Tor Browser" label):
     "Built-In Tor Onion Browser" (browser is irrelevant: no NetSurf yet), "SMP" with
     86-64 Long Mode (SMP) while serial says uniprocessor, "Anti-Aliased" (1-bit fonts),
     "200Hz polling" (APIC 1000Hz), Mouse "200Hz Ultra-Smooth". Phase 4 must correct.
  4. Serial printf race: "[PROC[PROC] Process 'hello' (PID 1) exited" — nested/interleaved
     tag write. Cosmetic, Phase 7.
- Files changed Phase 0: Makefile, kernel/dbgcmd.c (new), include/dbgcmd.h (new),
  kernel/kernel.c (reverted idle poll), gui/desktop.c (dbgcmd_poll/frame_tick),
  docs/STATUS.md, docs/ROADMAP.md, docs/screens/before/*.
