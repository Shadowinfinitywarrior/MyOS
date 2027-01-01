# Graph Report - graphify-out  (2026-12-27)

## Corpus Check
- cluster-only mode — file stats not available

## Summary
- 7030 nodes · 21118 edges · 214 communities (192 shown, 22 thin omitted)
- Extraction: 74% EXTRACTED · 26% INFERRED · 0% AMBIGUOUS · INFERRED: 5569 edges (avg confidence: 0.85)
- Token cost: 0 input · 0 output

## Graph Freshness
- Built from commit: `72f5e2fc`
- Run `git rev-parse HEAD` and compare to check if the graph is stale.
- Run `graphify update .` after code changes (no API cost).

## Community Hubs (Navigation)
- include/types.h
- apps.c
- user/libc.h
- desktop.c
- puts
- font_ui
- Terminal
- syscall.c
- libc.c
- system.h
- vtty.c
- spin_lock_irqsave
- files/Main.java
- .repaint
- process.c
- gui/browser.c
- Widget
- FileManagerWindow
- Window
- test_level7_drivers
- stbtt_fontinfo
- test_level8_storage_fs
- sys_os_control
- Graphics
- kprintf
- Time
- fuzz_harness.c
- fat16.c
- MouseEvent
- TabBar
- wm.c
- stbtt_fontinfo
- paging.c
- test_lib.c
- terminal.c
- hmac_sha256
- process.h
- Color
- syscall_tinygo.go
- lib/stb_truetype.h
- c_gui.c
- atomic.h
- settings.c
- game_chess.c
- vfs_resolve_path
- workqueue.c
- virtio.c
- theme.c
- close
- STBTT_DEF
- ttUSHORT
- inb
- fb_add_damage
- DrawSurface
- menu.c
- stbtt_fontinfo
- user/browser.c
- drivers/input.c
- xhci.c
- file_explorer.c
- acpi.c
- wm_invalidate
- popup.c
- spinlock.h
- sleep_ms
- crypto.c
- widget.c
- fontbake/stb_truetype.h
- blkdev.c
- desktop.go
- mkbake/stb_truetype.h
- Syscall
- KeyEvent
- ksprintf
- stbtt_pack_context
- stbtt__edge
- gui/surface.c
- toolkit_ext.c
- stbtt__edge
- NativeGUI
- thread.go
- init_phase_drivers
- novafs.c
- stbtt_pack_context
- stbtt_pack_context
- signal.c
- pci_read_cfg
- init_phase_core
- net.c
- tcp.c
- pmm_free_page
- pkg.c
- framebuffer.c
- theme.h
- nsfetch.c
- test_levels_12_to_18
- FileTreeNode
- ata.c
- window_id_t
- font_ptrs.c
- game_base.c
- game_solitaire.c
- blit.c
- game_breakout.c
- adv_platform.c
- alps.c
- kmalloc
- net/socket.c
- game_memory.c
- game_sudoku.c
- registers
- fuzz_runner.c
- sync.c
- strlen
- nvme.c
- stdint.h
- mphalport.c
- keyboard.c
- synaptics.c
- dynlink.c
- text.c
- .Terminal
- gfx_ext.c
- devfs.c
- install_maint.c
- main.go
- game_mines.c
- game_tetris.c
- stbtt__buf
- mpthreadport.h
- bcache.c
- test_bitmap_and_id_alloc
- efi_main_c
- graphics/compositor.c
- elantech.c
- game_pong.c
- stbtt__buf
- stbtt__buf
- game_flappy.c
- game_2048.c
- byteorder.h
- storage.c
- cursor.c
- crash.c
- graphics/surface.c
- game_snake.c
- dhcp.c
- sysapps_ext.c
- heap.c
- scene_graph.c
- vga_gfx.c
- game_tictactoe.c
- service.c
- term_draw_tab_bar
- http.c
- stbtt_vertex
- boot_recovery.c
- devplatform.c
- biometric_sc.h
- mouse.c
- sdmmc.c
- syscall.go
- logo.c
- unix_socket.c
- stbtt_vertex
- driver.c
- pipe.c
- kernel/socket.c
- e1000.c
- gui/input.c
- wm_compose
- media_srv.c
- portald.c
- ahci.c
- hda.c
- ne2k.c
- select.c
- bluetooth.c
- fbcon.c
- thermal.c
- steps
- spring.c
- siginfo
- myosinfo.h
- drivers/speaker.c
- shell.c
- stbtt__run_charstring
- stbtt_vertex
- stbtt__run_charstring
- stbtt__run_charstring
- optical.c
- usb_audio.c
- pthread.c
- backlight.c
- build_toolchain.sh
- stbtt_GetKerningTable
- test_boot.sh
- run_qa.sh
- myos
- run_latency.sh
- build_java.sh
- create_disk.sh
- stress_72h.sh
- test_gdb.sh
- test_smp.sh
- test_installer.sh
- test_installer_auto.sh
- verify.sh

## God Nodes (most connected - your core abstractions)
1. `kprintf()` - 282 edges
2. `puts()` - 153 edges
3. `spin_lock_irqsave()` - 131 edges
4. `spin_unlock_irqrestore()` - 131 edges
5. `kfree()` - 123 edges
6. `process_get_current()` - 114 edges
7. `desktop_tick()` - 101 edges
8. `printf()` - 99 edges
9. `test_levels_12_to_18()` - 98 edges
10. `Widget` - 94 edges

## Surprising Connections (you probably didn't know these)
- `mylang_alloc()` --calls--> `kmalloc()`  [INFERRED]
  languages/runtime.c → kernel/heap.c
- `mylang_free()` --calls--> `kfree()`  [INFERRED]
  languages/runtime.c → kernel/heap.c
- `pkg_refresh()` --calls--> `pkg_count()`  [INFERRED]
  gui/apps.c → kernel/pkg.c
- `fuzz_fail()` --calls--> `exit()`  [INFERRED]
  tests/fuzz_runner.c → user/libc.c
- `kzalloc()` --calls--> `calloc()`  [INFERRED]
  tests/fuzz_runner.c → user/libc.c

## Import Cycles
- None detected.

## Communities (214 total, 22 thin omitted)

### Community 0 - "include/types.h"
Cohesion: 0.02
Nodes (41): fbterm_clear(), fbterm_init(), fbterm_putchar(), fbterm_write(), usb_hid_mouse_report(), usb_hid_report(), usb_hub_probe(), usb_probe() (+33 more)

### Community 1 - "apps.c"
Cohesion: 0.04
Nodes (136): sound_play_chime(), sound_play_click(), ramfs_read(), vfs_finddir(), vfs_write(), about_about_action(), about_close_action(), about_grid_action() (+128 more)

### Community 2 - "user/libc.h"
Cohesion: 0.01
Nodes (64): main(), main(), main(), main(), main(), main(), main(), main() (+56 more)

### Community 3 - "desktop.c"
Cohesion: 0.04
Nodes (122): app_files_drop_path(), app_open_about(), app_open_calendar(), app_open_diskusage(), app_open_editor(), app_open_files(), app_open_help(), app_open_network() (+114 more)

### Community 4 - "puts"
Cohesion: 0.03
Nodes (84): main(), main(), printf(), puts(), strcmp(), strncmp(), main(), pkg_help() (+76 more)

### Community 5 - "font_ui"
Cohesion: 0.06
Nodes (91): ac97_is_available(), virtio_net_mac(), about_paint(), cal_paint(), calc_paint(), du_button_rect(), du_paint(), editor_paint() (+83 more)

### Community 6 - "Terminal"
Cohesion: 0.05
Nodes (7): ANSIParser, Terminal, ScrollbackBuffer, SearchMatch, TerminalBuffer, TerminalCell, TerminalLine

### Community 7 - "syscall.c"
Cohesion: 0.04
Nodes (94): c_gui_create_surface(), c_gui_get_fb_info(), c_gui_set_framebuffer(), login_is_locked(), find_free_port(), find_port_by_name(), ipc_cap_check(), ipc_cap_grant() (+86 more)

### Community 8 - "libc.c"
Cohesion: 0.04
Nodes (86): off_t, pid_t, emit(), main(), sem_poster(), thread_entry(), main(), fail() (+78 more)

### Community 9 - "system.h"
Cohesion: 0.04
Nodes (60): hpet_delay_us(), hpet_get_frequency(), hpet_get_time_ns(), hpet_init(), hpet_is_available(), hpet_r64(), hpet_t, hpet_w64() (+52 more)

### Community 10 - "vtty.c"
Cohesion: 0.05
Nodes (81): entry(), screen_clear(), screen_init(), screen_putchar(), screen_scroll(), screen_set_color(), screen_set_cursor(), screen_sync_vga() (+73 more)

### Community 11 - "spin_lock_irqsave"
Cohesion: 0.05
Nodes (70): bcache_get_stats(), fsnotify_emit(), fsnotify_init(), fsnotify_poll(), fsnotify_watch(), vfs_getxattr(), vfs_removexattr(), vfs_setxattr() (+62 more)

### Community 12 - "files/Main.java"
Cohesion: 0.04
Nodes (11): Border, EmptyBorder, EtchedBorder, LineBorder, MatteBorder, TitledBorder, BorderFactory, Component (+3 more)

### Community 13 - ".repaint"
Cohesion: 0.06
Nodes (7): ToolBar, TabButton, ToolBar, Button, Dimension, ActionListener, Label

### Community 14 - "process.c"
Cohesion: 0.07
Nodes (72): cli(), hang(), hlt(), read_eflags(), sti(), latency_thread_func(), calibrate_cycles_per_ms(), latency_task() (+64 more)

### Community 15 - "gui/browser.c"
Cohesion: 0.08
Nodes (69): app_browser_tick(), app_open_browser(), app_open_browser_url(), br_addr_sync(), br_alive(), br_close_tab(), br_copy(), br_copy_n() (+61 more)

### Community 16 - "Widget"
Cohesion: 0.04
Nodes (6): BorderLayout, Container, Cursor, FlowLayout, LayoutManager, Widget

### Community 17 - "FileManagerWindow"
Cohesion: 0.05
Nodes (15): ClipboardManager, Operation, COPY, MOVE, FileActionEvent, FileActionListener, FileListPanel, FileManagerWindow (+7 more)

### Community 18 - "Window"
Cohesion: 0.04
Nodes (9): Main, Main, WindowAdapter, WindowEvent, WindowListener, Window, MouseAdapter, MouseAdapter (+1 more)

### Community 19 - "test_level7_drivers"
Cohesion: 0.04
Nodes (41): acpi_pm_get_battery(), acpi_pm_pop_event(), acpi_pm_push_event(), acpi_pm_set_lid(), acpi_pm_update_battery(), edid_parse(), edid_set_mode(), apply_deadzone() (+33 more)

### Community 20 - "stbtt_fontinfo"
Cohesion: 0.07
Nodes (69): main(), stbtt_BakeFontBitmap(), stbtt_BakeFontBitmap_internal(), stbtt_FindGlyphIndex(), stbtt_fontinfo, cff, charstrings, data (+61 more)

### Community 21 - "test_level8_storage_fs"
Cohesion: 0.06
Nodes (50): ext4_crc32c(), ext4_extent_lookup(), ext4_mount_vol(), iso9660_find_file(), iso9660_mount_vol(), ntfs_apply_fixup(), ntfs_mount_vol(), ntfs_read_resident_data() (+42 more)

### Community 22 - "sys_os_control"
Cohesion: 0.05
Nodes (60): sound_get_volume(), sound_set_volume(), driver_count(), mouse_get_sensitivity(), mouse_set_sensitivity(), novafs_print_stats(), settings_event(), settings_net_btn_oy() (+52 more)

### Community 23 - "Graphics"
Cohesion: 0.06
Nodes (3): Font, FontMetrics, Graphics

### Community 24 - "kprintf"
Cohesion: 0.07
Nodes (63): gen_meminfo(), c_gui_push_key_event(), input_push(), cpu_apply_microcode(), cpu_fpu_avx_init(), cpu_microcode_revision(), cpufreq_get_mhz(), cpufreq_init() (+55 more)

### Community 25 - "Time"
Cohesion: 0.05
Nodes (27): Uptime(), AfterFunc(), CheckTimers(), itoa2(), nanotime(), NewTicker(), nextTimer(), Now() (+19 more)

### Community 26 - "fuzz_harness.c"
Cohesion: 0.08
Nodes (49): avl_count(), avl_first(), avl_height(), avl_init(), avl_insert(), avl_lookup(), avl_next(), avl_remove() (+41 more)

### Community 27 - "fat16.c"
Cohesion: 0.10
Nodes (50): fat_bad_cluster(), fat_build_node(), fat_chain_append(), fat_chain_truncate(), fat_cluster_bytes(), fat_days_from_civil(), fat_dir_create(), fat_dir_find_free_slot() (+42 more)

### Community 28 - "MouseEvent"
Cohesion: 0.06
Nodes (8): FileListItem, MouseAdapter, MouseAdapter, TerminalMouseListener, MouseAdapter, MouseEvent, MouseListener, MouseMotionListener

### Community 29 - "TabBar"
Cohesion: 0.05
Nodes (11): FileOperationEvent, FileOperationListener, StatusBar, TabBar, MouseAdapter, TabChangeEvent, TabChangeListener, TabCloseEvent (+3 more)

### Community 30 - "wm.c"
Cohesion: 0.09
Nodes (55): game_open_2048(), game_open_tictactoe(), anim_adopt_visual(), anim_alpha_now(), anim_begin(), anim_cancel(), anim_eval(), anim_lerp() (+47 more)

### Community 31 - "stbtt_fontinfo"
Cohesion: 0.07
Nodes (59): stbtt_BakeFontBitmap(), stbtt_BakeFontBitmap_internal(), stbtt_FindGlyphIndex(), stbtt_fontinfo, cff, charstrings, data, fdselect (+51 more)

### Community 32 - "paging.c"
Cohesion: 0.09
Nodes (52): clac(), stac(), elf64_phdr_off(), elf_load(), elf_load64(), elf_validate(), elf_validate64(), iommu_init() (+44 more)

### Community 33 - "test_lib.c"
Cohesion: 0.05
Nodes (34): ERR_PTR(), IS_ERR(), PTR_ERR(), zram_compress_page(), zram_compressed_bytes(), zram_decompress_page(), zram_free_page(), zram_init() (+26 more)

### Community 34 - "terminal.c"
Cohesion: 0.09
Nodes (60): memmove(), term_add_tab(), term_atoi(), term_calc_content_area(), term_close_tab(), term_execute_builtin(), term_execute_show_devices(), term_get_active_tab() (+52 more)

### Community 35 - "hmac_sha256"
Cohesion: 0.07
Nodes (40): fp_enroll(), fp_verify(), sc_build_apdu(), wifi_add_scan_bss(), wifi_connect_bss(), wifi_get_bss(), wifi_get_state(), wifi_load_firmware() (+32 more)

### Community 36 - "process.h"
Cohesion: 0.07
Nodes (42): mmap_cleanup_process(), mmap_clone_process(), mmap_init(), process_table_capacity(), process_table_get(), rl_sys_getrlimit(), rl_sys_setrlimit(), rlimit_cpu_exceeded() (+34 more)

### Community 38 - "syscall_tinygo.go"
Cohesion: 0.08
Nodes (47): asm_hlt(), Close(), CreateWindow(), DestroyWindow(), Execve(), Exit(), FocusWindow(), Fork() (+39 more)

### Community 39 - "lib/stb_truetype.h"
Cohesion: 0.08
Nodes (45): equal(), stbtt__active_edge, next, stbtt__add_point(), stbtt__check_size16, stbtt__check_size32, stbtt__compute_crossings_x(), stbtt__cuberoot() (+37 more)

### Community 40 - "c_gui.c"
Cohesion: 0.07
Nodes (36): blend_chan(), blend_over(), c_gui_destroy_surface(), c_gui_draw_ellipse(), c_gui_draw_ellipse_filled(), c_gui_draw_line(), c_gui_draw_rect(), c_gui_draw_text() (+28 more)

### Community 41 - "atomic.h"
Cohesion: 0.09
Nodes (33): atomic32_add_fetch(), atomic32_cmpxchg(), atomic32_dec(), atomic32_dec_and_test(), atomic32_inc(), atomic32_read(), atomic32_set(), atomic32_sub_fetch() (+25 more)

### Community 42 - "settings.c"
Cohesion: 0.10
Nodes (41): setlocale(), strncpy(), tz_set(), add_button(), add_dropdown(), add_section(), add_slider(), add_toggle() (+33 more)

### Community 43 - "game_chess.c"
Cohesion: 0.14
Nodes (36): chess_event(), chess_paint(), chess_reset_hook(), chess_tick(), chs_ai_move(), chs_apply(), chs_attacked(), chs_black() (+28 more)

### Community 44 - "vfs_resolve_path"
Cohesion: 0.08
Nodes (36): dcache_add_internal(), dcache_init(), dcache_lookup_internal(), vfs_chmod(), vfs_chown(), vfs_dcache_add(), vfs_follow_symlink(), vfs_fsync() (+28 more)

### Community 45 - "workqueue.c"
Cohesion: 0.11
Nodes (33): cron_add_job(), cron_init(), cron_job_count(), cron_trampoline(), rwlock_init(), rwlock_rdlock(), rwlock_rdunlock(), rwlock_wrlock() (+25 more)

### Community 46 - "virtio.c"
Cohesion: 0.12
Nodes (36): e1000_init(), config_u32(), config_u64(), submit_locked(), virtio_blk_init(), find_virtio_cap(), map_bar_virt(), virtio_net_init() (+28 more)

### Community 47 - "theme.c"
Cohesion: 0.18
Nodes (36): scr_bounds(), th_accent_rim(), th_band_alpha(), th_control_edge(), th_control_fill(), th_disabled_edge(), th_disabled_fill(), th_disabled_ink() (+28 more)

### Community 48 - "close"
Cohesion: 0.08
Nodes (31): main(), main(), main(), main(), main(), crc32(), format_fat16(), generate_guid() (+23 more)

### Community 49 - "STBTT_DEF"
Cohesion: 0.12
Nodes (36): main(), stbtt_BakeFontBitmap(), stbtt_BakeFontBitmap_internal(), stbtt_FindGlyphIndex(), stbtt_FreeBitmap(), stbtt_FreeSDF(), stbtt_GetBakedQuad(), stbtt_GetCodepointBitmapBox() (+28 more)

### Community 50 - "ttUSHORT"
Cohesion: 0.10
Nodes (40): stbtt_CompareUTF8toUTF16_bigendian(), stbtt_CompareUTF8toUTF16_bigendian_internal(), stbtt__CompareUTF8toUTF16_bigendian_prefix(), stbtt__find_table(), stbtt_FindMatchingFont(), stbtt_FindMatchingFont_internal(), stbtt__get_svg(), stbtt__GetCoverageIndex() (+32 more)

### Community 51 - "inb"
Cohesion: 0.10
Nodes (29): ac97_stop(), mouse_init(), mouse_read(), mouse_wait_input(), mouse_wait_output(), mouse_write(), ps2_init(), ps2_keyboard_read() (+21 more)

### Community 52 - "fb_add_damage"
Cohesion: 0.14
Nodes (32): fbterm_draw(), fb_add_damage(), fb_get_backbuffer(), fb_get_info(), fb_get_stride(), devfb_write(), gui_blit(), gui_clear() (+24 more)

### Community 53 - "DrawSurface"
Cohesion: 0.15
Nodes (22): Color, Theme, DrawDesktopIcons(), drawIconAt(), alphaBlend(), DrawSurface, TextWidth(), renderFrame() (+14 more)

### Community 54 - "menu.c"
Cohesion: 0.15
Nodes (34): about_build_menus(), files_open_ctx(), br_build_menus(), dock_open_ctx(), anim_elapsed(), anim_now(), close_submenus_of(), menu_first_enabled() (+26 more)

### Community 55 - "stbtt_fontinfo"
Cohesion: 0.07
Nodes (39): stbtt_fontinfo, cff, charstrings, data, fdselect, fontdicts, fontstart, glyf (+31 more)

### Community 56 - "user/browser.c"
Cohesion: 0.16
Nodes (36): fb_draw_pixel(), mouse_get_state(), timer_get_ticks(), alpha_blend(), browser_draw(), browser_draw_bookmarks_bar(), browser_draw_downloads(), browser_draw_nav_buttons() (+28 more)

### Community 57 - "drivers/input.c"
Cohesion: 0.09
Nodes (26): input_detect_all(), input_event_from_mouse(), input_find_device(), input_get_system(), input_init(), input_process_mouse_events(), input_register_device(), input_set_cursor() (+18 more)

### Community 58 - "xhci.c"
Cohesion: 0.15
Nodes (34): usb_hid_dev_t, usb_hid_parse_cfgdesc(), usb_hid_poll(), usb_hid_set_dev(), xhci_address_device(), xhci_busy_tick(), xhci_clear_input(), xhci_cmd() (+26 more)

### Community 59 - "file_explorer.c"
Cohesion: 0.12
Nodes (37): c_gui_get_window(), window_t, draw_address_bar(), draw_char_fb(), draw_file_list(), draw_rect_fb(), draw_round_rect_fb(), draw_sidebar() (+29 more)

### Community 60 - "acpi.c"
Cohesion: 0.08
Nodes (21): pci_ecam_init(), acpi_aml_eval_int(), acpi_aml_scan_dsdt(), acpi_checksum(), acpi_find_table(), acpi_get_fadt(), acpi_get_ioapic_addr(), acpi_init() (+13 more)

### Community 61 - "wm_invalidate"
Cohesion: 0.17
Nodes (32): ac97_beep(), sound_play_tone(), cal_event(), calc_event(), du_event(), editor_button_at(), files_begin_edit(), files_child_at() (+24 more)

### Community 62 - "popup.c"
Cohesion: 0.12
Nodes (29): batt_lock(), batt_logout(), batt_restart(), batt_shutdown(), cal_next(), cal_prev(), launch_settings(), net_open_settings() (+21 more)

### Community 63 - "spinlock.h"
Cohesion: 0.12
Nodes (26): spin_lock(), spin_unlock(), spinlock_init(), spinlock_t, blkdev_init(), ld_lock(), ld_unlock(), lockdep_cpu_id() (+18 more)

### Community 64 - "sleep_ms"
Cohesion: 0.06
Nodes (20): dev_cc_compile_ret(), atoi(), input_pump(), sleep_ms(), main(), main(), main(), main() (+12 more)

### Community 65 - "crypto.c"
Cohesion: 0.12
Nodes (27): dmcrypt_init_dev(), dmcrypt_read(), dmcrypt_sector_nonce(), dmcrypt_write(), chacha20_block(), chacha20_xor(), csprng_bytes(), csprng_init() (+19 more)

### Community 66 - "widget.c"
Cohesion: 0.14
Nodes (23): app_open_imageviewer(), app_open_notes(), app_open_packagemanager(), app_open_settings(), menu_build_widgets(), button_event(), button_paint(), field_event() (+15 more)

### Community 67 - "fontbake/stb_truetype.h"
Cohesion: 0.15
Nodes (35): stbtt__check_size16, stbtt__check_size32, stbtt_CompareUTF8toUTF16_bigendian(), stbtt_CompareUTF8toUTF16_bigendian_internal(), stbtt__CompareUTF8toUTF16_bigendian_prefix(), stbtt__find_table(), stbtt_FindMatchingFont(), stbtt_FindMatchingFont_internal() (+27 more)

### Community 68 - "blkdev.c"
Cohesion: 0.13
Nodes (30): submit(), virtio_blk_write(), ata_backend_read(), ata_backend_write(), blkdev_at(), blkdev_count(), blkdev_first_disk(), blkdev_flush() (+22 more)

### Community 69 - "desktop.go"
Cohesion: 0.09
Nodes (25): asm_hlt(), unreachable(), clampInt(), getMousePos(), HandleMouseDown(), HandleMouseMove(), HandleMouseUp(), hitTestIcon() (+17 more)

### Community 70 - "mkbake/stb_truetype.h"
Cohesion: 0.16
Nodes (33): stbtt__check_size16, stbtt__check_size32, stbtt_CompareUTF8toUTF16_bigendian(), stbtt_CompareUTF8toUTF16_bigendian_internal(), stbtt__CompareUTF8toUTF16_bigendian_prefix(), stbtt__find_table(), stbtt_FindMatchingFont(), stbtt_FindMatchingFont_internal() (+25 more)

### Community 72 - "KeyEvent"
Cohesion: 0.08
Nodes (4): TerminalKeyListener, KeyAdapter, KeyEvent, KeyListener

### Community 73 - "ksprintf"
Cohesion: 0.13
Nodes (28): gen_version(), gen_ac_online(), gen_ac_type(), gen_bat_capacity(), gen_bat_present(), gen_bat_status(), gen_bat_voltage(), gen_net_driver() (+20 more)

### Community 74 - "stbtt_pack_context"
Cohesion: 0.06
Nodes (28): stbrp_init_target(), stbrp_pack_rects(), stbrp_rect, h, id, w, was_packed, x (+20 more)

### Community 75 - "stbtt__edge"
Cohesion: 0.09
Nodes (31): stbtt__active_edge, next, stbtt__add_point(), stbtt__edge, invert, x0, x1, y0 (+23 more)

### Community 76 - "gui/surface.c"
Cohesion: 0.14
Nodes (25): desktop_set_screen(), desktop_shutdown(), rect_is_empty(), px_blend_over(), rr_coverage(), surface_blit_surface(), surface_clear(), surface_clear_damage() (+17 more)

### Community 77 - "toolkit_ext.c"
Cohesion: 0.07
Nodes (25): tk_a11y_add_node(), tk_a11y_focus_next(), tk_a11y_get_config(), tk_a11y_get_focused(), tk_a11y_init(), tk_a11y_set_options(), tk_assoc_init(), tk_assoc_lookup() (+17 more)

### Community 78 - "stbtt__edge"
Cohesion: 0.10
Nodes (29): stbtt__active_edge, next, stbtt__add_point(), stbtt__edge, invert, x0, x1, y0 (+21 more)

### Community 79 - "NativeGUI"
Cohesion: 0.09
Nodes (3): NativeGUI, Rect, Window

### Community 80 - "thread.go"
Cohesion: 0.11
Nodes (17): allocm(), clearMemory(), copyMemory(), freem(), mallocgc(), memclrNoHeapPointers(), memmove(), newobject() (+9 more)

### Community 81 - "init_phase_drivers"
Cohesion: 0.13
Nodes (29): ac97_init(), acpi_pm_init(), backlight_init(), biometric_sc_init(), bt_init(), copy_field(), driver_register(), driver_seed_core() (+21 more)

### Community 82 - "novafs.c"
Cohesion: 0.20
Nodes (27): alloc_block(), alloc_inode(), bitmap_clear(), bitmap_get(), bitmap_set(), create_vfs_node_for(), free_block(), free_inode() (+19 more)

### Community 83 - "stbtt_pack_context"
Cohesion: 0.07
Nodes (26): stbrp_init_target(), stbrp_pack_rects(), stbrp_rect, h, id, w, was_packed, x (+18 more)

### Community 84 - "stbtt_pack_context"
Cohesion: 0.07
Nodes (26): stbrp_init_target(), stbrp_pack_rects(), stbrp_rect, h, id, w, was_packed, x (+18 more)

### Community 85 - "signal.c"
Cohesion: 0.13
Nodes (25): registers_t, sig_default_action(), sig_handler_is_user(), sig_killpg_common(), sig_lowest(), sig_stack_mapped(), sig_stops(), sig_sys_getpgrp() (+17 more)

### Community 86 - "pci_read_cfg"
Cohesion: 0.17
Nodes (23): ac97_probe(), ahci_probe(), gpu_vendor_get_primary(), gpu_vendor_identify(), gpu_vendor_probe(), nvme_probe(), pci_enable_msi(), pci_enable_msix() (+15 more)

### Community 87 - "init_phase_core"
Cohesion: 0.14
Nodes (21): proc_add_file(), proc_dyn_read(), procfs_init(), ramfs_add_child(), ramfs_create_dir(), ramfs_create_file(), ramfs_find(), ramfs_finddir() (+13 more)

### Community 88 - "net.c"
Cohesion: 0.11
Nodes (15): arp_init(), dns_set_server(), eth_get_mac(), eth_init(), icmp_checksum(), icmp_handle_packet(), icmp_init(), icmp_send_echo() (+7 more)

### Community 89 - "tcp.c"
Cohesion: 0.21
Nodes (23): arp_resolve(), arp_send_request(), htonl(), htons(), eth_send(), http_build_request(), http_client_get(), http_client_post() (+15 more)

### Community 90 - "pmm_free_page"
Cohesion: 0.17
Nodes (23): wallpaper_storage_alloc(), dma_alloc(), bitmap_clear(), bitmap_set(), bitmap_test(), pmm_alloc_contiguous(), pmm_alloc_page_locked(), pmm_frame_index() (+15 more)

### Community 91 - "pkg.c"
Cohesion: 0.15
Nodes (20): ar_parse_size(), ar_trim_name(), deb_extract_data_tar(), deb_install_from_ar(), gzip_decompress(), pkg_count(), pkg_dpkg_status(), pkg_find() (+12 more)

### Community 92 - "framebuffer.c"
Cohesion: 0.16
Nodes (24): bga_read(), bga_write(), fb_clear_damage(), fb_copy_to_lfb(), fb_damage_count(), fb_detect(), fb_dst(), fb_fill() (+16 more)

### Community 94 - "nsfetch.c"
Cohesion: 0.13
Nodes (15): nsfetch_bounded_len(), nsfetch_from_http(), nsfetch_from_vfs(), nsfetch_is_blocked_url(), nsfetch_last_error(), nsfetch_load(), nsfetch_reset(), nsfetch_seed_test_pages() (+7 more)

### Community 95 - "test_levels_12_to_18"
Cohesion: 0.14
Nodes (20): shell_alt_tab_next(), shell_capture_get(), shell_ext_init(), shell_oobe_advance(), shell_oobe_get_step(), shell_oobe_is_complete(), shell_quick_get(), shell_quick_set() (+12 more)

### Community 96 - "FileTreeNode"
Cohesion: 0.14
Nodes (4): FileTreeNode, FileTreePanel, TreeSelectionEvent, TreeSelectionListener

### Community 97 - "ata.c"
Cohesion: 0.19
Nodes (18): ata_delay_400ns(), ata_format_string(), ata_get_device(), ata_identify(), ata_init(), ata_read_sectors(), ata_smart_status(), ata_wait_bsy() (+10 more)

### Community 98 - "window_id_t"
Cohesion: 0.11
Nodes (23): c_gui_create_window(), c_gui_destroy_window(), c_gui_focus_window(), c_gui_get_window_rect(), c_gui_invalidate_window(), c_gui_set_focus(), c_gui_set_window_rect(), c_gui_set_window_title() (+15 more)

### Community 100 - "game_base.c"
Cohesion: 0.16
Nodes (17): game_bind(), game_close_thunk(), game_draw_status(), game_event_thunk(), game_high_load(), game_high_save(), game_menu_build(), game_new_score() (+9 more)

### Community 101 - "game_solitaire.c"
Cohesion: 0.22
Nodes (17): game_sound_eat(), game_open_solitaire(), sol_can_place(), sol_deal(), sol_dest_at(), sol_draw_stock(), sol_finish(), sol_geom() (+9 more)

### Community 102 - "blit.c"
Cohesion: 0.29
Nodes (19): blend_pixel(), blit_bcast(), blit_blend(), blit_blend4(), blit_clip_rect(), blit_copy(), blit_copy_alpha(), blit_div255() (+11 more)

### Community 103 - "game_breakout.c"
Cohesion: 0.20
Nodes (17): game_sound_hit(), brk_build_level(), brk_close(), brk_event(), brk_launch(), brk_level_clear(), brk_miss(), brk_paddle_bounce() (+9 more)

### Community 104 - "adv_platform.c"
Cohesion: 0.15
Nodes (17): adv_platform_init(), compat_detect_binary(), compat_linux_syscall_map(), ctr_alloc_mem(), ctr_create(), ctr_get(), mdm_check_compliance(), mdm_enroll() (+9 more)

### Community 105 - "alps.c"
Cohesion: 0.20
Nodes (19): alps_create(), alps_decode_packet_v1_v2(), alps_decode_packet_v3_v4(), alps_disable(), alps_enable(), alps_handle_irq(), alps_init(), alps_poll() (+11 more)

### Community 106 - "kmalloc"
Cohesion: 0.29
Nodes (17): ext2_alloc_block(), ext2_fsck(), ext2_get_file_block(), ext2_make_vnode(), ext2_mount(), ext2_probe(), ext2_read_block(), ext2_read_inode() (+9 more)

### Community 107 - "net/socket.c"
Cohesion: 0.11
Nodes (18): sys_accept_wrapper(), sys_listen_wrapper(), sys_socket_wrapper(), accept(), close(), getsockopt(), listen(), poll() (+10 more)

### Community 108 - "game_memory.c"
Cohesion: 0.22
Nodes (16): game_open_memory(), mem_card_at(), mem_color(), mem_deal(), mem_event(), mem_flip(), mem_layout(), mem_point() (+8 more)

### Community 109 - "game_sudoku.c"
Cohesion: 0.23
Nodes (14): game_open_sudoku(), sud_at(), sud_cell_rect(), sud_clip(), sud_dupe(), sud_fill(), sud_geom(), sud_outline() (+6 more)

### Community 110 - "registers"
Cohesion: 0.09
Nodes (23): registers, cs, err_code, int_no, r10, r11, r12, r13 (+15 more)

### Community 111 - "fuzz_runner.c"
Cohesion: 0.11
Nodes (11): heap_get_corruption_count(), bcache_read(), bcache_sync(), bcache_write(), blkdev_read(), fuzz_fail(), kfree(), kmalloc() (+3 more)

### Community 112 - "sync.c"
Cohesion: 0.26
Nodes (19): futex_get(), futex_hash(), futex_lookup(), futex_put(), sync_create(), sync_find(), sync_park(), sync_sys_cond_broadcast() (+11 more)

### Community 113 - "strlen"
Cohesion: 0.19
Nodes (22): keyboard_get_modifiers(), browser_add_tab(), browser_close_tab(), browser_go_back(), browser_go_forward(), browser_go_home(), browser_handle_key_down(), browser_handle_mouse_down() (+14 more)

### Community 114 - "nvme.c"
Cohesion: 0.19
Nodes (15): nvme_blk_read(), nvme_blk_write(), nvme_build_rw_cmd(), nvme_cqe_status_ok(), nvme_init(), nvme_read(), nvme_read32(), nvme_read64() (+7 more)

### Community 115 - "stdint.h"
Cohesion: 0.15
Nodes (3): gesture_tick(), inputd_init(), main()

### Community 116 - "mphalport.c"
Cohesion: 0.11
Nodes (17): main(), print_hex(), print_int(), putchar(), mp_hal_delay_ms(), mp_hal_delay_us(), mp_hal_disable_irq(), mp_hal_enable_irq() (+9 more)

### Community 117 - "keyboard.c"
Cohesion: 0.17
Nodes (16): kbd_device_command(), kbd_wait_ibf(), kbd_wait_obf(), keyboard_callback(), keyboard_get_event(), keyboard_handle_key_down(), keyboard_handle_key_up(), keyboard_init() (+8 more)

### Community 118 - "synaptics.c"
Cohesion: 0.23
Nodes (17): abs_int(), synaptics_create(), synaptics_decode_packet(), synaptics_disable(), synaptics_enable(), synaptics_handle_irq(), synaptics_init(), synaptics_poll() (+9 more)

### Community 119 - "dynlink.c"
Cohesion: 0.15
Nodes (15): aslr_exec_base(), aslr_init(), aslr_kernel_heap_slide(), aslr_mmap_base(), aslr_rand(), aslr_stack_base(), read_tsc(), dlsym() (+7 more)

### Community 120 - "text.c"
Cohesion: 0.30
Nodes (16): blend_cov_row(), blend_cov_row_soft(), draw_glyph(), draw_glyph_fade(), draw_str(), gamma_init(), isqrt_int(), kern_of() (+8 more)

### Community 121 - ".Terminal"
Cohesion: 0.13
Nodes (4): TerminalFocusListener, FocusAdapter, FocusEvent, FocusListener

### Community 122 - "gfx_ext.c"
Cohesion: 0.13
Nodes (14): color_apply_srgb_gamma(), color_hdr_tonemap(), display_connected_count(), display_get_output(), display_hotplug(), display_scale_px(), gfx_3d_draw_triangle(), gfx_3d_init() (+6 more)

### Community 123 - "devfs.c"
Cohesion: 0.18
Nodes (18): keyboard_getchar(), devblock_close(), devblock_open(), devconsole_read(), devconsole_write(), devfb_read(), devfs_finddir(), devfs_init() (+10 more)

### Community 124 - "install_maint.c"
Cohesion: 0.12
Nodes (16): im_ab_boot_tick(), im_ab_init(), im_ab_mark_good(), im_ab_stage_update(), im_crash_report_set_optin(), im_crash_report_submit(), im_factory_reset(), im_fw_stage_update() (+8 more)

### Community 125 - "main.go"
Cohesion: 0.18
Nodes (13): GetDrawSurface(), createAboutWindow(), createTerminalWindow(), drawAboutContent(), drawTerminalContent(), drawWindowFrame(), initDesktopIcons(), main() (+5 more)

### Community 126 - "game_mines.c"
Cohesion: 0.24
Nodes (14): game_open_minesweeper(), mines_event(), mines_tick(), mn_counts(), mn_digit_color(), mn_finish(), mn_flag(), mn_flood() (+6 more)

### Community 127 - "game_tetris.c"
Cohesion: 0.22
Nodes (14): game_open_tetris(), tet_clear(), tet_color(), tet_event(), tet_hit(), tet_itoa(), tet_lock(), tet_place() (+6 more)

### Community 128 - "stbtt__buf"
Cohesion: 0.36
Nodes (19): stbtt__buf_get(), stbtt__buf_get8(), stbtt__buf_peek8(), stbtt__buf_range(), stbtt__buf_seek(), stbtt__buf_skip(), stbtt__cff_get_index(), stbtt__cff_index_count() (+11 more)

### Community 129 - "mpthreadport.h"
Cohesion: 0.14
Nodes (11): mp_thread_create(), mp_thread_get_id(), mp_thread_join(), mp_thread_mutex_deinit(), mp_thread_mutex_init(), mp_thread_mutex_lock(), mp_thread_mutex_unlock(), mp_thread_sema_deinit() (+3 more)

### Community 130 - "bcache.c"
Cohesion: 0.33
Nodes (15): acquire_block(), bcache_fetch(), bcache_init(), bcache_invalidate(), bcache_read(), bcache_release(), bcache_sync(), bcache_write() (+7 more)

### Community 131 - "test_bitmap_and_id_alloc"
Cohesion: 0.26
Nodes (13): bitmap_clear(), bitmap_clear_range(), bitmap_find_contiguous(), bitmap_find_first_free(), bitmap_init(), bitmap_set(), bitmap_set_range(), bitmap_test() (+5 more)

### Community 132 - "efi_main_c"
Cohesion: 0.25
Nodes (11): efi_main_c(), efi_mem_type_to_boot(), efi_memcpy(), efi_memset(), efi_print(), efi_print_hex(), efi_read_esp_file(), efi_sha256() (+3 more)

### Community 133 - "graphics/compositor.c"
Cohesion: 0.22
Nodes (12): compositor_add_surface(), compositor_create(), compositor_destroy(), compositor_redraw_region(), compositor_remove_surface(), compositor_render(), compositor_render_full(), compositor_set_background() (+4 more)

### Community 134 - "elantech.c"
Cohesion: 0.26
Nodes (16): elantech_create(), elantech_decode_packet(), elantech_disable(), elantech_enable(), elantech_handle_irq(), elantech_init(), elantech_poll(), elantech_query_byte() (+8 more)

### Community 135 - "game_pong.c"
Cohesion: 0.23
Nodes (13): game_clock_init(), game_clock_steps(), field_size(), game_open_pong(), iclamp(), pong_bounce(), pong_event(), pong_launch() (+5 more)

### Community 136 - "stbtt__buf"
Cohesion: 0.38
Nodes (18): stbtt__buf_get(), stbtt__buf_get8(), stbtt__buf_peek8(), stbtt__buf_range(), stbtt__buf_seek(), stbtt__buf_skip(), stbtt__cff_get_index(), stbtt__cff_index_count() (+10 more)

### Community 137 - "stbtt__buf"
Cohesion: 0.38
Nodes (18): stbtt__buf_get(), stbtt__buf_get8(), stbtt__buf_peek8(), stbtt__buf_range(), stbtt__buf_seek(), stbtt__buf_skip(), stbtt__cff_get_index(), stbtt__cff_index_count() (+10 more)

### Community 138 - "game_flappy.c"
Cohesion: 0.26
Nodes (12): flappy_event(), flappy_tick(), flp_end(), flp_flap(), flp_hits_pipe(), flp_layout(), flp_rand(), flp_reset() (+4 more)

### Community 139 - "game_2048.c"
Cohesion: 0.22
Nodes (13): g2_any_moves(), g2_event(), g2_has(), g2_ink(), g2_map(), g2_move(), g2_rand(), g2_reset() (+5 more)

### Community 140 - "byteorder.h"
Cohesion: 0.23
Nodes (16): arp_handle_packet(), arp_update(), ntohl(), ntohs(), eth_recv(), ip_recv(), ipv6_handle_packet(), net_poll() (+8 more)

### Community 141 - "storage.c"
Cohesion: 0.23
Nodes (14): virtio_blk_get_capacity(), auth_add_user(), auth_export_records(), auth_import_record(), storage_get_backend_name(), storage_get_devices(), storage_init(), storage_is_available() (+6 more)

### Community 142 - "cursor.c"
Cohesion: 0.16
Nodes (13): c_gui_init(), c_gui_init_fonts(), cursor_context(), cursor_init(), cursor_set_context(), cursor_set_shape(), cursor_shape(), shape_for() (+5 more)

### Community 143 - "crash.c"
Cohesion: 0.19
Nodes (12): crash_dump_check(), crash_dump_save(), crash_hexdump(), crash_stack_map(), dump_addr_ok(), is_valid_stack_ptr(), walk_stack(), isr_handler() (+4 more)

### Community 144 - "graphics/surface.c"
Cohesion: 0.35
Nodes (13): surface_clear(), surface_color_to_uint32(), surface_create(), surface_draw_char(), surface_draw_hline(), surface_draw_rect(), surface_draw_rounded_rect(), surface_draw_text() (+5 more)

### Community 145 - "game_snake.c"
Cohesion: 0.26
Nodes (12): game_sound_win(), game_open_snake(), snake_event(), snake_tick(), snk_end(), snk_layout(), snk_occupied(), snk_place_food() (+4 more)

### Community 147 - "dhcp.c"
Cohesion: 0.24
Nodes (15): dhcp_discover(), dhcp_get_ip(), dhcp_init(), dhcp_parse_msg_type(), dhcp_parse_yiaddr(), dhcp_renew(), dhcp_send_request(), dhcp_set_chaddr() (+7 more)

### Community 148 - "sysapps_ext.c"
Cohesion: 0.15
Nodes (8): arch_parse_tar(), arch_parse_zip_lfh(), camera_app_snap(), camera_app_start(), img_viewer_open(), media_player_load(), media_player_seek(), pdf_parse_header()

### Community 149 - "heap.c"
Cohesion: 0.32
Nodes (14): gen_memleaks(), heap_check_corruption(), heap_ensure_init(), heap_enter(), heap_exit(), heap_grow_locked(), heap_init(), heap_leak_report() (+6 more)

### Community 150 - "scene_graph.c"
Cohesion: 0.21
Nodes (11): comp_damage_add(), comp_damage_propagate(), comp_handle_msg(), comp_hit_test(), comp_merge_node_damage(), comp_node_create(), comp_node_destroy(), comp_scene_create() (+3 more)

### Community 151 - "vga_gfx.c"
Cohesion: 0.18
Nodes (11): gfx_clear(), gfx_draw_char(), gfx_draw_circle(), gfx_draw_line(), gfx_draw_rect(), gfx_draw_string(), gfx_fill_circle(), gfx_init() (+3 more)

### Community 152 - "game_tictactoe.c"
Cohesion: 0.34
Nodes (12): ttt_ai_move(), ttt_cell_at(), ttt_end(), ttt_event(), ttt_layout(), ttt_on_line(), ttt_pick(), ttt_player_move() (+4 more)

### Community 153 - "service.c"
Cohesion: 0.21
Nodes (10): find_service(), service_get(), service_init(), service_register(), service_report_crash(), service_restart(), service_start(), service_status() (+2 more)

### Community 154 - "term_draw_tab_bar"
Cohesion: 0.20
Nodes (16): strcat(), alpha_blend(), draw_char_scaled(), draw_line(), draw_round_rect(), draw_shadow(), draw_string_ellipsis(), draw_string_scaled() (+8 more)

### Community 155 - "http.c"
Cohesion: 0.18
Nodes (7): lower_ascii(), strncasecmp(), http_body_complete(), http_build_response(), http_find_body(), http_parse_request(), http_parse_response()

### Community 156 - "stbtt_vertex"
Cohesion: 0.20
Nodes (14): equal(), stbtt__close_shape(), stbtt__compute_crossings_x(), stbtt__cuberoot(), stbtt_FreeShape(), stbtt_GetCodepointSDF(), stbtt_GetCodepointShape(), stbtt_GetGlyphSDF() (+6 more)

### Community 157 - "boot_recovery.c"
Cohesion: 0.21
Nodes (9): boot_mgr_add_entry(), boot_mgr_count(), boot_mgr_get(), boot_mgr_init(), boot_mgr_preserve_other_os(), boot_recovery_repair(), uefi_get_quirk_flags(), im_backup_create() (+1 more)

### Community 158 - "devplatform.c"
Cohesion: 0.18
Nodes (11): abi_check_compat(), ddk_validate_driver_abi(), dev_dbg_attach(), dev_dbg_step(), doc_lookup_symbol(), mypkg_verify_bundle(), prof_init(), prof_record_sample() (+3 more)

### Community 159 - "biometric_sc.h"
Cohesion: 0.14
Nodes (13): fp_template, hash, fp_template_t, uid, used, sc_atr_info, hist, hist_len (+5 more)

### Community 160 - "mouse.c"
Cohesion: 0.21
Nodes (9): apply_sensitivity(), get_screen_bounds(), mouse_callback(), mouse_input(), mouse_process_packet(), mouse_queue_event(), mouse_set_position(), c_gui_push_mouse_event() (+1 more)

### Community 161 - "sdmmc.c"
Cohesion: 0.34
Nodes (12): sdhci_r32(), sdhci_r8(), sdhci_send_cmd(), sdhci_w16(), sdhci_w32(), sdhci_w8(), sdmmc_blk_read(), sdmmc_blk_write() (+4 more)

### Community 162 - "syscall.go"
Cohesion: 0.18
Nodes (5): GetSurface(), Gosched(), SetSurfacePixels(), Yield(), Surface

### Community 163 - "logo.c"
Cohesion: 0.29
Nodes (9): blend_px(), dist_sq_segment(), draw_bb_text(), draw_glow_circle(), isqrt(), lerp_color(), logo_draw_badge(), logo_draw_buffer() (+1 more)

### Community 164 - "unix_socket.c"
Cohesion: 0.25
Nodes (11): alloc_socket(), get_socket(), sys_accept(), sys_bind(), sys_connect(), sys_listen(), sys_socket(), sys_socket_close() (+3 more)

### Community 165 - "stbtt_vertex"
Cohesion: 0.22
Nodes (13): equal(), stbtt__close_shape(), stbtt__compute_crossings_x(), stbtt__cuberoot(), stbtt_FreeShape(), stbtt_GetCodepointShape(), stbtt_GetGlyphSDF(), stbtt_GetGlyphShape() (+5 more)

### Community 166 - "driver.c"
Cohesion: 0.24
Nodes (9): bus_register(), device_hotplug(), device_register(), device_remove(), device_resume_all(), device_suspend_all(), driver_model_init(), driver_module_register() (+1 more)

### Community 167 - "pipe.c"
Cohesion: 0.19
Nodes (7): pipe_create(), pipe_init(), pipe_read(), pipe_write(), ipc_init(), ipc_recv(), ipc_send()

### Community 168 - "kernel/socket.c"
Cohesion: 0.28
Nodes (11): alloc_socket(), get_socket(), socket_init(), sys_accept(), sys_bind(), sys_connect(), sys_listen(), sys_socket() (+3 more)

### Community 169 - "e1000.c"
Cohesion: 0.27
Nodes (8): e1000_irq(), e1000_net_recv_cb(), e1000_net_send_cb(), e1000_r32(), e1000_read_eeprom(), e1000_recv(), e1000_send(), e1000_w32()

### Community 170 - "gui/input.c"
Cohesion: 0.18
Nodes (9): mouse_get_position(), desktop_main(), desktop_run(), input_button_down(), input_mouse_x(), input_mouse_y(), input_pending(), input_poll() (+1 more)

### Community 171 - "wm_compose"
Cohesion: 0.32
Nodes (9): rect_inset(), rect_intersect(), rect_overlap(), rect_union(), damage_last_visual(), draw_alt_tab_overlay(), draw_snap_preview(), fit_prefix() (+1 more)

### Community 172 - "media_srv.c"
Cohesion: 0.18
Nodes (9): audio_get_active_device(), audio_mix_two(), audio_set_device_plug(), audio_stream_open(), audio_stream_set_volume(), hw_vdec_decode_slice(), hw_vdec_open(), ipp_build_request() (+1 more)

### Community 173 - "portald.c"
Cohesion: 0.38
Nodes (10): main(), portald_handle_close_surface(), portald_handle_commit(), portald_handle_create_surface(), portald_handle_damage(), portald_handle_hello(), portald_init(), portald_process_message() (+2 more)

### Community 174 - "ahci.c"
Cohesion: 0.29
Nodes (6): ahci_blk_read(), ahci_blk_write(), ahci_build_rw_fis(), ahci_issue_cmd(), ahci_read(), ahci_write()

### Community 175 - "hda.c"
Cohesion: 0.29
Nodes (10): ahci_init(), hda_encode_format(), hda_init(), hda_make_verb(), hda_play_stream(), hda_r32(), hda_w16(), hda_w32() (+2 more)

### Community 176 - "ne2k.c"
Cohesion: 0.35
Nodes (8): ne2k_detect(), ne2k_inb(), ne2k_init(), ne2k_irq_handler(), ne2k_outb(), ne2k_probe(), ne2k_recv(), ne2k_send()

### Community 177 - "select.c"
Cohesion: 0.25
Nodes (6): pipe_is_readable(), pipe_is_writable(), ready_read(), ready_write(), sys_poll(), sys_select()

### Community 178 - "bluetooth.c"
Cohesion: 0.20
Nodes (4): bt_build_hci_cmd(), bt_get_device(), bt_l2cap_close(), bt_l2cap_open()

### Community 179 - "fbcon.c"
Cohesion: 0.36
Nodes (8): draw_char(), fbcon_clear(), fbcon_init(), fbcon_putchar(), fbcon_scroll(), fbcon_set_color(), fbcon_write(), kernel_panic_fb()

### Community 180 - "thermal.c"
Cohesion: 0.24
Nodes (6): thermal_add_zone(), thermal_get_fan(), thermal_get_zone(), thermal_init(), thermal_set_fan_pwm(), thermal_update_temp()

### Community 181 - "steps"
Cohesion: 0.20
Nodes (9): runs-on, steps, jobs, build-and-test, name, on, name, run (+1 more)

### Community 182 - "spring.c"
Cohesion: 0.36
Nodes (6): spring1d_init(), spring1d_set_target(), spring1d_settled(), spring1d_step(), window_anim_init(), window_anim_tick()

### Community 183 - "siginfo"
Cohesion: 0.20
Nodes (10): siginfo, si_addr, si_band, si_code, si_errno, si_pid, si_signo, si_status (+2 more)

### Community 184 - "myosinfo.h"
Cohesion: 0.22
Nodes (8): driver_get(), myos_cpuinfo_t, myos_datetime_t, myos_driver_info_t, myos_fbinfo_t, myos_pci_info_t, myos_stat_t, myos_sysinfo_t

### Community 185 - "drivers/speaker.c"
Cohesion: 0.36
Nodes (8): speaker_beep(), speaker_beep_async(), speaker_init(), speaker_on(), speaker_play_chime(), speaker_play_click(), speaker_play_note(), game_sound_die()

### Community 186 - "shell.c"
Cohesion: 0.36
Nodes (6): main(), goshell_kernel_main(), sys_gui_blit_surface(), sys_gui_create_surface(), sys_gui_get_fb_info(), sys_gui_invalidate()

### Community 188 - "stbtt__run_charstring"
Cohesion: 0.61
Nodes (7): stbtt__csctx_close_shape(), stbtt__csctx_rccurve_to(), stbtt__csctx_rline_to(), stbtt__csctx_rmove_to(), stbtt__csctx_v(), stbtt__run_charstring(), stbtt__track_vertex()

### Community 189 - "stbtt_vertex"
Cohesion: 0.46
Nodes (7): stbtt__close_shape(), stbtt_FreeShape(), stbtt_GetCodepointShape(), stbtt_GetGlyphShape(), stbtt__GetGlyphShapeT2(), stbtt__GetGlyphShapeTT(), stbtt_setvertex()

### Community 190 - "stbtt__run_charstring"
Cohesion: 0.61
Nodes (7): stbtt__csctx_close_shape(), stbtt__csctx_rccurve_to(), stbtt__csctx_rline_to(), stbtt__csctx_rmove_to(), stbtt__csctx_v(), stbtt__run_charstring(), stbtt__track_vertex()

### Community 191 - "stbtt__run_charstring"
Cohesion: 0.61
Nodes (7): stbtt__csctx_close_shape(), stbtt__csctx_rccurve_to(), stbtt__csctx_rline_to(), stbtt__csctx_rmove_to(), stbtt__csctx_v(), stbtt__run_charstring(), stbtt__track_vertex()

### Community 192 - "optical.c"
Cohesion: 0.29
Nodes (3): optical_build_atapi_read10(), optical_get_info(), optical_parse_capacity()

### Community 193 - "usb_audio.c"
Cohesion: 0.29
Nodes (3): usb_audio_attach(), usb_audio_get(), usb_audio_write_pcm()

### Community 195 - "backlight.c"
Cohesion: 0.40
Nodes (4): backlight_get(), backlight_get_percent(), backlight_set(), backlight_set_percent()

### Community 196 - "build_toolchain.sh"
Cohesion: 0.40
Nodes (4): PATH, PREFIX, build_toolchain.sh script, TARGET

### Community 198 - "stbtt_GetKerningTable"
Cohesion: 0.40
Nodes (5): stbtt_GetKerningTable(), stbtt_kerningentry, advance, glyph1, glyph2

### Community 199 - "test_boot.sh"
Cohesion: 0.83
Nodes (3): check_log(), report(), test_boot.sh script

## Knowledge Gaps
- **198 isolated node(s):** `sa_flags`, `sa_handler`, `sa_mask`, `cs`, `err_code` (+193 more)
  These have ≤1 connection - possible missing edges. (Counts symbols only; 926 node(s) total have ≤1 connection when file, concept and rationale nodes are included.)
- **22 thin communities (<3 nodes) omitted from report** — run `graphify query` to explore isolated nodes.

## Suggested Questions
_Questions this graph is uniquely positioned to answer:_

- **Why does `main()` connect `shell.c` to `libc.c`, `puts`?**
  _High betweenness centrality (0.157) - this node is a cross-community bridge._
- **Are the 277 inferred relationships involving `kprintf()` (e.g. with `ac97_init()` and `ac97_probe()`) actually correct?**
  _`kprintf()` has 277 INFERRED edges - model-reasoned connections that need verification._
- **What connects `sa_flags`, `sa_handler`, `sa_mask` to the rest of the system?**
  _198 weakly-connected nodes found - possible missing edges._
- **Should `include/types.h` be split into smaller, more focused modules?**
  _Cohesion score 0.02213464696223317 - nodes in this community are weakly interconnected._
- **Why does `puts()` connect `puts` to `sleep_ms`, `user/libc.h`, `terminal.c`, `libc.c`, `close`, `strlen`, `mphalport.c`, `shell.c`?**
  _High betweenness centrality (0.149) - this node is a cross-community bridge._
- **Are the 149 inferred relationships involving `puts()` (e.g. with `main()` and `main()`) actually correct?**
  _`puts()` has 149 INFERRED edges - model-reasoned connections that need verification._
- **Should `apps.c` be split into smaller, more focused modules?**
  _Cohesion score 0.038926174496644296 - nodes in this community are weakly interconnected._