# MyOS Regression Test Checklist

## Phase 0 — BASELINE
- [ ] Build: `make clean && make` exits 0
- [ ] Boot with: `-display none -serial pipe:/tmp/ser -netdev user,id=n0 -device virtio-net-pci,netdev=n0`
- [ ] Serial log contains: boot message, FB mode, `dbgunlock` echo
- [ ] Screendumps (100% zoom, no "Zoom to Fit"):
  - [ ] login
  - [ ] desktop
  - [ ] start menu open
  - [ ] terminal open
  - [ ] about

## Phase 1 — FLAT THEME
- [ ] `grep -ri glass|frosted|glassmorph` returns nothing outside git history / docs
- [ ] About window does not claim "Tor Browser", "SMP", "200Hz", "Anti-Aliased", "Ultra-Smooth"
- [ ] Two palettes available: Light and Dark, default Dark
- [ ] Opaque panels, 1px borders, soft drop shadow
- [ ] Corner radius: 8px windows, 6px controls
- [ ] Login: "Welcome to MyOS" / "Sign in to continue"

## Phase 2 — RENDERING QUALITY
- [ ] Fonts: 8-bit alpha coverage glyphs (no 1-bit threshold), AA at UI sizes (11, 12, 13, 15, 18, 24px)
- [ ] Punctuation check at all sizes: "i", "j", "l", "!", ";"
- [ ] Shapes: AA rounded rects, circles, lines with coverage edges
- [ ] Icons: rasterized at build time to needed sizes (16, 20, 24, 32, 48, 64) with bilinear filtering
- [ ] Mouse cursor: alpha bitmap with 2-3px soft shadow
- [ ] Wallpaper: smooth gradient (no jagged mountains)
- [ ] Resolution configurable at boot (640x480..1920x1080), default 1280x720
- [ ] UI scale (100%, 125%, 150%) scales through theme tokens

## Phase 3 — DESKTOP ENVIRONMENT
- [ ] Widget toolkit: button, toggle, checkbox, radio, text field, password field, label, icon, slider, progress bar
- [ ] Scroll view with AA scrollbars, list view, tree view, tab bar, tooltip, dialog box
- [ ] Dropdowns: combo box and menu bar with keyboard nav (arrows, Enter, Esc), hover, submenus, separators, checkmarks
- [ ] Focus: Tab order, Alt+key mnemonics, Escape to cancel
- [ ] Panel (top bar): Start + title center, date/time with calendar, tray (network, volume, battery, user menu)
- [ ] Start menu: Super key opens, search filters apps/files, pinned grid, all apps alphabetical by category, recent files, power/user footer
- [ ] Dock/taskbar: running app indicators, pinned apps, minimize/restore, right-click menu (Close, Pin)
- [ ] Window manager: move/resize from all edges/corners, minimize/maximize/restore/close, snap left/right, Alt+Tab, z-order state, min sizes, screen clamp, workspaces
- [ ] Notifications: toasts and center, lock screen with multi-user auth, login screen with user list
- [ ] Settings app, file chooser dialogs, system clipboard, drag-and-drop (files to folder)

## Phase 4 — APPLICATIONS
Each app must open from Start menu, have menu bar with working dropdowns, and proper icon:

- [ ] **Terminal**: VT100 subset; width follows window live (SIGWINCH); scrollback with mouse wheel; selection + copy/paste; tabs; adaptive banner (cols>=100 ? side-by-side : compact stacked); 16-color palette; test: ls /bin, long lines, backspace across wrap, clear, scrolling
- [ ] **Files**: browse VFS (/ , /nova, /dev, devfs); icon/list views; create/rename/delete/copy/move; properties; breadcrumb bar; drag-and-drop; open-with
- [ ] **Text Editor**: open/save, line numbers, find/replace, undo/redo, mono font, syntax highlighting (C, plain text)
- [ ] **Settings**: appearance (light/dark, accent, wallpaper, UI scale, resolution); users/password; network (virtio-net status, DHCP info); date/time; keyboard/mouse speed; sound volume; about
- [ ] **Calculator**: basic + scientific; 60 FPS with frame-time logging
- [ ] **Clock/Calendar**: popup calendar, date display
- [ ] **Image Viewer**: png/jpg/gif/bmp
- [ ] **Media Player**: WAV via AC97/HDA if available
- [ ] **System Monitor**: processes from procfs, memory, CPU, network, kill
- [ ] **Package Manager**: GUI over pkg subsystem
- [ ] **Disk Usage**: tool
- [ ] **Screenshot**: tool (PPM to /screens/<n>.ppm + notification)
- [ ] **Notes**: app
- [ ] **About MyOS**: correct claims (NetSurf not Tor, uniprocessor not SMP, proper font description, correct Hz)

Each app: resizable window, minimum size, state saved on close, no crashes on repeated open/close (run 20x).

## Phase 5 — GAMES
Each game in Start menu (Games category), shared "Game" base (score, pause, new game, keyboard/mouse, fixed timestep, no tearing):

- [ ] **Minesweeper**: grid, flags, high score persistence
- [ ] **Solitaire (Klondike)**: card game, high score
- [ ] **Snake**: grid-based, direction control, game over, high score
- [ ] **Tetris**: pieces, lines cleared, high score
- [ ] **2048**: tile merging, high score
- [ ] **Pong**: 2-player or vs AI, score tracking
- [ ] **Breakout**: paddle + ball, brick clearance, high score
- [ ] **Tic-Tac-Toe**: vs simple AI, high score
- [ ] **Memory match**: card pairs, high score
- [ ] **Sudoku**: number puzzle, high score
- [ ] **Chess**: vs simple engine (optional), high score

Each game: menu bar (Game: New, Pause, High Scores, Quit; Help), persistent high scores, sound effects, AA drawing, 60 FPS target with frame-time logging.

## Phase 6 — NETSURF BROWSER
M3 done: local HTML page renders in MyOS window.

- [ ] M4: DHCP + DNS + TCP work in QEMU user networking; HTTP page loads; HTTPS (TLS 1.2/1.3) with cert store
- [ ] M5 Browser UI: tabs, address bar Enter-to-load, back/forward/reload/stop, bookmarks, history, downloads, find in page, zoom, settings page, proper scrollbars, text selection and copy
- [ ] `make browser` target works, docs/BROWSER.md documented
- [ ] Binary size and memory use reported

## Phase 7 — KERNEL AND SYSTEM SUPPORT
- [ ] user-space heap (brk/mmap) growth verified
- [ ] threads/mutexes work
- [ ] signals work
- [ ] pipes, poll/select with timeouts
- [ ] sockets: TCP client, UDP, nonblocking - wrappers: sys_socket, sys_bind, sys_listen, sys_accept, sys_connect
- [ ] DNS resolver works - sys_dns_resolve syscall (SYS_DNS_RESOLVE 111)
- [ ] RTC time accurate - sys_time, sys_get_time wrappers
- [ ] filesystem write path on NovaFS/ext2: create, delete, rename, large files
- [ ] persistent user data in /home/<user>
- [ ] shared memory for window surfaces
- [ ] clipboard IPC
- [ ] audio buffers
- [ ] input events (PS/2 + USB HID)
- [ ] power actions (shutdown, reboot via ACPI) - SYS_POWER_STATUS/STANDBY/CHARGING
- [ ] Multi-user: users database, hashed passwords (salted), login/lock screen, per-user home, permission checks - SYS_OS_CONTROL cases
- [ ] brk syscall for heap management

## Phase 8 — QUALITY GATES AND DELIVERABLES
For each phase, verified:
- [ ] List of files changed
- [ ] Serial log excerpt
- [ ] 100% screendumps (login, desktop, start menu, dropdown, each app, each game, browser on 3 real pages)
- [ ] Regression checklist in docs/TESTS.md
- [ ] Known issues list