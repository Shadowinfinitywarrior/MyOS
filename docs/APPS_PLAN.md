# MyOS — Phase 4 Applications Plan

Per-app gap analysis, toolkit reuse, Start-menu registration, and a
dependency-ordered work queue. Written by inspecting `gui/apps.c`,
`gui/term.c`, `gui/desktop.c`, `gui/widgets/*`, `gui/browser.c` and the VFS
API after Phase 3.6 (notification center, clipboard + DnD).

Toolkit reference (all under `gui/widgets/`):
- `widget.h/.c` — `wg_widget_t`, `wg_button_t`, `g_textfield_t`, `wg_row_t`,
  `wg_label_t`; containers via `wg_add()`; Tab focus in `wg_event()`.
- `widget.h` menu section — `wg_menubar_t` + `wg_menu_t` with
  `WG_MENU_MAX_ITEMS=12`, `WG_MENU_MAX_DEPTH=4`: items carry
  `shortcut`/`separator`/`checkmark`/`submenu`; `wg_menu_close_all()`,
  `wg_menubar_event()`, `wg_menubar_paint()` (screen-space, clamped).
- `popup.h/.c` — `wg_popup_t` tray panel (lines, slider, rows, arrows).

Window menu bars attach through `desktop_set_menu_bar(win, bar)`
(`gui/desktop.c`); the bar paints into the window's frame via
`draw_menu_bar_bb` (`gui/desktop.c:2232`).

Start-menu registration: `apps[]` table in `gui/desktop.c:446-455`
(10 entries), each `{ name, desc, launch, icon, path }` — the `path` field is
the VFS path used by the desktop-icon DnD added in Phase 3.6b. The same table
drives the desktop shortcuts column and the Start menu app list.

---

## Per-app state and gaps

### Terminal (`gui/term.c`) — WORKS
- VT100 subset: cursor keys, Home/End, PgUp/PgDn, Delete, backspace; Ctrl+C
  interrupt, Ctrl+L clear, Ctrl+U/A/E line editing (`term_event`,
  `gui/term.c:283+`). Shell bound via `console_bind_pid` (`term_open_shell`,
  `gui/term.c:245`). Scrollback paged with the wheel (`EV_MOUSE_SCROLL`).
- Phase 3.6b added: drag text selection, Shift+arrows extend, Ctrl+C copy,
  Ctrl+V paste (`sel_*` helpers, `gui/term.c:20-140`).
- Gaps:
  1. Adaptive banner: shell (`user/sh.c`) prints a banner that wraps badly
     below ~100 cols; needs a cols>=100 side-by-side form and a compact
     stacked form that keeps all info.
  2. Tabs (multiple vtty per window) — no tab strip today.
  3. Selection is not persisted across scroll (selection is in vty grid
     coordinates — works — but no "select current command line" helper).
  4. 16-color palette uses `vga_color_rgb`; bright-black readability needs a
     check (Phase 4 checklist item).

### Files (`gui/apps.c:107-520`) — WORKS (browse, places, deb install, drop)
- Browses `/`, `/nova`, `/dev` with 6 sidebar places (`file_places[]`,
  `gui/apps.c:186`), installs `.deb` via `pkg_install_deb_file`, accepts DnD
  drops (`app_files_drop_path`, `gui/apps.c:107`) and Ctrl+C/Ctrl+V path
  copy (`files_event`, `gui/apps.c:493`).
- Gaps:
  1. No create/rename/delete for ordinary files (only the copy path used by
     DnD). Needs a toolbar + context menu (toolkit `wg_menu_t`) wired to VFS
     `create/unlink/rename` + `ramfs_create_file`.
  2. Icon vs list view toggle — missing (list only).
  3. Properties dialog, breadcrumb bar, open-with — missing.
  4. No menu bar on the window (`wm_create("Files — Storage & Package
     Manager", ...)`, `gui/apps.c:528`, no `desktop_set_menu_bar` call).

### Text Editor (`gui/apps.c:1030-1250`) — PARTIAL
- Has line numbers, caret, New/Save/Clear buttons; saves to the hardcoded
  `/notes.txt` (`editor_save`, `gui/apps.c:1042`).
- Gaps:
  1. Open/Save-As with a real path (File dialog — needs new dialog widget).
  2. Undo/redo, find/replace, mono font is already used — syntax highlighting
     for C missing.
  3. No menu bar (File/Edit/View); no clipboard integration (can reuse the
     Phase 3.6b clipboard now).
  4. Editor state not restoring on close.

### Settings (`gui/apps.c:1519-1795`) — PARTIAL
- Control-center look with panels. Gaps: appearance page must drive the real
  theme tokens (`theme_toggle_mode()` already exists from an earlier phase —
  `gui/theme.c`), wallpaper choice, UI scale setting; users & password page
  over `auth_add_user`/`storage_save_users`; network page should show the
  virtio-net link + DHCP info (reuse the tray network popup lines from
  `gui/desktop.c` tray code); date/time, sound volume reuse
  `speaker`/`ac97` volume; About page must be corrected (see below).

### Calculator (`gui/apps.c:790-1017`) — WORKS (basic)
- 20-button grid, int64 accumulator, hover highlight. Gaps: scientific mode
  (sqrt/pow/%), keyboard input, precedence fix on pending op.

### Clock/Calendar (`gui/apps.c:1796-1932`) — WORKS
- RTC month grid. Also rendered as tray popup. Gaps: consistency check that
  both use the same `rtc_get_time` + IST offset (+330) as the taskbar clock.

### Image Viewer — MISSING
- No app. Needs: new window, PNG/JPG/GIF/BMP decode via libnsbmp/libnsgif
  (in tree under `netsurf-all-3.11/libns*`) or a minimal built-in decoder,
  bilinear/area scaling, registered in `apps[]`.

### Media Player (`app_open_player`, `gui/apps.c:1499`) — PARTIAL
- "Sound Studio" with play scale/fanfare via speaker/AC97. Gaps: WAV file
  playback from VFS (needs a WAV header parser + AC97 DMA buffers), playlist.

### System Monitor (`gui/apps.c:764-790`) — WORKS (read-only)
- Reads `process_count()`, PMM pages, uptime, and a 12-row process table via
  `process_get_by_pid`. Gaps: live refresh only on mouse events (add 1s
  timer), CPU/network columns from procfs, kill action over `process_kill`.

### Package Manager GUI — PARTIAL (inside Files)
- The `.deb` install path exists inside Files. Gap: dedicated app listing
  installed packages (`pkg` subsystem, `kernel/pkg.c`) with remove.

### Disk usage — MISSING
- Needs a small app: VFS walk summing file lengths, bar per directory
  (`wg_popup` slider pattern reused for the bars).

### Screenshot — MISSING
- Needs: copy the framebuffer to a VFS file (PPM), notification with path.
  Trivial given `fb_get_backbuffer()`.

### Notes — PARTIAL (inside Editor)
- Editor saves to `/notes.txt`. Gap: notes list app + persistence per user
  (`/home/<user>/notes/`).

### About (`gui/apps.c:602-660`) — WORKS but FALSE CLAIMS
Exact locations and replacement text:
- `gui/apps.c:638` "x86-64 Long Mode (SMP)" → boot log says
  "[SMP] Uniprocessor mode active" (1 CPU in the default config). Replace
  with "x86-64 Long Mode (UP)".
- `gui/apps.c:640` "Display: 1024x768 32bpp Anti-Aliased" → actual mode is
  configurable BGA, default 1280x720 (`-DMYOS_FB_WIDTH=1280`). Replace with
  the live `fb_get_info()` values: "1280x720 32bpp (BGA, configurable)".
- `gui/apps.c:641` "Mouse: 200Hz Ultra-Smooth Polling" → TRUE for the PS/2
  path (sample rate 200 is written at init, `drivers/mouse.c:402`). Reword to
  "PS/2 200Hz Sample Rate" to be precise about what it measures.
- `gui/apps.c:647` "Privacy First: Built-In Tor Onion Browser" → the browser
  is NetSurf (Phase 6 target); Tor is not implemented. Replace with
  "NetSurf Browser (no Tor; open web only)".
- `gui/apps.c:650` "Custom Ring-0 Micro-Kernel" → the kernel is monolithic;
  replace with "MyOS Monolithic Kernel".
- Also verify "Multi-User & Screen Lock" (true: auth + lock screen exist) and
  "Auto-Sync & Portable Media" (UNVERIFIED — keep only if the storage sync
  code confirms it; otherwise mark partial).

---

## Dependency-ordered work queue

1. Toolkit menu bar → give Files/Editor/Settings a real menu bar (copy the
   About pattern: `about_build_menus`, `gui/apps.c:571`).
2. Clipboard reuse → Editor Ctrl+C/Ctrl+V/X via `gui/clipboard.h` (done for
   Terminal in 3.6b).
3. Files CRUD (create/rename/delete + toolbar + context menu) → everything
   that stores files depends on it (Notes, Screenshot target dirs).
4. Editor open/save-as + undo/redo + find → depends on (1) and File dialog.
5. Settings reality pass: appearance page drives `theme_toggle_mode` +
   wallpaper + UI scale; About text corrected from the list above.
6. procfs refresh → System Monitor live columns + kill.
7. Image Viewer (decoder first) → Media Player (WAV) → Notes (needs 3).
8. Screenshot + Disk usage (independent, small).
9. Games base (Phase 5) — after the toolkit dropdowns settle.

## Quality gates (from ROADMAP Phase 4)
- Every app opens from the Start menu, has a menu bar with working dropdowns
  and an icon, a resizable window, minimum size, state saved on close.
- Run each app 20 times open/close; watch heap/PMM in serial (Phase 7 soak).
- Evidence per app: serial log excerpt + 100% zoom screendump.
