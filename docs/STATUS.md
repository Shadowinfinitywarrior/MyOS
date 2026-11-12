# MyOS — STATUS (running log)

## Phase 6 — M4 NETWORK: ATTEMPTED THEN REVERTED (2026-11-13)
Four real defects were found and fixed (net_current_driver never set so every
net_send returned -1; the virtio-net driver ignoring the device's 12-byte
header; DHCP running before the NIC was up with a clock-bounded wait that
hung forever with interrupts off; a hardcoded 192.168.0.1 IP layer source).
But the resulting image PAINTED A BLACK SCREEN and the serial debug console
went dead after boot — a regression from those changes (pre-M4 6e35efa
renders fine, the patched build does not). Since the working GUI outranks a
partial network bring-up, the change was reverted (147f46d) and the tree
re-verified rendering + `dbgunlock` (docs/screens/phase6/final_state.png).
The net-stack work is documented below for a follow-up pass that should
isolate which of the four edits breaks the desktop frame loop.

## Phase 6 — M4 NETWORK: partial (2026-11-13)
- Four real defects fixed and serial-verified (all boots stable, no panics):
  1. `net_current_driver` was never assigned — every net_send() returned -1.
     net_register_driver() added; virtio_net_init() registers itself.
  2. The virtio-net driver never handled the device's 12-byte header:
     frames went out as raw IP/ARP payloads and QEMU's slirp dropped them
     (proven with QEMU's -object filter-dump: pcap shows stripped frames).
     TX now prepends and RX now skips the header.
  3. DHCP ran with the NIC down (init order) and its wait was clock-bounded
     in a context where the PIT never ticks (interrupts off at boot) — it
     hung forever. Moved after virtio_net_init(), iteration-bounded wait.
  4. The IP layer's source address was a hardcoded 192.168.0.1 in two files;
     added ip_set_my_ip/arp_set_my_ip so the DHCP lease is published.
- kernel/dbgcmd.c: 'netstat' and 'fetch <http://host/path>' commands.
- REMAINING BLOCKER for the M4 gate: the whole send path writes host-endian
  multi-byte fields (the filter-dump pcap proves it: our ARP goes out with
  ethertype 0x0608 instead of 0x0806). Applying htons/htonl fixes the wire
  format (pcap shows QEMU accepting the ARP) but reproducibly page-faults
  the idle context during the boot spin — a scheduler/IRQ interaction that
  needs its own pass. Left unapplied; M4 remains UNVERIFIED end-to-end.

## Phase 6 — NETSURF BROWSER: M1/M2 DONE, M3 CORE DONE (2026-11-13)
- M1 (kernel-side architecture chosen, user-space libc blocked): docs/BROWSER.md.
- M2 (dependency chain links): libnsutils, libwapcaplet, libparserutils,
  libhubbub, libcss, libdom, libnsfb — 458 sources compile -Werror clean and
  link into build/kernel.elf (Makefile per-library include sets; the two
  perl-generated data tables checked in; exclusions per NSPORT_NOTES.md).
- M3 (render core): gui/nscore.c — hubbub/libdom parse, libcss <style>
  stylesheets, a minimal block/inline layout engine over the AA font
  system, a flat display-op list (static .bss array, no heap), scroll/find/
  link hit-testing. VERIFIED on serial: `browse /nova/index.html` ->
  "[BROWSER] parsed: 7 ops, height 303, sheets 0, title 'MyOS Test Page'".
- Browser window (gui/browser.c rewrite): tab strip, toolbar
  (< > reload stop), address field, View/Go/File menus, scrollbar, per-tab
  history; opens from the Start menu (screendump docs/screens/phase6/).
- UNVERIFIED / blockers: the window's own page parse fails once the window
  surface has taken the kernel heap (page-granular allocations x libdom's
  ~300 nodes/page); second page loads in one session fail; on-link
  navigation and scrolling untested. Full details + failed attempts:
  docs/BROWSER.md "Known blocker".

## Phase 5 — GAMES: DONE (2026-11-12)
- Shared framework: gui/game.h + gui/game_base.c (game_t hooks, fixed 60Hz
  timestep via game_clock_steps, high scores in /nova/games/<key>.hi with
  ramfs fallback, Game/Help menu bar, status strip, speaker sound helpers),
  gui/games.c registry + per-frame service wired into desktop_tick.
- 11 games, one file each under gui/game_<name>.c, merged from w/g1..w/g5
  (per-agent host ASan/UBSan harnesses, -Werror clean):
  Snake, Minesweeper, Flappy, Tetris, 2048, Pong, Breakout, Tic-Tac-Toe,
  Memory, Sudoku, Solitaire. All registered in apps[] (Game - ...) and the
  Start menu (search + scroll for 27 entries).
- Framework bugs fixed by the orchestrator after agent feedback:
  gui/input.h GUIKEY_LEFT/RIGHT (and HOME/END/PGUP/PGDN) were transposed
  vs the HID ids the driver emits; Start-menu key routing dropped keys
  before the lazy widget build (now builds on demand); game_t gained a
  reset hook for Game > New.
- Verified in QEMU 1280x720: Snake and Tetris launch from the Start menu,
  render board + menu bar + status strip, run and game-over
  (docs/screens/phase5/). Other 9 games: compile-verified + host-logic
  verified only — on-screen play-through UNVERIFIED.
- Known gaps: Chess (optional game) not built; per-game high-score files
  written to /nova (NovaFS) — persistence across reboots not re-tested.

## Phase 4 wave 2 — APPS: DONE (2026-11-12)
- Five worktree agents (w/p5a..w/p5e) + orchestrator merges; all compile
  -Werror clean; verified by QEMU boot at 1280x720
  (docs/screens/phase4/wave2_desktop.png):
  - About: all five false claims replaced with live/true values
  - Terminal: adaptive banner — wide (cols>=100) side-by-side logo/info,
    narrow stacked; new OS_CMD_TTY_SIZE syscall (49) reports the caller's
    console cols/rows; banner claims corrected (UP not SMP etc.)
  - Files CRUD: New/Rename/Delete toolbar + wg_menu_t context menu (no VFS
    rename hook exists — rename = create+copy+unlink; degrades with a status
    message when unlink is missing)
  - Editor: real path open/save, 64-snapshot undo/redo, clipboard
    (Ctrl+C/X/V/A), File/Edit menu bar, shift+arrows selection, C syntax
    highlighting + View menu toggle
  - System Monitor: 1Hz auto-refresh, row select + Kill (kernel PIDs
    refused), memory bar; Calculator: keyboard input, pending-op machine,
    int64 scientific row
  - New apps: Screenshot (PPM to /screens/<n>.ppm + notification), Notes
    (/home/notes), Disk usage, Package Manager (kernel/pkg.c), Image Viewer
    (BMP/GIF via netsurf libnsbmp/libnsgif + freestanding imgcompat shims)
  - Settings: 6 tabs incl. Network (link/DHCP), Users (auth list/add),
    Audio volume; Appearance wired to the real theme toggle
  - apps[] now registers 16 apps; Start menu height fixed for 16 rows;
    files_paint NULL-readdir crash fixed
- Remaining Phase 4 gaps: Terminal tabs, Image Viewer PNG/JPG formats
  (no decoder in tree), Media Player WAV playback, editor state restore,
  per-app 20x open/close leak test (needs QEMU mouse input). See
  docs/APPS_PLAN.md.

## Phase 4 — plan ready (2026-11-11)
- docs/APPS_PLAN.md: per-app state/gaps with file:line, toolkit reuse
  (widget.h/menu/popup), apps[] registration, dependency-ordered work queue,
  and the About false-claim replacement list (gui/apps.c:638/640/641/647/650:
  SMP, 1024x768, 200Hz, "Built-In Tor Onion Browser", micro-kernel).

## Phase 3.6b — CLIPBOARD + TERMINAL SELECTION + DESKTOP DnD (2026-11-11)
- gui/clipboard.c/.h: kernel-heap clipboard with irqsave spinlock; added
  clipboard_set_text/clipboard_get_text on top of the byte API
  (clipboard_set/clipboard_get/clipboard_len unchanged). Clipboard survives
  across windows; serial: "[CLIP] terminal copied N bytes",
  "[CLIP] terminal pasted N bytes", "[CLIP] paste: clipboard empty".
- gui/term.c: mouse-drag text selection (sel_anchor/sel_head in vty grid
  coords so it survives scrolling; selection highlighted in term_paint);
  Shift+arrows extend (Up/Down/Left/Right/Home/End); Ctrl+C copies the
  selection, Ctrl+V pastes the clipboard into the shell line; plain Ctrl+C
  still interrupts when nothing is selected.
- gui/desktop.c: dragging a desktop icon drags a ghost plate and shows a
  3px accent outline + highlight over an open Files window; on mouse-up the
  icon's VFS path is dropped via app_files_drop_path(). Wired
  dnd_draw()/dnd_cancel() into desktop_tick (they were left unused by the
  timed-out agent and broke -Werror); EV_MOUSE_UP finalizes the drop.
- gui/apps.c: app_files_drop_path / app_files_set_drop_highlight; Files
  window Ctrl+C copies the selected path, Ctrl+V drops it into the open
  directory (keyboard fallback). files_state_t declaration moved above its
  first use; FILES_TITLE moved above files_window().
- Makefile: gui/clipboard.c added to GUI_SRCS (was missing → link errors).
- kernel/dbgcmd.c: new "dbgunlock" command (dismisses the lock screen for
  automated tests). gui/desktop.c: dbgcmd_poll() moved before the lock-screen
  early-return so the debug console stays live while locked.
- Verified: full `make clean && make` clean at 1280x720; QEMU boot with
  screenshots docs/screens/phase3.6/ (login card with user list, desktop,
  Start menu open via Super); serial shows "[DBG] lock screen dismissed".
- NOT verified: on-screen mouse drag-and-drop of an icon into Files (no
  mouse injection available in this environment); terminal copy/paste UI
  (key paths code-complete, not yet clicked through).

## Phase 3.6a — NOTIFICATION CENTER + LOCK SCREEN USER LIST (2026-11-11)
- gui/desktop.c: notification history ring buffer (NOTIF_HISTORY_MAX 16) appended by
  desktop_show_notification; a notification-center panel (theme tokens only: opaque
  ui_render_panel surface + 1px border, TH_* colors, 1px accent edge per entry)
  lists the newest entries (title + message + HH:MM, newest first) with a
  "Clear all" row. Opened by the tray bell click or Super+H; Esc / outside click
  dismisses; Up/Down move the hot row (list wraps to "Clear all"), Enter on
  "Clear all" empties the history. The live toast steps aside while the center is
  open and the bell badge is now driven by history (not just the live toast).
  Serial evidence: "[NOTIF] history=N title=...", "center open entries=N",
  "history cleared".
- gui/login.c: lock screen shows the auth users table as selectable rows
  (up to 4 visible, scrolls past that). Up/Down move the selection (wrapping),
  Enter on the list jumps to the password field, Tab cycles list/password/Sign In,
  Enter on the password signs in the selected account. A single user is still
  rendered and preselected. Card geometry is computed by one login_layout()
  helper shared by render/hit-testing, and the account count is folded into the
  cached-background signature so the card resizes if the account list changes.
- Verified: gcc -ffreestanding ... -Werror -fsyntax-only on gui/desktop.c and
  gui/login.c, clean. QEMU verification done in the Phase 3.6b merge pass:
  lock screen screendump shows the "myos" user row preselected with the
  neutral "Welcome to MyOS" / "Sign in to continue" card
  (docs/screens/phase3.6/desktop_720.png is the signed-in desktop; the login
  card is desktop_login_success.png). Sign-in flow verified via monitor
  sendkey (password renders as dots; a wrong password shows the red
  "Invalid username or password" line); desktop unlocked for screenshots via
  the new dbgunlock command.

## Wave 1 (2026-11-11) — kickoff
- Environment verified: qemu-system-x86_64, gcc, nasm, make, xorriso, mtools, socat/nc TBD.
  No X server → QEMU runs `-display none`; screendumps via QMP/monitor (native 1024x768 = 100%).
- This wave: Phase 0 baseline coder (main tree) + 7 read-only role agents + 3 phase scouts.
  Results land in docs/ARCH_REVIEW.md, docs/OS_DESIGN.md, docs/UIUX_SPEC.md, docs/APPS_AUDIT.md,
  docs/SECURITY_AUDIT.md, docs/AUDIO_PLAN.md, docs/KERNEL_MATRIX.md, docs/PLAN_P1..P3.md,
  docs/screens/before/, and the Phase 0 report below.

## Phase 2.1 — AA FONTS: DONE (2026-11-11)
- tools/mkbake now emits 8-bit alpha-coverage glyphs (4x4 supersampled box
  filter, no threshold), kern tables (95x95 int8, cp 32..126) on request, and
  Latin-1 range support. One shared renderer: text_draw_bb (back buffer) and
  text_draw/text_draw_cp (surfaces), both gamma-aware (srgb<->linear LUTs,
  integer math, no libm). Kerning applied in text_draw_n + text_width;
  Mono keeps a fixed advance (no kern table).
- Six sizes baked per face (11/12/13/15/18/24 for UI, UI-bold, Mono) +
  blocks/box-drawing face (0x2500..0x259F, 160 glyphs). Registry:
  gui/fonts/font_ptrs.c with font_*_sized() accessors; default 15px unchanged
  layout. The four duplicated 1bpp glyph loops (desktop/login/logo/theme) now
  delegate to text_draw_bb; blit_glyph_1bpp -> blit_glyph_alpha. Rust font.rs
  converted to coverage blending (blend_cov, get_pixel export).
- Makefile: FONT_HEADERS rule set regenerated; font_ptrs.o depends on
  $(FONT_HEADERS); kernel.elf 940KB -> 1.45MB.
- Evidence: docs/screens/after/p2_typed3_zoom.png ("ij;" at 400% zoom, smooth
  AA edges), p2_terminal_zoom.png (box-drawing banner + AA text),
  p2b_desktop.png / p2b_topbar_zoom.png (flat panel + crisp glyphs).
- BUGS found + fixed during Phase 2.1 (kept for the record): text_draw_bb
  initially divided byte-pitch by 4 (callers pass pixel stride) -> all
  back-buffer text invisible; fixed and re-verified.
- NEW BUG LOGGED (Phase 3 input scope): sendkey requiring shift ('!', 'A',
  'V') never reaches the login/shell input handler - shifted ASCII is lost in
  drivers/keyboard.c or gui/input.c mapping. UNVERIFIED root cause yet.

## Phase 2.2/2.3 — AA CURSOR + SMOOTH WALLPAPER: DONE (2026-11-11)
- Cursor (gui/cursor.c): alpha-blended silhouette (outline alpha keyed to
  silhouette exposure), two-layer soft drop shadow (90/40 alpha, 2-3px offset).
  Evidence: docs/screens/after/p23_cursor_final.png (500% zoom).
- Wallpaper (gui/desktop.c): mountain ridge now smoothstep-interpolated (the
  `jag = (x*37+13)%19-9` saw-tooth jitter removed); feather-rimmed crest
  (5-row falloff, no hard 1px line); AA moon disc edge; water shimmer replaced
  with a smooth triangle band (no per-pixel flicker). Evidence:
  docs/screens/after/p23_wallpaper.png (before: docs/screens/before/desktop.png).
- Verification method note: QEMU monitor `mouse_move` does not deliver guest
  PS/2 events for the default device; cursor evidence was captured by adding
  `-device usb-mouse` and using `mouse_set 1` first. QEMU monitor keys DO reach
  the guest keyboard.

## Phase 2.4 — RESOLUTION: DONE (PARTIAL on CPU dirty-rect + UI scale)
- Boot mode is build-configurable: `make MYOS_FB_WIDTH=1920 MYOS_FB_HEIGHT=1080`
  (default now 1280x720; clamped 640x480..1920x1080). Serial evidence:
  "[FB] Initialized BGA 1280x720 pitch=5120". Screens:
  docs/screens/after/p24_desktop_1280.png, p24_terminal_1280.png.
- Runtime switching: serial command `fbmode WxH` (dbgcmd) -> fb_set_mode() +
  wm_resize() + desktop_set_screen(). Verified: "mode set to 1024x768",
  dbfb confirms, desktop re-clamps (p24_mode_switch.png).
- Dirty-rect: the LFB push path already runs fb_flush() after the first 5
  frames (damage tracking from Phase 0 "[DBG][FB] damage=2" evidence). The CPU
  side still repaints the shell chrome every frame; that optimization is
  deferred to the Phase 3 widget/compositor work (wm.c already tracks
  w->dirty per window).
- SSE2: blit_fill already uses SSE2 (MYOS_SSE2=1) — verified in gui/blit.c.
- Frame time: reported by dbtime/dbgon (clock skew bug from Phase 0 still open).
- UI scale (100/125/150): PARTIAL. Six font sizes are baked and accessible via
  font_ui_sized/font_bold_sized/font_mono_sized(px); theme_set_dpi exists and
  the Settings buttons set it, but call sites still use font_ui() directly.
  Wiring the scale through theme tokens is scheduled with the Phase 3 widget
  toolkit (where all chrome moves through the toolkit) to avoid a hard-coded
  pixel sweep now.
- Known issue: About panel prints the boot resolution as a fixed string
  ("1024x768"); corrected in the Phase 4 About rewrite (live fb_get_info()).

## Phase 3 — DESKTOP ENVIRONMENT: IN PROGRESS (2026-11-11)
- 3.5 DONE: Win+Left/Win+Right snap to half screen, Win+Up maximize toggle,
  Win+Down minimize (all verified in QEMU: p35b_snap.png left-half snap,
  p35b_max.png maximize). Window decorations migrated fully to theme tokens
  (titlebar surface/surface_alt, accent border when focused, muted when not)
  so the Light palette also renders correctly. Alt+Tab cycling, min-size
  clamping (WM_MIN_W/H) and screen clamping were already in wm.c and are now
  reachable through the new key paths.
- Fixed during this step: first wiring passed raw ints where wm_snap_window
  expects the EDGE_* enum (EDGE_W == 4), so Win+Left silently did nothing.
- 3.4 DONE: dock is now a real taskbar. Slots map to apps (Files, MyOS
  Terminal, Browser, Settings, Sound Studio + Start + Trash); clicking a slot
  runs the standard cycle launch -> focus -> minimize -> restore
  (wm_find_prefix matching; verified via Super+1..7 keyboard activation:
  launch, minimize, restore all confirmed in serial + screendump). Running-app
  indicator dots now persist while minimized. Right-click on a slot opens a
  Close/Pin context menu (code-complete; UNVERIFIED - QEMU monitor cannot
  inject mouse clicks in this environment).
- Bug found + FIXED (this one is important): window lookup used exact titles
  ("Files") while windows are titled "Files — Storage & Package Manager", so
  every dock/relaunch silently spawned a SECOND window - this was also the
  root cause of the Phase 0 duplicate-terminal mystery. Added
  wm_find_prefix(); dock table now uses real title prefixes. Browser window
  retitled from "Tor Browser — Onion Network" to "Browser".
- Evidence: docs/screens/after/p34d_min.png (minimized), p34c_restore.png.
- 3.2 DONE: tray popups (gui/widgets/popup.c): clamped screen-space overlay
  panels with status lines, slider, action rows, prev/next arrows; Esc/Up/Down/
  Enter keyboard control; outside-click dismiss; topmost z-order with damage
  tracking. Users: Volume (slider drives the new system volume that gates
  sound effects; rows: Sound settings/Close), Power (live battery % + AC state;
  Lock/Log out/Restart/Shut down via real acpi_reboot/acpi_shutdown/login_lock),
  Calendar (Zeller month grid, today highlighted, < > arrows, month+year header),
  Network (Wi-Fi toggle + settings). Volume icon added to the top bar.
  Shortcuts: Super+V/N/B/C. Evidence: docs/screens/after/p3n_cal.png (calendar
  zoomed), p3j_volume.png, p3j_power.png.
- Kernel/input bug found + FIXED: KEY_LEFT_META (0xE3) exceeded
  MAX_KEYS_TRACKED (128) in drivers/keyboard.c, so every Win/Super keypress was
  dropped - all Super shortcuts were dead. Arrays now 256 entries. Also fixed
  Super semantics: menu toggles on Super RELEASE only when no other key was
  pressed while held, so Super+V style shortcuts don't flash the menu.
- QEMU note for future sessions: sendkey's meta name is invalid in QEMU 6.2;
  the working name is `meta_l` (also `super`, `win`).
- 3.1b DONE: dropdown menu system (gui/widgets/menu.c + widget.h): menu bar
  with tabs; transient menu stack (submenus); items with labels, shortcut text,
  checkmarks (vector check), separators, disabled state, submenu arrows
  (vector triangle); screen clamping + flip; F10 opens, arrows navigate, Enter
  activates, Esc closes topmost, Left/Right switch tabs while open; outside
  click dismisses; topmost z-order (painted on the back buffer after windows,
  so it is never clipped by its parent window). First user: About window
  (File/View/Help menus; Show Grid checkmark toggles a grid; Exit Session
  closes the window; Shortcuts opens the View menu as a submenu).
  Evidence: docs/screens/after/p3e_file.png (File open, Ctrl+W shortcut,
  separator), p3e_submenu.png (Help open, submenu arrow), p3e_closed.png
  (Exit Session executed). Keyboard-tested end to end.
- TEST-HARNESS LIMITATION (not a guest bug): QEMU monitor `mouse_button`
  never reaches the guest PS/2 input stack in this environment, so mouse
  clicks cannot be injected; menu bar clicks/hover-switch are code-complete
  but only keyboard-verified. Mouse *moves* do work (cursor evidence in 2.2).
- 3.1a DONE: gui/widgets/ toolkit (wg_widget_t base + containers, label,
  button, single-line UTF-8 text field, list row with icon delegate; Tab focus,
  hover, per-widget event routing; theme tokens for paint). Start menu rebuilt
  on it: live search filter (name+desc, case-insensitive), keyboard nav
  (Up/Down/Enter), Esc clears-then-closes, working Lock button, opaque flat
  card, @user badge. Build clean (-Werror). Evidence: docs/screens/after/
  p3c_filtered.png ("cal" -> only Calculator), p3c_launched.png (Down x2 +
  Enter -> Calculator opens), p3_menu.png (menu layout).
- Bug found + fixed: widget painting did not clear the cached surface, so
  filtered-out rows left ghost pixels; draw_menu now clears to the panel color
  each frame.
- Done earlier this phase-track: none (3.1a is the first slice).
- STILL TO DO in Phase 3: menu bar/dropdowns with submenus + clamped
  topmost z-order (3.1), panel/tray popups incl. volume slider + power menu
  (3.2), pinned apps grid + recent files in the Start menu (3.3), dock with
  running-app indicators + minimize/restore + right-click (3.4), WM snap
  left/right + active/inactive chrome polish + min-size/clamp checks (3.5),
  notifications center, lock screen via multi-user auth, clipboard, basic
  drag-and-drop (3.6).

## Phases
1. BASELINE
2. RENDERING QUALITY + RESOLUTION
3. THEME (both palettes)
4. SPLIT CSS / PYTHON / SHELL SERVICES
5. WIDGET TOOLKIT + PANEL
6. START MENU, DOCK, TRAY
7. COMPOSITER/WM A11Y
8. WINDOW MANAGER
9. APPLICATIONS
10. GAMES
11. BROWSER
12. RICH AUDIO PIPELINE
13. SHELL / TERMINAL QUALITY
14. RUST BINDINGS FIX / GO / JAVA
15. DPL / PKG SYSTEMS
16. DAY/DATE / CLOCK
17. DOCS ALIGNMENT / WIRE-UP FIXES
18. FILESYSTEM MWRITE / RELIABILITY

## Phase 1 — FLAT THEME: DONE (2026-11-11)
- Removed the legacy translucent theme completely: gui/glass.c and gui/glass.h deleted;
  all call sites migrated. New solid-surface design system lives in gui/theme.c/.h:
  - ui_theme_t token set: bg, surface, surface_alt, border, text, text_muted, accent,
    accent_hover, danger, success, warning, selection + radii (window 8 / control 6 / pill 12).
  - Two palettes, Dark (default) + Light, selectable in Settings > Appearance
    (Dark Theme ON/OFF toggle; verified via button + theme-set path).
  - Opaque panels/fields/buttons: ui_render_panel/ui_render_field/ui_render_button,
    ui_render_notification, ui_render_tooltip + surface_t variants; 1px borders;
    2-layer soft drop shadow; 8px window / 6px control radii.
  - Token macros TH_* preserved for existing call sites (wm.c, term.c, apps.c updated).
- Login text now neutral: "Welcome to MyOS" / "SYSTEM READY" / "Sign in to continue"
  (gui/login.c).
- Intentional wording fix landed: desktop nav + Start menu now say "Browser" (was "Tor
  Browser"); About panel still claims the old browser identity — that text is corrected
  in the Phase 4 About rewrite.
- Evidence (all 1024x768 native = 100% zoom): docs/screens/after/p1_login.png,
  p1_desktop.png, p1_startmenu.png, p1_terminal.png, p1_about.png vs
  docs/screens/before/*. Build: `make -j8` EXIT=0 with -Werror. Serial boot clean.
- grep -ri glass|frosted|glassmorph: clean across the tree. Two upstream exceptions kept
  (documented, not ours to break Phase 6): lib/stb_truetype.h attribution "Simon Glass";
  netsurf hourglass cursor API names. `grep -ri blur` hits that remain are shadow
  softness parameters (graphics.h), not backdrop blur.
- Files changed: Makefile, gui/theme.c, gui/theme.h, gui/login.c, gui/desktop.c,
  gui/apps.c, gui/wm.c, gui/term.c, gui/logo.c, graphics/graphics.{c,h},
  gui/glass.c (deleted), gui/glass.h (deleted), docs/*, docs/screens/after/*.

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
