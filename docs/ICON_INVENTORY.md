# MyOS Icon Inventory

Complete inventory of visual items that use or can take an icon across MyOS.

| Category | Name | Current Icon / Enum | File & Line | Size(s) (px) | Suggested Custom Filename |
|---|---|---|---|---|---|
| Branding | Boot Splash Logo | `GFX_ICON_MYOS` (`MYOS_LOGO_LG`, baked `logo.png`) | `gui/desktop_boot.c:120` | 144x144 | `assets/icons/myos_logo_lg.png` |
| Branding | Login Screen Logo | `GFX_ICON_MYOS` (`MYOS_LOGO_MD`, baked `logo.png`) | `gui/login.c:636` | 56x56 | `assets/icons/myos_logo_md.png` |
| Branding | Desktop Wallpaper Center Logo | `GFX_ICON_MYOS` (`MYOS_LOGO_LG`, baked `logo.png`) | `gui/desktop.c:1110` | 144x144 | `assets/icons/myos_logo_lg.png` |
| Branding | Top-Bar Launcher Logo | `GFX_ICON_MYOS` (`MYOS_LOGO_SM`, baked `logo.png`) | `gui/desktop.c` (`draw_top_bar`) | 14x14 / 20x20 | `assets/icons/myos_logo_sm.png` |
| Branding | Server Manager Header Logo | `GFX_ICON_MYOS` (`MYOS_LOGO_MD`, baked `logo.png`) | `gui/server_mgr.c:77` | 28x28 | `assets/icons/myos_logo_md.png` |
| Branding | Alt+Tab Fallback Icon | `GFX_ICON_MYOS` (`logo.png`) | `gui/wm.c:1418` | 48x48 | `assets/icons/myos_logo_md.png` |
| App Drawer | Terminal | `icon_terminal` / `GFX_ICON_TERMINAL` | `gui/desktop.c` (`apps[]`) | 16/24/40 | `assets/icons/terminal.png` |
| App Drawer | Browser | `icon_browser` / `GFX_ICON_BROWSER` | `gui/desktop.c` (`apps[]`) | 16/24/40 | `assets/icons/browser.png` |
| App Drawer | Files | `icon_files` / `GFX_ICON_FILES` | `gui/desktop.c` (`apps[]`) | 16/24/40 | `assets/icons/files.png` |
| App Drawer | Editor | `icon_editor` / `GFX_ICON_EDITOR` | `gui/desktop.c` (`apps[]`) | 16/24/40 | `assets/icons/editor.png` |
| App Drawer | Calculator | `icon_calculator` / `GFX_ICON_CALCULATOR` | `gui/desktop.c` (`apps[]`) | 16/24/40 | `assets/icons/calculator.png` |
| App Drawer | Music | `icon_player` / `GFX_ICON_MUSIC` | `gui/desktop.c` (`apps[]`) | 16/24/40 | `assets/icons/music.png` |
| App Drawer | Settings | `icon_settings` / `GFX_ICON_SETTINGS` | `gui/desktop.c` (`apps[]`) | 16/24/40 | `assets/icons/settings.png` |
| App Drawer | System | `icon_monitor` / `GFX_ICON_SYSINFO` | `gui/desktop.c` (`apps[]`) | 16/24/40 | `assets/icons/system.png` |
| App Drawer | Help | `icon_help` / `GFX_ICON_HELP` | `gui/desktop.c` (`apps[]`) | 16/24/40 | `assets/icons/help.png` |
| App Drawer | About | `icon_about` / `GFX_ICON_ABOUT` | `gui/desktop.c` (`apps[]`) | 16/24/40 | `assets/icons/about.png` |
| App Drawer | Screenshot | `icon_about` / `GFX_ICON_SCREENSHOT` | `gui/desktop.c` (`apps[]`) | 16/24/40 | `assets/icons/screenshot.png` |
| App Drawer | Notes | `icon_editor` / `GFX_ICON_NOTES` | `gui/desktop.c` (`apps[]`) | 16/24/40 | `assets/icons/notes.png` |
| App Drawer | Disk | `icon_files` / `GFX_ICON_DISK` | `gui/desktop.c` (`apps[]`) | 16/24/40 | `assets/icons/disk.png` |
| App Drawer | Packages | `icon_settings` / `GFX_ICON_PACKAGES` | `gui/desktop.c` (`apps[]`) | 16/24/40 | `assets/icons/packages.png` |
| App Drawer | Images | `icon_editor` / `GFX_ICON_IMAGES` | `gui/desktop.c` (`apps[]`) | 16/24/40 | `assets/icons/images.png` |
| App Drawer | Calendar | `icon_editor` / `GFX_ICON_CALENDAR` | `gui/desktop.c` (`apps[]`) | 16/24/40 | `assets/icons/calendar.png` |
| App Drawer | Network | `icon_browser` (needs dedicated globe/link) | `gui/desktop.c` (`apps[]`) | 16/24/40 | `assets/icons/network.png` |
| App Drawer | Power | `icon_settings` / `GFX_ICON_POWER` | `gui/desktop.c` (`apps[]`) | 16/24/40 | `assets/icons/power.png` |
| App Drawer | Server | `icon_monitor` (dedicated server rack) | `gui/desktop.c` (`apps[]`) | 16/24/40 | `assets/icons/server.png` |
| Game | Snake | `icon_about` (placeholder) | `gui/desktop.c` (`apps[]`) | 24/40 | `assets/icons/snake.png` |
| Game | Tetris | `icon_about` (placeholder) | `gui/desktop.c` (`apps[]`) | 24/40 | `assets/icons/tetris.png` |
| Game | 2048 | `icon_about` (placeholder) | `gui/desktop.c` (`apps[]`) | 24/40 | `assets/icons/2048.png` |
| Game | Pong | `icon_about` (placeholder) | `gui/desktop.c` (`apps[]`) | 24/40 | `assets/icons/pong.png` |
| Game | Breakout | `icon_about` (placeholder) | `gui/desktop.c` (`apps[]`) | 24/40 | `assets/icons/breakout.png` |
| Game | Minesweeper | `icon_about` (placeholder) | `gui/desktop.c` (`apps[]`) | 24/40 | `assets/icons/minesweeper.png` |
| Game | Tic-Tac-Toe | `icon_about` (placeholder) | `gui/desktop.c` (`apps[]`) | 24/40 | `assets/icons/tic-tac-toe.png` |
| Game | Memory | `icon_about` (placeholder) | `gui/desktop.c` (`apps[]`) | 24/40 | `assets/icons/memory.png` |
| Game | Sudoku | `icon_about` (placeholder) | `gui/desktop.c` (`apps[]`) | 24/40 | `assets/icons/sudoku.png` |
| Game | Solitaire | `icon_about` (placeholder) | `gui/desktop.c` (`apps[]`) | 24/40 | `assets/icons/solitaire.png` |
| Game | Flappy | `icon_about` (placeholder) | `gui/desktop.c` (`apps[]`) | 24/40 | `assets/icons/flappy.png` |
| Top Bar | Network Signal | 4-bar procedural vector | `gui/desktop.c` (`draw_top_bar`) | 12x10 | `assets/icons/tray_net.png` |
| Top Bar | Volume / Mute | procedural speaker + wave | `gui/desktop.c` (`draw_top_bar`) | 14x14 | `assets/icons/tray_vol.png` |
| Top Bar | Battery / AC Power | procedural battery/plug | `gui/desktop.c` (`draw_top_bar`) | 18x10 | `assets/icons/tray_power.png` |
| Top Bar | Notifications Bell | procedural bell | `gui/desktop.c` (`draw_top_bar`) | 14x14 | `assets/icons/tray_bell.png` |
| Top Bar | Lock Screen Button | procedural padlock | `gui/desktop.c` (`draw_top_bar`) | 14x14 | `assets/icons/tray_lock.png` |
| Quick Settings | Dark/Light, Server Mode, Mute, Lock/Reboot/Shutdown | flat text buttons | `gui/desktop.c` (`qs_draw`) | 16x16 | `assets/icons/qs_*.png` |
| Context Menu | New Folder, Terminal, Settings, Server, System, Refresh, Lock | text menu rows | `gui/desktop.c` (`dctx_draw`) | 16x16 | `assets/icons/menu_*.png` |
| Window Chrome | Close / Minimize / Maximize | traffic-light circles | `gui/wm.c:1290` | 12x12 | `assets/icons/win_*.png` |
| Dock | App Drawer, Browser, Files, Terminal, Editor, Settings, Trash | `GFX_ICON_*` | `gui/desktop.c` (`draw_dock`) | 32/40 | `assets/icons/dock_*.png` |
| Server Manager | Tabs: Overview, Services, HTTP Server, Firewall | text tab buttons | `gui/server_mgr.c:103` | 16x16 | `assets/icons/sm_*.png` |
| Graphics Enum | Trash | `GFX_ICON_TRASH` | `graphics/graphics.h:114` | 16/24/40 | `assets/icons/trash.png` |
