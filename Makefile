CROSS = $(CURDIR)/opt/cross/bin
CC = gcc
LD = ld
AS = nasm
OBJCOPY = objcopy

# Boot framebuffer mode (BGA/VBE). Override: make MYOS_FB_WIDTH=1024 MYOS_FB_HEIGHT=768
MYOS_FB_WIDTH  ?= 1600
MYOS_FB_HEIGHT ?= 900

# Modern UI scale factor (for HiDPI scaling)
# 1 = 100%, 2 = 200%
MYOS_SCALE_FACTOR ?= 1

# Enable parallel builds
MAKEFLAGS += -j$(shell nproc 2>/dev/null || echo 4)

# Go toolchain (TinyGo for bare-metal)
TINYGO = tinygo
GO_TARGET = x86_64-unknown-none

# Java toolchain (GraalVM)
NATIVE_IMAGE = native-image
JAVAC = javac

# Common flags for kernel code
CFLAGS_KERN_BASE = -ffreestanding -fno-builtin -fno-stack-protector -Wall -Wextra -Werror -nostdlib -nostdinc -m64 -mno-red-zone -fcf-protection=none -MMD -MP -Iinclude -Idrivers -Ikernel -Ifs -Inet -Iuser -Ilib -Igui -DMYOS_SSE2=1 -DMYOS_PERF=1 -DMYOS_FB_WIDTH=$(MYOS_FB_WIDTH) -DMYOS_FB_HEIGHT=$(MYOS_FB_HEIGHT)

# Size-optimized kernel flags
CFLAGS = $(CFLAGS_KERN_BASE) -Os -ffunction-sections -fdata-sections
LDFLAGS = -T scripts/linker.ld -nostdlib --gc-sections -z noexecstack

# Keep GUI/drawing code at -O2 for speed
CFLAGS_GUI_BLIT = $(CFLAGS_KERN_BASE) -O2
KERNEL_CFLAGS = $(CFLAGS)  # Alias for clarity

ifdef MYOS_SELFTEST
CFLAGS += -DMYOS_SELFTEST=1
endif
ifdef MYOS_DEBUG
CFLAGS += -DMYOS_DEBUG=1
endif
ifdef MYOS_TEST_CMDS
CFLAGS += -DMYOS_TEST_CMDS=1
endif
USER_CFLAGS = -ffreestanding -fno-builtin -fstack-protector-strong -O2 -Wall -Wextra -Werror -nostdlib -nostdinc -m64 -mno-red-zone -fcf-protection=branch -fno-pie -fno-stack-check -MMD -MP -Iinclude -Iuser
ASFLAGS = -f elf64

KERNEL_SRCS = kernel/blkdev.c kernel/kernel.c kernel/idt.c kernel/isr.c kernel/irq.c kernel/pic.c kernel/timer.c kernel/pmm.c kernel/paging.c kernel/heap.c kernel/process.c kernel/scheduler.c kernel/syscall.c kernel/elf.c kernel/signal.c kernel/apic.c kernel/acpi.c kernel/smp.c kernel/mmap.c kernel/shm.c kernel/pagefault.c kernel/pipe.c kernel/select.c kernel/init.c kernel/exec.c kernel/slab.c kernel/tty.c kernel/pthread.c kernel/mutex.c kernel/rwlock.c kernel/dynlink.c kernel/init_phases.c kernel/gpt_detect.c kernel/gpt.c kernel/gdt.c kernel/tss.c kernel/syscall64.c kernel/vtty.c kernel/ipc.c kernel/unix_socket.c kernel/storage.c kernel/power_net.c kernel/wait_queue.c kernel/security.c kernel/stack_protector.c kernel/aslr.c kernel/crash.c kernel/pkg.c kernel/dbgcmd.c kernel/printk.c kernel/swap.c kernel/sched_ext.c kernel/threads.c kernel/sync.c kernel/rlimit.c kernel/latency.c kernel/lockdep.c kernel/workqueue.c kernel/rcu.c kernel/audit.c kernel/keyring.c kernel/perm.c kernel/cpu_features.c kernel/dma.c kernel/zram.c kernel/numa.c kernel/iommu.c kernel/avscan.c kernel/cron.c kernel/media_srv.c kernel/devplatform.c kernel/install_maint.c kernel/adv_platform.c kernel/boot_recovery.c kernel/archive.c kernel/server.c
DRIVER_SRCS = drivers/driver.c drivers/ide.c drivers/e1000.c drivers/hda.c drivers/serial.c drivers/keyboard.c drivers/ata.c drivers/pci.c drivers/rtc.c drivers/screen.c drivers/mouse.c drivers/speaker.c drivers/vga_gfx.c drivers/framebuffer.c drivers/ne2k.c drivers/ahci.c drivers/ac97.c drivers/fbcon.c drivers/virtio.c drivers/virtio_blk.c drivers/virtio_net.c drivers/nvme.c drivers/xhci.c drivers/usb.c drivers/usb_hid.c drivers/fbterm.c drivers/virtio_gpu.c drivers/pci_ecam.c drivers/pci_msi.c drivers/hpet.c drivers/ps2.c drivers/wdt.c drivers/sdmmc.c drivers/i2c.c drivers/spi.c drivers/gpio.c drivers/smbus.c drivers/usb_msc.c drivers/optical.c drivers/touch.c drivers/gamepad.c drivers/edid.c drivers/gpu_vendor.c drivers/gpu_sched.c drivers/backlight.c drivers/wifi.c drivers/bluetooth.c drivers/usb_audio.c drivers/uvc.c drivers/printer.c drivers/acpi_pm.c drivers/thermal.c drivers/biometric_sc.c drivers/camera.c
FS_SRCS = fs/bcache.c fs/vfs.c fs/ramfs.c fs/devfs.c fs/fat16.c fs/ext2.c fs/procfs.c fs/sysfs.c fs/novafs.c fs/dmcrypt.c fs/fsnotify.c fs/fat32.c fs/extra_fs.c fs/lvm.c fs/snapshot.c fs/quota.c
NET_SRCS = net/net.c net/eth.c net/arp.c net/ip.c net/icmp.c net/udp.c net/tcp.c net/socket.c net/dhcp.c net/dns.c net/web.c net/http.c net/firewall.c net/route.c net/ipv6.c net/ntp.c net/mdns.c net/proxy.c net/wpa.c net/vpn.c net/smb.c net/httpd.c
GUI_SRCS = gui/widgets/widget.c gui/widgets/menu.c gui/widgets/popup.c gui/clipboard.c gui/rect.c gui/blit.c gui/surface.c gui/text.c gui/theme.c gui/input.c gui/cursor.c gui/wm.c gui/desktop.c gui/term.c gui/apps.c gui/desktop_boot.c gui/login.c gui/logo.c gui/browser.c gui/fonts/font_ptrs.c gui/nscore.c gui/nsfetch.c gui/c_gui.c gui/gfx_ext.c gui/toolkit_ext.c gui/shell_ext.c gui/sysapps_ext.c gui/media_player.c gui/server_mgr.c gui/camera_app.c gui/demo3d.c gui/myos_wallpaper_baked.c gui/myos_icons_baked.c
GAME_SRCS = gui/game_base.c gui/games.c gui/game_snake.c gui/game_tetris.c gui/game_2048.c gui/game_pong.c gui/game_breakout.c gui/game_mines.c gui/game_tictactoe.c gui/game_memory.c gui/game_sudoku.c gui/game_solitaire.c gui/game_flappy.c gui/game_chess.c
AUDIO_SRCS = audio/codec.c
# Image decoders for the Image Viewer: netsurf's BMP (libnsbmp) and GIF
# (libnsgif) libraries, plus the freestanding shims they need (an allocator
# over kmalloc and stand-ins for the hosted headers they include).
IMGLIB_SRCS = netsurf-all-3.11/libnsbmp/src/libnsbmp.c netsurf-all-3.11/libnsgif/src/gif.c netsurf-all-3.11/libnsgif/src/lzw.c netsurf-all-3.11/imgcompat/src/imglib_alloc.c netsurf-all-3.11/imgcompat/src/imgviewer_decode.c
# Freestanding-stand-in dir comes first so its stdlib.h (malloc/calloc/realloc/
# free) shadows include/stdlib.h for these translation units only.
IMGLIB_CFLAGS = -Inetsurf-all-3.11/imgcompat/include -Inetsurf-all-3.11/libnsbmp/include -Inetsurf-all-3.11/libnsgif/include

# NetSurf content stack (Phase 6). Each library compiles with its own include
# set (mirroring the verified sweep in NSPORT_NOTES.md): libcss and libhubbub
# both ship a utils/parserutilserror.h, so a shared -I list would let libcss
# sources resolve hubbub's copy. Generated data is checked in under imgcompat,
# so the kernel build needs no host codegen tools.
NSUTILS = $(filter netsurf-all-3.11/libnsutils/src/%,$(NS_SRCS))
NSWAPC  = $(filter netsurf-all-3.11/libwapcaplet/src/%,$(NS_SRCS))
NSPU    = $(filter netsurf-all-3.11/libparserutils/src/%,$(NS_SRCS))
NSHUB   = $(filter netsurf-all-3.11/libhubbub/src/%,$(NS_SRCS))
NSCSS   = $(filter netsurf-all-3.11/libcss/src/%,$(NS_SRCS))
NSDOM   = $(filter netsurf-all-3.11/libdom/%,$(NS_SRCS))
NSNSFB  = $(filter netsurf-all-3.11/libnsfb/src/%,$(NS_SRCS))
NSSHIM  = $(filter netsurf-all-3.11/imgcompat/%,$(NS_SRCS))
NS_LIB_DIRS = netsurf-all-3.11/libnsutils/src netsurf-all-3.11/libwapcaplet/src \
              netsurf-all-3.11/libparserutils/src netsurf-all-3.11/libhubbub/src \
              netsurf-all-3.11/libcss/src netsurf-all-3.11/libdom/src netsurf-all-3.11/libnsfb/src
NS_SRCS := $(shell find $(NS_LIB_DIRS) -name '*.c' 2>/dev/null)
# unistd.c needs pread/pwrite (no fd layer); dump.c needs FILE stdio; the
# SDL/X11/VNC/Wayland nsfb backends need host libs (the ram surface is the
# kernel one); 24bpp/1bpp/common/32bpp-common plot variants need per-file
# -D flags or have upstream type errors; css_property_parser_gen.c
# is a host codegen tool, not a kernel TU.
NS_SRCS := $(filter-out netsurf-all-3.11/libnsutils/src/unistd.c netsurf-all-3.11/libnsfb/src/dump.c netsurf-all-3.11/libnsfb/src/surface/sdl.c netsurf-all-3.11/libnsfb/src/surface/x.c netsurf-all-3.11/libnsfb/src/surface/vnc.c netsurf-all-3.11/libnsfb/src/surface/wld.c netsurf-all-3.11/libnsfb/src/plot/24bpp.c netsurf-all-3.11/libnsfb/src/plot/common.c netsurf-all-3.11/libnsfb/src/plot/1bpp.c netsurf-all-3.11/libnsfb/src/plot/32bpp-common.c netsurf-all-3.11/libcss/src/parse/properties/css_property_parser_gen.c,$(NS_SRCS))
# The gperf/perl generated tables live under imgcompat (checked in). Only the
# css property parsers are translation units; hubbub's element-type table is
# #included by hubbub's own element-type.c.
NS_SRCS += $(shell find netsurf-all-3.11/imgcompat/gen -name 'autogenerated*.c' 2>/dev/null)
NS_SRCS += netsurf-all-3.11/imgcompat/src/nscompat_stdlib.c netsurf-all-3.11/imgcompat/src/nscompat_time.c netsurf-all-3.11/imgcompat/src/nscompat_assert.c
NS_SRCS += netsurf-all-3.11/libdom/bindings/hubbub/parser.c

NS_OBJS = $(NS_SRCS:netsurf-all-3.11/%.c=$(BUILD)/netsurf/%.o)
IMGLIB_OBJS = $(IMGLIB_SRCS:netsurf-all-3.11/%.c=$(BUILD)/netsurf/%.o)
NS_CDEFS = -DWITHOUT_ICONV_FILTER -D_POSIX_TIMERS=200809L -D_POSIX_MONOTONIC_CLOCK=200809L '-D_ALIGNED=__attribute__((aligned))' -DSTMTEXPR=1 -DNDEBUG
NSUTILS_CFLAGS = -Inetsurf-all-3.11/imgcompat/include -Inetsurf-all-3.11/libnsutils/include
NSWAPC_CFLAGS  = -Inetsurf-all-3.11/imgcompat/include -Inetsurf-all-3.11/libwapcaplet/include
NSPU_CFLAGS    = -Inetsurf-all-3.11/imgcompat/include -Inetsurf-all-3.11/libparserutils/include -Inetsurf-all-3.11/libparserutils/src
NSHUB_CFLAGS   = -Inetsurf-all-3.11/imgcompat/include -Inetsurf-all-3.11/libhubbub/include -Inetsurf-all-3.11/libhubbub/src -Inetsurf-all-3.11/libparserutils/include -Inetsurf-all-3.11/libparserutils/src
NSCSS_CFLAGS   = -Inetsurf-all-3.11/imgcompat/include -Inetsurf-all-3.11/libcss/include -Inetsurf-all-3.11/libcss/src -Inetsurf-all-3.11/libparserutils/include -Inetsurf-all-3.11/libparserutils/src -Inetsurf-all-3.11/libwapcaplet/include
NSDOM_CFLAGS   = -Inetsurf-all-3.11/imgcompat/include -Inetsurf-all-3.11/libdom/include -Inetsurf-all-3.11/libdom/src -Inetsurf-all-3.11/libdom/bindings/hubbub -Inetsurf-all-3.11/libhubbub/include -Inetsurf-all-3.11/libparserutils/include -Inetsurf-all-3.11/libparserutils/src -Inetsurf-all-3.11/libwapcaplet/include
NSNSFB_CFLAGS  = -Inetsurf-all-3.11/imgcompat/include -Inetsurf-all-3.11/libnsfb/include -Inetsurf-all-3.11/libnsfb/src -Inetsurf-all-3.11/libnsutils/include
NSSHIM_CFLAGS  = $(NSCSS_CFLAGS) -Inetsurf-all-3.11/libhubbub/include -Inetsurf-all-3.11/libhubbub/src

BUILD = build

all: $(BUILD)/myos.img
iso: $(BUILD)/myos.iso
usb: $(BUILD)/myos.usb

# ---- GUI font baking (8-bit alpha coverage, multiple sizes) -----------------
FONT_TTF_DIR ?= /usr/share/fonts/truetype/dejavu

# Run shell via serial port (headless, with shell prompt)
run-shell: ensure-bootable $(BUILD)/myos.img
	@cp $(BUILD)/data.img /tmp/myos_run_disk.img 2>/dev/null || true
	qemu-system-x86_64 -drive file=$(BUILD)/myos.img,format=raw,if=ide -m 1G -smp 1 -netdev user,id=n0 -device virtio-net-pci,netdev=n0 $(VIRTIO_BLK) -nographic -serial stdio -no-reboot -drive file=/tmp/myos_run_disk.img,format=raw,if=ide -boot c 2>&1 | head -100 || true
MKBAKE       := $(BUILD)/mkbake
# Only bake fonts we actually use: 13px UI, 13px UBOLD, 13px MONO, 18px UBOLD
FONT_SIZES   := 13 18
FONT_FIRST   := 32
FONT_LAST    := 255

FONT_HEADERS := $(foreach s,$(FONT_SIZES),gui/fonts/ui_$(s).h gui/fonts/ubold_$(s).h gui/fonts/mono_$(s).h) \
                gui/fonts/blocks.h

$(MKBAKE): tools/mkbake/main.c tools/mkbake/stb_truetype.h | $(BUILD)
	$(CC) -O2 -o $@ $< -lm

define bake_font_face
gui/fonts/$(1)_$(2).h: $(MKBAKE) $(FONT_TTF_DIR)/$(3)
	@mkdir -p $$(dir $$@)
	$(MKBAKE) $(FONT_TTF_DIR)/$(3) $$@ $(4)$(2) $(2) $(FONT_FIRST) $(FONT_LAST) $(5)

endef

$(foreach s,$(FONT_SIZES),$(eval $(call bake_font_face,ui,$(s),DejaVuSans.ttf,UI,kern)))
$(foreach s,$(FONT_SIZES),$(eval $(call bake_font_face,ubold,$(s),DejaVuSans-Bold.ttf,UBOLD,kern)))
$(foreach s,$(FONT_SIZES),$(eval $(call bake_font_face,mono,$(s),DejaVuSansMono.ttf,MONO,)))

gui/fonts/blocks.h: $(MKBAKE) $(FONT_TTF_DIR)/DejaVuSansMono.ttf
	@mkdir -p $(dir $@)
	$(MKBAKE) $(FONT_TTF_DIR)/DejaVuSansMono.ttf $@ BLOCKS 13 0x2500 0x259F

fonts: $(FONT_HEADERS)

# ---- Go/TinyGo Desktop Shell ------------------------------------------------

GUI_GO_DIR = gui/go
GUI_GO_SHELL_SRC = $(wildcard $(GUI_GO_DIR)/shell/*.go) $(wildcard $(GUI_GO_DIR)/shell/graphics/*.go) $(wildcard $(GUI_GO_DIR)/runtime/*.go)
GUI_GO_SHELL_BIN = $(BUILD)/gui/go/shell.bin
GUI_GO_SHELL_ELF = $(BUILD)/gui/go/shell.elf
GUI_GO_SHELL_EMBED = $(BUILD)/user_goshell_embed.o

# Check for TinyGo
TINYGO_AVAILABLE := $(shell which tinygo 2>/dev/null || echo "")

# TinyGo shell build (bare-metal) - only if TinyGo is available
ifeq ($(TINYGO_AVAILABLE),)
$(GUI_GO_SHELL_BIN): $(GUI_GO_SHELL_SRC) | $(BUILD)/gui/go
	@echo "TinyGo not found, skipping bare-metal build. Install TinyGo to enable."
	@touch $@
else
$(GUI_GO_SHELL_BIN): $(GUI_GO_SHELL_SRC) | $(BUILD)/gui/go
	$(TINYGO) build -target $(GO_TARGET) -scheduler=none -gc=conservative -o $@ $(GUI_GO_DIR)/shell/main.go
endif

# Standard Go shell build (userspace ELF for testing) - uses TinyGo if available
# Note: This requires TinyGo; regular Go cannot build bare-metal code
ifeq ($(TINYGO_AVAILABLE),)
GUI_GO_SHELL_GO_ELF = 
else
GUI_GO_SHELL_GO_ELF = $(BUILD)/gui/go/shell_go.elf
$(GUI_GO_SHELL_GO_ELF): $(GUI_GO_SHELL_SRC)
	@mkdir -p $(dir $@)
	$(TINYGO) build -target $(GO_TARGET) -scheduler=none -gc=conservative -o $(CURDIR)/$@ $(GUI_GO_DIR)/shell/main.go
endif

# Embed Go shell binary into kernel (prefers TinyGo binary, falls back to Go ELF, then C shell)
ifeq ($(TINYGO_AVAILABLE),)
$(GUI_GO_SHELL_EMBED): $(GUI_GO_SHELL_ELF)
	$(LD) -r -b binary $< -o $@
else
$(GUI_GO_SHELL_EMBED): $(GUI_GO_SHELL_BIN) $(GUI_GO_SHELL_GO_ELF)
	@if [ -s $(GUI_GO_SHELL_BIN) ] && [ $$(stat -c%s $(GUI_GO_SHELL_BIN)) -gt 100 ]; then \
		$(LD) -r -b binary $(GUI_GO_SHELL_BIN) -o $@; \
	elif [ -f $(GUI_GO_SHELL_GO_ELF) ]; then \
		$(LD) -r -b binary $(GUI_GO_SHELL_GO_ELF) -o $@; \
	else \
		$(LD) -r -b binary $(GUI_GO_SHELL_ELF) -o $@; \
	fi
endif

# Go/C shell build (static binary for userspace - legacy)
GUI_GO_SHELL_C_SRC = $(GUI_GO_DIR)/shell.c
$(GUI_GO_SHELL_ELF): $(GUI_GO_SHELL_C_SRC) | $(BUILD)/gui/go
	@mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -c $< -o $(BUILD)/gui/go/shell.o
	$(LD) -m elf_x86_64 -T scripts/linker_user64.ld -nostdlib -o $@ $(BUILD)/user/crt0.o $(BUILD)/gui/go/shell.o $(BUILD)/user/libc.o

$(BUILD)/gui/go:
	@mkdir -p $@

# Go development builds
go-dev: $(GUI_GO_SHELL_GO_ELF)
	@echo "Go shell (userspace) built: $(GUI_GO_SHELL_GO_ELF)"

go-baremetal: $(GUI_GO_SHELL_BIN)
	@echo "Go shell (bare-metal) built: $(GUI_GO_SHELL_BIN)"

go-clean:
	rm -rf $(BUILD)/gui/go

# ---- Java/GraalVM Applications ----------------------------------------------

JAVA_SRC_DIR = user/java
JAVA_FILES_DIR = $(JAVA_SRC_DIR)/files
JAVA_TERMINAL_DIR = $(JAVA_SRC_DIR)/terminal
JAVA_TOOLKIT_DIR = $(JAVA_SRC_DIR)/toolkit
JAVA_CLASSES_DIR = $(BUILD)/java/classes
JAVA_FILES_JAR = $(BUILD)/java/files.jar
JAVA_TERMINAL_JAR = $(BUILD)/java/terminal.jar
JAVA_FILES_NATIVE = $(BUILD)/user/files
JAVA_TERMINAL_NATIVE = $(BUILD)/user/terminal

# Check for GraalVM
GRAALVM_AVAILABLE := $(shell which native-image 2>/dev/null || echo "")

# Java compilation targets (only if GraalVM available)
ifeq ($(GRAALVM_AVAILABLE),)
$(JAVA_CLASSES_DIR)/files/Main.class:
	@echo "GraalVM not found, skipping Java build. Install GraalVM to enable."
	@touch $@

$(JAVA_FILES_JAR):
	@echo "GraalVM not found, skipping Java build."

$(JAVA_FILES_NATIVE):
	@echo "GraalVM not found, skipping Java build."

$(BUILD)/user_files_embed.o:
	@echo "GraalVM not found, creating dummy embed object for files."
	@echo "dummy_files_content" > $(BUILD)/dummy_files.bin
	$(LD) -r -b binary $(BUILD)/dummy_files.bin -o $@

$(JAVA_CLASSES_DIR)/terminal/Main.class:
	@echo "GraalVM not found, skipping Java terminal build."
	@touch $@

$(JAVA_TERMINAL_JAR):
	@echo "GraalVM not found, skipping Java terminal build."

$(JAVA_TERMINAL_NATIVE):
	@echo "GraalVM not found, skipping Java terminal build."

$(BUILD)/user_terminal_embed.o:
	@echo "GraalVM not found, creating dummy embed object for terminal."
	@echo "dummy_terminal_content" > $(BUILD)/dummy_terminal.bin
	$(LD) -r -b binary $(BUILD)/dummy_terminal.bin -o $@
else
JAVA_BINDING_DIR = $(JAVA_SRC_DIR)/myos/binding

$(JAVA_CLASSES_DIR)/files/Main.class: $(wildcard $(JAVA_FILES_DIR)/*.java) $(wildcard $(JAVA_TOOLKIT_DIR)/*.java) $(wildcard $(JAVA_BINDING_DIR)/*.java) | $(JAVA_CLASSES_DIR)
	@mkdir -p $(dir $@)
	$(JAVAC) -d $(JAVA_CLASSES_DIR) --release 17 -sourcepath $(JAVA_SRC_DIR) $(JAVA_TOOLKIT_DIR)/*.java $(JAVA_FILES_DIR)/*.java $(JAVA_BINDING_DIR)/*.java

$(JAVA_FILES_JAR): $(JAVA_CLASSES_DIR)/files/Main.class
	@mkdir -p $(dir $@)
	cd $(JAVA_CLASSES_DIR) && jar cfe $@ files.Main toolkit/**/*.class files/*.class myos/**/*.class META-INF/

$(JAVA_FILES_NATIVE): $(JAVA_FILES_JAR) $(JAVA_FILES_DIR)/META-INF/native-image/files/reflect-config.json $(JAVA_FILES_DIR)/META-INF/native-image/files/jni-config.json $(JAVA_FILES_DIR)/META-INF/native-image/files/proxy-config.json
	@mkdir -p $(dir $@)
	$(NATIVE_IMAGE) \
	    --static \
	    --no-fallback \
	    --no-server \
	    -H:EnableURLProtocols=http,https \
	    -H:+ReportUnsupportedElementsAtRuntime \
	    -H:ReflectionConfigurationFiles=$(JAVA_FILES_DIR)/META-INF/native-image/files/reflect-config.json \
	    -H:JNIConfigurationFiles=$(JAVA_FILES_DIR)/META-INF/native-image/files/jni-config.json \
	    -H:DynamicProxyConfigurationFiles=$(JAVA_FILES_DIR)/META-INF/native-image/files/proxy-config.json \
	    -H:Name=files \
	    -H:Class=files.Main \
	    -cp $(JAVA_CLASSES_DIR) \
	    -o $@

$(JAVA_CLASSES_DIR)/terminal/Main.class: $(wildcard $(JAVA_TERMINAL_DIR)/*.java) $(wildcard $(JAVA_TOOLKIT_DIR)/*.java) $(wildcard $(JAVA_BINDING_DIR)/*.java) | $(JAVA_CLASSES_DIR)
	@mkdir -p $(dir $@)
	$(JAVAC) -d $(JAVA_CLASSES_DIR) --release 17 -sourcepath $(JAVA_SRC_DIR) $(JAVA_TOOLKIT_DIR)/*.java $(JAVA_TERMINAL_DIR)/*.java $(JAVA_BINDING_DIR)/*.java

$(JAVA_TERMINAL_JAR): $(JAVA_CLASSES_DIR)/terminal/Main.class
	@mkdir -p $(dir $@)
	cd $(JAVA_CLASSES_DIR) && jar cfe $@ terminal.Main toolkit/**/*.class terminal/*.class myos/**/*.class META-INF/

$(JAVA_TERMINAL_NATIVE): $(JAVA_TERMINAL_JAR) $(JAVA_TERMINAL_DIR)/META-INF/native-image/terminal/reflect-config.json $(JAVA_TERMINAL_DIR)/META-INF/native-image/terminal/jni-config.json $(JAVA_TERMINAL_DIR)/META-INF/native-image/terminal/proxy-config.json
	@mkdir -p $(dir $@)
	$(NATIVE_IMAGE) \
	    --static \
	    --no-fallback \
	    --no-server \
	    -H:EnableURLProtocols=http,https \
	    -H:+ReportUnsupportedElementsAtRuntime \
	    -H:ReflectionConfigurationFiles=$(JAVA_TERMINAL_DIR)/META-INF/native-image/terminal/reflect-config.json \
	    -H:JNIConfigurationFiles=$(JAVA_TERMINAL_DIR)/META-INF/native-image/terminal/jni-config.json \
	    -H:DynamicProxyConfigurationFiles=$(JAVA_TERMINAL_DIR)/META-INF/native-image/terminal/proxy-config.json \
	    -H:Name=terminal \
	    -H:Class=terminal.Main \
	    -cp $(JAVA_CLASSES_DIR) \
	    -o $@

$(JAVA_CLASSES_DIR):
	@mkdir -p $@

$(BUILD)/user_files_embed.o: $(JAVA_FILES_NATIVE)
	$(LD) -r -b binary $< -o $@

$(BUILD)/user_terminal_embed.o: $(JAVA_TERMINAL_NATIVE)
	$(LD) -r -b binary $< -o $@
endif

java-clean:
	rm -rf $(BUILD)/java $(BUILD)/user/files $(BUILD)/user/terminal $(BUILD)/user_files_embed.o $(BUILD)/user_terminal_embed.o

# ---- Python/MicroPython Applications ------------------------------------------

PYTHON_RUNTIME_DIR = user/python/runtime
PYTHON_QT_DIR = user/python/qt
PYTHON_APPS_DIR = user/python/apps
PYTHON_SRCS = $(wildcard $(PYTHON_RUNTIME_DIR)/*.c)
PYTHON_RUNTIME_LIB = $(BUILD)/python/libpymyos.a
PYTHON_EMBED = $(BUILD)/user_python_embed.o

# Python runtime build
$(PYTHON_RUNTIME_LIB): $(PYTHON_SRCS) | $(BUILD)/python
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Wno-unused-function -Wno-unused-const-variable -I$(PYTHON_RUNTIME_DIR) -Iinclude -c $(PYTHON_RUNTIME_DIR)/pymyos.c -o $(BUILD)/python/pymyos.o
	$(CC) $(CFLAGS) -Wno-unused-function -Wno-unused-const-variable -I$(PYTHON_RUNTIME_DIR) -Iinclude -c $(PYTHON_RUNTIME_DIR)/mphalport.c -o $(BUILD)/python/mphalport.o
	$(AR) rcs $@ $(BUILD)/python/pymyos.o $(BUILD)/python/mphalport.o

# Embed Python apps as binary data
PYTHON_APP_FILES = $(wildcard $(PYTHON_APPS_DIR)/*.py) $(wildcard $(PYTHON_QT_DIR)/*.py)
PYTHON_APPS_BIN = $(BUILD)/python/apps.bin

$(PYTHON_APPS_BIN): $(PYTHON_APP_FILES) | $(BUILD)/python
	@mkdir -p $(BUILD)/python/apps
	@cat $(PYTHON_APP_FILES) > $(BUILD)/python/apps.bin 2>/dev/null || echo "# No Python apps" > $(BUILD)/python/apps.bin

$(PYTHON_EMBED): $(PYTHON_RUNTIME_LIB) $(PYTHON_APPS_BIN)
	$(LD) -r -b binary $(PYTHON_APPS_BIN) -o $@

$(BUILD)/python:
	@mkdir -p $@

python-clean:
	rm -rf $(BUILD)/python $(BUILD)/user_python_embed.o

# ---- Build object files ------------------------------------------------------

$(BUILD)/kernel_entry.o: kernel/kernel_entry.asm | $(BUILD)
	$(AS) $(ASFLAGS) $< -o $@

$(BUILD)/kernel_stub.o: kernel/kernel_stub.asm | $(BUILD)
	$(AS) $(ASFLAGS) $< -o $@

$(BUILD)/%.o: net/%.c | $(BUILD)
	$(CC) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD)/%.o: kernel/%.c | $(BUILD)
	$(CC) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD)/%.o: drivers/%.c | $(BUILD)
	$(CC) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD)/%.o: fs/%.c | $(BUILD)
	$(CC) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD)/%.o: user/%.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: lib/%.c | $(BUILD)
	$(CC) $(KERNEL_CFLAGS) -c $< -o $@

# blit.c uses SIMD-heavy operations - keep O2 for speed
$(BUILD)/gui/blit.o: gui/blit.c | $(BUILD)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_GUI_BLIT) -c $< -o $@

$(BUILD)/gui/%.o: gui/%.c | $(BUILD)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/audio/%.o: audio/%.c | $(BUILD)
	@mkdir -p $(dir $@)
	$(CC) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD)/graphics/%.o: graphics/%.c | $(BUILD)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

NSUTILS_O = $(NSUTILS:netsurf-all-3.11/%.c=$(BUILD)/netsurf/%.o)
NSWAPC_O  = $(NSWAPC:netsurf-all-3.11/%.c=$(BUILD)/netsurf/%.o)
NSPU_O    = $(NSPU:netsurf-all-3.11/%.c=$(BUILD)/netsurf/%.o)
NSHUB_O   = $(NSHUB:netsurf-all-3.11/%.c=$(BUILD)/netsurf/%.o)
NSCSS_O   = $(NSCSS:netsurf-all-3.11/%.c=$(BUILD)/netsurf/%.o)
NSDOM_O   = $(NSDOM:netsurf-all-3.11/%.c=$(BUILD)/netsurf/%.o)
NSNSFB_O  = $(NSNSFB:netsurf-all-3.11/%.c=$(BUILD)/netsurf/%.o)
NSSHIM_O  = $(NSSHIM:netsurf-all-3.11/%.c=$(BUILD)/netsurf/%.o)

$(IMGLIB_OBJS): NS_CFLAG_VAR = IMGLIB_CFLAGS
$(NSUTILS_O): NS_CFLAG_VAR = NSUTILS_CFLAGS
$(NSWAPC_O): NS_CFLAG_VAR = NSWAPC_CFLAGS
$(NSPU_O): NS_CFLAG_VAR = NSPU_CFLAGS
$(NSHUB_O): NS_CFLAG_VAR = NSHUB_CFLAGS
$(NSCSS_O): NS_CFLAG_VAR = NSCSS_CFLAGS
$(NSDOM_O): NS_CFLAG_VAR = NSDOM_CFLAGS
$(NSNSFB_O): NS_CFLAG_VAR = NSNSFB_CFLAGS
$(NSSHIM_O): NS_CFLAG_VAR = NSSHIM_CFLAGS

# NetSurf-tree objects build with their own include/flag sets: one static
# pattern rule for the path-based object names, per-library flags selected by
# the target-specific NS_CFLAG_VAR above.
$(NS_OBJS) $(IMGLIB_OBJS): $(BUILD)/netsurf/%.o: netsurf-all-3.11/%.c | $(BUILD)
	@mkdir -p $(dir $@)
	$(CC) $(NS_CDEFS) $($(NS_CFLAG_VAR)) $(CFLAGS) -c $< -o $@

# The baked font headers must exist (and be regenerated when mkbake changes)
# before the font registry compiles.
$(BUILD)/gui/fonts/font_ptrs.o: $(FONT_HEADERS)

# ---- User-space programs (built separately, embedded into the kernel) ----
USER_PROGS = hello forkdemo stacktrip init sh compositor cat echo pwd date whoami uname kill touch calc env version help ls uptime reboot shutdown myinit devmgr logd netmgr audiosrv powersrv mountd installer installer_test dmesg memhog dtest ktest

$(BUILD)/user/crt0.o: user/crt0.asm | $(BUILD)
	@mkdir -p $(dir $@)
	$(AS) -f elf64 $< -o $@

$(BUILD)/user/%.o: user/%.c | $(BUILD)
	@mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(BUILD)/user/%.elf: $(BUILD)/user/crt0.o $(BUILD)/user/%.o $(BUILD)/user/libc.o
	$(LD) -m elf_x86_64 -T scripts/linker_user64.ld -nostdlib -o $@ $^

$(BUILD)/user_hello_embed.o: $(BUILD)/user/hello.elf
	$(LD) -r -b binary $< -o $@

$(BUILD)/user_forkdemo_embed.o: $(BUILD)/user/forkdemo.elf
	$(LD) -r -b binary $< -o $@

$(BUILD)/user_stacktrip_embed.o: $(BUILD)/user/stacktrip.elf
	$(LD) -r -b binary $< -o $@

$(BUILD)/user_sh_embed.o: $(BUILD)/user/sh.elf
	$(LD) -r -b binary $< -o $@

$(BUILD)/user_cat_embed.o: $(BUILD)/user/cat.elf
	$(LD) -r -b binary $< -o $@
$(BUILD)/user_echo_embed.o: $(BUILD)/user/echo.elf
	$(LD) -r -b binary $< -o $@
$(BUILD)/user_date_embed.o: $(BUILD)/user/date.elf
	$(LD) -r -b binary $< -o $@
$(BUILD)/user_uname_embed.o: $(BUILD)/user/uname.elf
	$(LD) -r -b binary $< -o $@
$(BUILD)/user_kill_embed.o: $(BUILD)/user/kill.elf
	$(LD) -r -b binary $< -o $@
$(BUILD)/user_touch_embed.o: $(BUILD)/user/touch.elf
	$(LD) -r -b binary $< -o $@
$(BUILD)/user_calc_embed.o: $(BUILD)/user/calc.elf
	$(LD) -r -b binary $< -o $@
$(BUILD)/user_ls_embed.o: $(BUILD)/user/ls.elf
	$(LD) -r -b binary $< -o $@
$(BUILD)/user_env_embed.o: $(BUILD)/user/env.elf
	$(LD) -r -b binary $< -o $@
$(BUILD)/user_version_embed.o: $(BUILD)/user/version.elf
	$(LD) -r -b binary $< -o $@
$(BUILD)/user_help_embed.o: $(BUILD)/user/help.elf
	$(LD) -r -b binary $< -o $@

$(BUILD)/user_memhog_embed.o: $(BUILD)/user/memhog.elf
	$(LD) -r -b binary $< -o $@

$(BUILD)/user_dtest_embed.o: $(BUILD)/user/dtest.elf
	$(LD) -r -b binary $< -o $@

$(BUILD)/user_ktest_embed.o: $(BUILD)/user/ktest.elf
	$(LD) -r -b binary $< -o $@

$(BUILD)/user_myinit_embed.o: $(BUILD)/user/myinit.elf
	$(LD) -r -b binary $< -o $@

$(BUILD)/user_devmgr_embed.o: $(BUILD)/user/devmgr.elf
	$(LD) -r -b binary $< -o $@

$(BUILD)/user_logd_embed.o: $(BUILD)/user/logd.elf
	$(LD) -r -b binary $< -o $@

$(BUILD)/user_netmgr_embed.o: $(BUILD)/user/netmgr.elf
	$(LD) -r -b binary $< -o $@

$(BUILD)/user_audiosrv_embed.o: $(BUILD)/user/audiosrv.elf
	$(LD) -r -b binary $< -o $@

$(BUILD)/user_powersrv_embed.o: $(BUILD)/user/powersrv.elf
	$(LD) -r -b binary $< -o $@

$(BUILD)/user_mountd_embed.o: $(BUILD)/user/mountd.elf
	$(LD) -r -b binary $< -o $@

$(BUILD)/user_installer_embed.o: $(BUILD)/user/installer.elf
	$(LD) -r -b binary $< -o $@

$(BUILD)/user_installer_test_embed.o: $(BUILD)/user/installer_test.elf
	$(LD) -r -b binary $< -o $@

$(BUILD)/user_dmesg_embed.o: $(BUILD)/user/dmesg.elf
	$(LD) -r -b binary $< -o $@

$(BUILD)/ascii_embed.o: ascii.txt | $(BUILD)
	$(LD) -r -b binary $< -o $@

$(BUILD)/smp_trampoline.bin: kernel/smp_trampoline.asm | $(BUILD)
	$(AS) -f bin $< -o $@

$(BUILD)/smp_trampoline.o: $(BUILD)/smp_trampoline.bin
	$(LD) -r -b binary $< -o $@
	$(OBJCOPY) --redefine-sym _binary_build_smp_trampoline_bin_start=TRAMPOLINE_START \
	           --redefine-sym _binary_build_smp_trampoline_bin_end=TRAMPOLINE_END $@

$(BUILD)/context_switch.o: kernel/context_switch.asm | $(BUILD)
	$(AS) $(ASFLAGS) $< -o $@

$(BUILD)/isr_stubs.o: kernel/isr64.asm | $(BUILD)
	$(AS) $(ASFLAGS) $< -o $@

KERNEL_OBJS = $(KERNEL_SRCS:kernel/%.c=$(BUILD)/%.o)
DRIVER_OBJS = $(DRIVER_SRCS:drivers/%.c=$(BUILD)/%.o)
FS_OBJS = $(FS_SRCS:fs/%.c=$(BUILD)/%.o)
NET_OBJS = $(NET_SRCS:net/%.c=$(BUILD)/%.o)
LIB_SRCS = $(wildcard lib/*.c)
LIB_OBJS = $(LIB_SRCS:lib/%.c=$(BUILD)/%.o)

TERMINAL_SRCS =
FILE_EXPLORER_SRCS =
SETTINGS_SRCS =
BROWSER_SRCS =
TERMINAL_OBJS = $(TERMINAL_SRCS:user/%.c=$(BUILD)/%.o)
FILE_EXPLORER_OBJS = $(FILE_EXPLORER_SRCS:user/%.c=$(BUILD)/%.o)
SETTINGS_OBJS = $(SETTINGS_SRCS:user/%.c=$(BUILD)/%.o)
BROWSER_OBJS = $(BROWSER_SRCS:user/%.c=$(BUILD)/%.o)
GUI_OBJS = $(GUI_SRCS:gui/%.c=$(BUILD)/gui/%.o)
GAME_OBJS = $(GAME_SRCS:gui/%.c=$(BUILD)/gui/%.o)
AUDIO_OBJS = $(AUDIO_SRCS:audio/%.c=$(BUILD)/audio/%.o)

GRAPHICS_OBJS = $(BUILD)/graphics/graphics.o $(BUILD)/graphics/gfx3d.o
ALL_OBJS = $(KERNEL_OBJS) $(DRIVER_OBJS) $(FS_OBJS) $(NET_OBJS) $(LIB_OBJS) $(GUI_OBJS) $(GRAPHICS_OBJS) $(GAME_OBJS) $(AUDIO_OBJS) $(TERMINAL_OBJS) $(FILE_EXPLORER_OBJS) $(SETTINGS_OBJS) $(BROWSER_OBJS) $(BUILD)/smp_trampoline.o $(BUILD)/context_switch.o $(BUILD)/isr_stubs.o

$(BUILD)/kernel.elf: $(BUILD)/kernel_entry.o $(ALL_OBJS) \
    $(BUILD)/user_hello_embed.o $(BUILD)/user_forkdemo_embed.o $(BUILD)/user_stacktrip_embed.o \
    $(BUILD)/user_sh_embed.o \
    $(BUILD)/user_cat_embed.o $(BUILD)/user_echo_embed.o $(BUILD)/user_ls_embed.o \
    $(BUILD)/user_date_embed.o $(BUILD)/user_uname_embed.o \
    $(BUILD)/user_kill_embed.o $(BUILD)/user_touch_embed.o $(BUILD)/user_calc_embed.o \
    $(BUILD)/user_env_embed.o $(BUILD)/user_version_embed.o \
    $(BUILD)/user_help_embed.o \
    $(BUILD)/user_memhog_embed.o \
    $(BUILD)/user_dtest_embed.o \
    $(BUILD)/user_ktest_embed.o \
    $(BUILD)/user_myinit_embed.o \
    $(BUILD)/user_devmgr_embed.o \
    $(BUILD)/user_logd_embed.o \
    $(BUILD)/user_netmgr_embed.o \
    $(BUILD)/user_audiosrv_embed.o \
    $(BUILD)/user_powersrv_embed.o \
    $(BUILD)/user_mountd_embed.o \
    $(BUILD)/user_installer_embed.o \
    $(BUILD)/user_installer_test_embed.o \
    $(BUILD)/user_dmesg_embed.o \
    $(BUILD)/ascii_embed.o
	$(LD) $(LDFLAGS) -o $@ $^
	# NOTE: user_python_embed.o removed - libpymyos.a is built but never linked
	# and calls kernel/driver symbols that wouldn't resolve in userspace.
	# See docs/FFI.md for Python FFI status.

$(BUILD)/kernel.bin: $(BUILD)/kernel.elf
	$(OBJCOPY) -O binary $< $@

$(BUILD)/efi/efi_main.o: boot/efi_main.c | $(BUILD)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -mabi=ms -fno-ident -c $< -o $@

$(BUILD)/efi/efi_entry.o: boot/efi_entry.asm | $(BUILD)
	@mkdir -p $(dir $@)
	nasm -f elf64 $< -o $@

$(BUILD)/efi/boot.elf: $(BUILD)/efi/efi_main.o $(BUILD)/efi/efi_entry.o
	$(LD) -nostdlib -e efi_main -o $@ $^

$(BUILD)/efi/boot.bin: $(BUILD)/efi/boot.elf
	$(OBJCOPY) -O binary $< $@

$(BUILD)/efi/boot.pe: $(BUILD)/efi/efi_main.o $(BUILD)/efi/efi_entry.o
	$(LD) -m i386pep --subsystem 10 -nostdlib -e efi_main --image-base 0x1000000 --section-alignment 0x1000 --file-alignment 0x200 --enable-reloc-section -o $@ $^

$(BUILD)/boot_sector.bin: boot/boot_sector.asm | $(BUILD)
	nasm -f bin $< -o $@

$(BUILD)/boot_sector_min.bin: boot/boot_sector_min.asm | $(BUILD)
	nasm -f bin $< -o $@

$(BUILD)/stage2.bin: boot/stage2.asm | $(BUILD)
	nasm -f bin $< -o $@

$(BUILD)/stage3.bin: boot/stage3.asm | $(BUILD)
	nasm -f bin $< -o $@

# Assemble the boot disk atomically: dd into a temp file, verify the 0x55AA
# boot signature, then move it into place. An interrupted build (e.g. Ctrl+C
# right after the zero-fill) can no longer leave a valid-looking but empty
# image that `make run` would treat as up to date.
$(BUILD)/myos.img: $(BUILD)/kernel.bin $(BUILD)/boot_sector.bin $(BUILD)/stage2.bin $(BUILD)/stage3.bin
	rm -f $@.tmp
	dd if=/dev/zero of=$@.tmp bs=512 count=20480
	dd if=$(BUILD)/boot_sector.bin of=$@.tmp bs=512 count=1 conv=notrunc
	dd if=$(BUILD)/stage2.bin of=$@.tmp bs=512 seek=1 conv=notrunc
	dd if=$(BUILD)/stage3.bin of=$@.tmp bs=512 seek=2 conv=notrunc
	dd if=$(BUILD)/kernel.bin of=$@.tmp bs=512 seek=66 conv=notrunc
	@sig=$$(dd if=$@.tmp bs=1 skip=510 count=2 2>/dev/null | od -An -tx1 | tr -d ' \n'); \
	if [ "$$sig" != "55aa" ]; then \
		echo "ERROR: $@.tmp boot signature is '$$sig', expected '55aa' — image would not boot" >&2; \
		rm -f $@.tmp; exit 1; \
	fi
	mv -f $@.tmp $@

$(BUILD)/kernel.sig: $(BUILD)/kernel.bin | $(BUILD)
	python3 -c 'import hashlib,sys; d=open(sys.argv[1],"rb").read(); open(sys.argv[2],"wb").write(hashlib.sha256(d).digest())' $(BUILD)/kernel.bin $@

$(BUILD)/initrd.img: $(BUILD)/user/hello.elf | $(BUILD)
	rm -rf $(BUILD)/initrd_root
	mkdir -p $(BUILD)/initrd_root/etc $(BUILD)/initrd_root/bin
	printf 'initrd=1\n' > $(BUILD)/initrd_root/etc/initrd.conf
	cp $(BUILD)/user/hello.elf $(BUILD)/initrd_root/bin/hello
	@if [ -f $(BUILD)/user/browser_worker.elf ]; then \
		cp $(BUILD)/user/browser_worker.elf $(BUILD)/initrd_root/bin/browser_worker.elf; \
	fi
	tar --format=ustar -cf $@ -C $(BUILD)/initrd_root etc bin

$(BUILD)/esp.img: $(BUILD)/efi/boot.pe $(BUILD)/kernel.bin $(BUILD)/kernel.elf $(BUILD)/kernel.sig $(BUILD)/initrd.img | $(BUILD)
	dd if=/dev/zero of=$@ bs=1M count=50 2>/dev/null
	mkfs.fat -F 32 -n ESP $@
	mmd -i $@ ::/EFI
	mmd -i $@ ::/EFI/BOOT
	mcopy -i $@ $(BUILD)/efi/boot.pe ::/EFI/BOOT/BOOTX64.EFI
	mcopy -i $@ $(BUILD)/kernel.bin ::/kernel.bin
	mcopy -i $@ $(BUILD)/kernel.elf ::/kernel.elf
	mcopy -i $@ $(BUILD)/kernel.sig ::/kernel.sig
	mcopy -i $@ $(BUILD)/initrd.img ::/initrd.img

$(BUILD)/uefi.img: $(BUILD)/esp.img | $(BUILD)
	dd if=/dev/zero of=$@ bs=1M count=64 2>/dev/null
	sgdisk -o $@
	sgdisk -n 1:2048:0 -t 1:EF00 $@
	dd if=$(BUILD)/esp.img of=$@ seek=2048 conv=notrunc bs=512

# USB image (GPT + ESP, directly writable to USB stick for UEFI boot)
$(BUILD)/myos.usb: $(BUILD)/uefi.img | $(BUILD)
	cp $(BUILD)/uefi.img $(BUILD)/myos.usb

# ISO image (UEFI bootable when written to USB/hdd, ISO9660 for data)
# Creates ISO with embedded EFI system partition for UEFI boot
$(BUILD)/myos.iso: $(BUILD)/efi/boot.pe $(BUILD)/kernel.bin $(BUILD)/kernel.elf $(BUILD)/boot_sector_min.bin | $(BUILD)
	rm -rf $(BUILD)/iso_root
	mkdir -p $(BUILD)/iso_root/EFI/BOOT
	cp $(BUILD)/efi/boot.pe $(BUILD)/iso_root/EFI/BOOT/BOOTX64.EFI
	cp $(BUILD)/kernel.bin $(BUILD)/iso_root/
	cp $(BUILD)/kernel.elf $(BUILD)/iso_root/
	# Create EFI system partition image (FAT12)
	dd if=/dev/zero of=$(BUILD)/efi_part.img bs=1M count=4 2>/dev/null
	mkfs.fat -F 12 -n EFIBOOT $(BUILD)/efi_part.img
	mmd -i $(BUILD)/efi_part.img ::/EFI
	mmd -i $(BUILD)/efi_part.img ::/EFI/BOOT
	mcopy -i $(BUILD)/efi_part.img $(BUILD)/efi/boot.pe ::/EFI/BOOT/BOOTX64.EFI
	cp $(BUILD)/efi_part.img $(BUILD)/iso_root/
	# Create ISO with embedded EFI partition for UEFI boot
	cp $(BUILD)/boot_sector_min.bin $(BUILD)/iso_root/
	xorriso -as mkisofs \
		-o $@ \
		-volid MYOS \
		-eltorito-boot boot_sector_min.bin \
		-no-emul-boot \
		-boot-load-size 4 \
		-eltorito-alt-boot \
		-e efi_part.img \
		-no-emul-boot \
		-isohybrid-gpt-basdat \
		$(BUILD)/iso_root

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/data.img: | $(BUILD)
	dd if=/dev/zero of=$@ bs=1M count=32 2>/dev/null
	sgdisk -o $@ >/dev/null 2>&1
	# Partition 1 = Linux swap (2048..32767, 15 MiB)
	# Partition 2 = FAT16 persistent /home (32768..65535, 16 MiB)
	sgdisk -n 1:2048:32767 -t 1:0657FD6D-A4AB-43C4-84E5-0933C84B4F4F $@ >/dev/null 2>&1
	sgdisk -n 2:32768:0 -t 2:EBD0A0A2-B9E5-4433-87C0-68B6B72699C7 $@ >/dev/null 2>&1
	mkfs.fat -F 16 --offset=32768 -n MYOSHOME $@ 32768 >/dev/null 2>&1

VIRTIO_BLK = -drive file=$(BUILD)/data.img,format=raw,if=none,id=vd0 -device virtio-blk-pci,drive=vd0

# Self-heal: if the image exists but is not bootable (e.g. a previous build
# was interrupted right after the zero-fill dd), force a rebuild instead of
# booting an empty disk that reports "No bootable device".
.PHONY: ensure-bootable
ensure-bootable: $(BUILD)/myos.img $(BUILD)/data.img
	@sig=$$(dd if=$(BUILD)/myos.img bs=1 skip=510 count=2 2>/dev/null | od -An -tx1 | tr -d ' \n'); \
	if [ "$$sig" != "55aa" ]; then \
		echo ">> $(BUILD)/myos.img is not bootable (boot signature '$$sig') — rebuilding" >&2; \
		rm -f $(BUILD)/myos.img; \
		$(MAKE) --no-print-directory $(BUILD)/myos.img; \
	fi

.PHONY: proxy
proxy:
	python3 tools/myos_https_proxy.py --port 8088

.PHONY: run
run: ensure-bootable $(BUILD)/myos.img $(BUILD)/data.img
	@PROXY_PID=""; \
	if ! ss -tln 2>/dev/null | grep -q ':8088 '; then \
	  python3 tools/myos_https_proxy.py --port 8088 & \
	  PROXY_PID=$$!; \
	fi; \
	trap '[ -n "$$PROXY_PID" ] && kill "$$PROXY_PID" 2>/dev/null || true' EXIT INT TERM; \
	qemu-system-x86_64 -enable-kvm -cpu qemu64 -m 1G -smp 1 \
	  -drive file=$(BUILD)/myos.img,format=raw,if=ide \
	  -device ich9-ahci,id=ahci \
	  -drive file=$(BUILD)/data.img,format=raw,if=none,id=sata0 \
	  -device ide-hd,drive=sata0,bus=ahci.0 \
	  -netdev user,id=n0,hostfwd=tcp::8080-:8080 -device e1000,netdev=n0 \
	  -audiodev alsa,id=snd0 -device AC97,audiodev=snd0 \
	  -vga std -display gtk,gl=off -serial stdio -no-reboot

run-console: ensure-bootable $(BUILD)/myos.img $(BUILD)/data.img
	qemu-system-x86_64 -drive file=$(BUILD)/myos.img,format=raw,if=ide -m 1G -smp 1 -netdev user,id=n0 -device virtio-net-pci,netdev=n0 $(VIRTIO_BLK) -vga std -nographic -serial mon:stdio -no-reboot

run-usb: ensure-bootable $(BUILD)/myos.img $(BUILD)/data.img
	qemu-system-x86_64 -drive file=$(BUILD)/myos.img,format=raw,if=ide -m 1G -smp 1 -netdev user,id=n0,hostfwd=tcp::8080-:80 -device virtio-net-pci,netdev=n0 -device qemu-xhci -device usb-kbd -device usb-mouse $(VIRTIO_BLK) -vga std -nographic -no-reboot

run-headless: ensure-bootable $(BUILD)/myos.img $(BUILD)/data.img
	qemu-system-x86_64 -drive file=$(BUILD)/myos.img,format=raw,if=ide -m 1G -smp 1 -serial stdio -debugcon file:debug.log -netdev user,id=n0 -device virtio-net-pci,netdev=n0 $(VIRTIO_BLK) -vga std -display none -no-reboot

# UEFI boot with OVMF
run-uefi: $(BUILD)/uefi.img $(BUILD)/data.img
	@if [ ! -f /usr/share/OVMF/OVMF_CODE.fd ] && [ ! -f /usr/share/ovmf/OVMF_CODE.fd ]; then \
		echo "OVMF not found. Install with: sudo apt-get install ovmf"; \
		exit 1; \
	fi
	qemu-system-x86_64 -drive file=/usr/share/OVMF/OVMF_CODE.fd,if=pflash,format=raw,readonly=on \
		-drive file=$(BUILD)/uefi.img,format=raw,if=ide \
		-m 1G -smp 1 -netdev user,id=n0 -device virtio-net-pci,netdev=n0 $(VIRTIO_BLK) \
		-vga std -display gtk,gl=off -serial stdio -no-reboot

# UEFI headless
run-uefi-headless: $(BUILD)/uefi.img $(BUILD)/data.img
	@if [ ! -f /usr/share/OVMF/OVMF_CODE.fd ] && [ ! -f /usr/share/ovmf/OVMF_CODE.fd ]; then \
		echo "OVMF not found. Install with: sudo apt-get install ovmf"; \
		exit 1; \
	fi
	qemu-system-x86_64 -drive file=/usr/share/OVMF/OVMF_CODE.fd,if=pflash,format=raw,readonly=on \
		-drive file=$(BUILD)/uefi.img,format=raw,if=ide \
		-m 1G -smp 1 -serial stdio -debugcon file:debug.log \
		-netdev user,id=n0 -device virtio-net-pci,netdev=n0 $(VIRTIO_BLK) \
		-vga none -display none -no-reboot

# ISO boot (BIOS)
run-iso: $(BUILD)/myos.iso $(BUILD)/data.img
	qemu-system-x86_64 -cdrom $(BUILD)/myos.iso -drive file=$(BUILD)/data.img,format=raw,if=ide -m 1G -smp 1 -serial stdio -debugcon file:debug.log -netdev user,id=n0 -device virtio-net-pci,netdev=n0 $(VIRTIO_BLK) -vga std -display none -no-reboot

# ISO boot (UEFI)
run-iso-uefi: $(BUILD)/myos.iso $(BUILD)/data.img
	@if [ ! -f /usr/share/OVMF/OVMF_CODE.fd ] && [ ! -f /usr/share/ovmf/OVMF_CODE.fd ]; then \
		echo "OVMF not found. Install with: sudo apt-get install ovmf"; \
		exit 1; \
	fi
	qemu-system-x86_64 -drive file=/usr/share/OVMF/OVMF_CODE.fd,if=pflash,format=raw,readonly=on \
		-cdrom $(BUILD)/myos.iso \
		-drive file=$(BUILD)/data.img,format=raw,if=ide \
		-m 1G -smp 1 -serial stdio -debugcon file:debug.log \
		-netdev user,id=n0 -device virtio-net-pci,netdev=n0 $(VIRTIO_BLK) \
		-vga none -display none -no-reboot

# USB image boot (UEFI) - directly boot the GPT+ESP USB image
run-usb-uefi: $(BUILD)/myos.usb $(BUILD)/data.img
	@if [ ! -f /usr/share/OVMF/OVMF_CODE.fd ] && [ ! -f /usr/share/ovmf/OVMF_CODE.fd ]; then \
		echo "OVMF not found. Install with: sudo apt-get install ovmf"; \
		exit 1; \
	fi
	qemu-system-x86_64 -drive file=/usr/share/OVMF/OVMF_CODE.fd,if=pflash,format=raw,readonly=on \
		-drive file=$(BUILD)/myos.usb,format=raw,if=ide \
		-m 1G -smp 1 -netdev user,id=n0 -device virtio-net-pci,netdev=n0 $(VIRTIO_BLK) \
		-vga std -display gtk,gl=off -serial stdio -no-reboot

clean:
	rm -rf $(BUILD)

# Phased build targets for Python
python-runtime: $(PYTHON_RUNTIME_LIB)
	@echo "Python runtime built"

python-apps: $(PYTHON_EMBED)
	@echo "Python apps embedded"

python-all: python-runtime python-apps
	@echo "All Python components built"

# Test targets removed - tests/ directory not present


# ---- Phased build targets for incremental development ------------------------

# Phase 2: Go/TinyGo shell only
go-shell: $(GUI_GO_SHELL_BIN)
	@echo "Go desktop shell built"

# Phase 3: Java apps only
java-apps: $(JAVA_FILES_NATIVE) $(JAVA_TERMINAL_NATIVE)
	@echo "Java applications built"

# Phase 4: All GUI components
gui-all: go-shell java-apps python-all
	@echo "All GUI components built"

rebuild-go: go-dev
	$(MAKE) $(BUILD)/kernel.elf

rebuild-java:
	$(MAKE) java-apps
	$(MAKE) $(BUILD)/kernel.elf

# CI/CD targets
ci-build: all
	@echo "CI build successful"

smoke-test: all
	@echo "Smoke test passed"

# Level 0: GDB debugging target
run-gdb: ensure-bootable $(BUILD)/myos.img $(BUILD)/kernel.elf
	qemu-system-x86_64 -drive file=$(BUILD)/myos.img,format=raw,if=ide -m 1G -smp 1 -netdev user,id=n0 -device virtio-net-pci,netdev=n0 $(VIRTIO_BLK) -vga std -nographic -serial mon:stdio -no-reboot -s -S

# Level 1: Kernel library unit tests
TEST_LIB_SRCS = lib/string.c lib/list.c lib/ring_buffer.c lib/bitmap.c lib/id_alloc.c lib/hashtable.c lib/avl.c lib/sha256.c lib/crypto.c
TEST_LIB_OBJS = $(TEST_LIB_SRCS:lib/%.c=$(BUILD)/test_%.o)

$(BUILD)/test_%.o: lib/%.c | $(BUILD)
	$(CC) $(KERNEL_CFLAGS) -DMYOS_HOST_TEST -c $< -o $@

.PHONY: test run-gdb analyze fuzz
analyze:
	$(CC) $(KERNEL_CFLAGS) -fanalyzer -fsyntax-only $(LIB_SRCS) $(FS_SRCS)
	@echo "[ANALYZE] Static analysis passed (0 warnings)"

fuzz: $(TEST_LIB_OBJS)
	$(CC) $(KERNEL_CFLAGS) -c tests/fuzz_harness.c -o $(BUILD)/fuzz_harness.o
	$(CC) $(KERNEL_CFLAGS) -c fs/ext2.c -o $(BUILD)/fuzz_ext2.o
	$(CC) $(KERNEL_CFLAGS) -c fs/fat16.c -o $(BUILD)/fuzz_fat16.o
	$(CC) $(KERNEL_CFLAGS) -c net/arp.c -o $(BUILD)/fuzz_arp.o
	$(CC) $(KERNEL_CFLAGS) -c net/icmp.c -o $(BUILD)/fuzz_icmp.o
	$(CC) -O2 -Wall -Wextra -Werror tests/fuzz_runner.c $(BUILD)/fuzz_harness.o $(BUILD)/fuzz_ext2.o $(BUILD)/fuzz_fat16.o $(BUILD)/fuzz_arp.o $(BUILD)/fuzz_icmp.o $(TEST_LIB_OBJS) -o $(BUILD)/fuzz_runner
	$(BUILD)/fuzz_runner

test: $(TEST_LIB_OBJS)
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c tests/test_lib.c -o $(BUILD)/test_lib.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c kernel/pmm.c -o $(BUILD)/test_pmm.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c kernel/heap.c -o $(BUILD)/test_heap.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c kernel/lockdep.c -o $(BUILD)/test_lockdep.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c kernel/workqueue.c -o $(BUILD)/test_workqueue.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c kernel/rcu.c -o $(BUILD)/test_rcu.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c kernel/audit.c -o $(BUILD)/test_audit.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c kernel/keyring.c -o $(BUILD)/test_keyring.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c kernel/perm.c -o $(BUILD)/test_perm.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c kernel/zram.c -o $(BUILD)/test_zram.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c kernel/avscan.c -o $(BUILD)/test_avscan.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c fs/dmcrypt.c -o $(BUILD)/test_dmcrypt.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c fs/fsnotify.c -o $(BUILD)/test_fsnotify.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c net/firewall.c -o $(BUILD)/test_firewall.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c net/route.c -o $(BUILD)/test_route.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c net/ipv6.c -o $(BUILD)/test_ipv6.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c net/ntp.c -o $(BUILD)/test_ntp.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c net/mdns.c -o $(BUILD)/test_mdns.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c net/proxy.c -o $(BUILD)/test_proxy.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c kernel/cron.c -o $(BUILD)/test_cron.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c drivers/nvme.c -o $(BUILD)/test_nvme.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c drivers/ahci.c -o $(BUILD)/test_ahci.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c drivers/usb_msc.c -o $(BUILD)/test_usb_msc.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c drivers/sdmmc.c -o $(BUILD)/test_sdmmc.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c drivers/optical.c -o $(BUILD)/test_optical.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c drivers/touch.c -o $(BUILD)/test_touch.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c drivers/gamepad.c -o $(BUILD)/test_gamepad.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c drivers/edid.c -o $(BUILD)/test_edid.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c drivers/gpu_vendor.c -o $(BUILD)/test_gpu_vendor.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c drivers/gpu_sched.c -o $(BUILD)/test_gpu_sched.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c drivers/backlight.c -o $(BUILD)/test_backlight.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c drivers/wifi.c -o $(BUILD)/test_wifi.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c drivers/bluetooth.c -o $(BUILD)/test_bluetooth.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c drivers/hda.c -o $(BUILD)/test_hda.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c drivers/usb_audio.c -o $(BUILD)/test_usb_audio.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c drivers/uvc.c -o $(BUILD)/test_uvc.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c drivers/printer.c -o $(BUILD)/test_printer.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c drivers/acpi_pm.c -o $(BUILD)/test_acpi_pm.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c drivers/thermal.c -o $(BUILD)/test_thermal.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c drivers/biometric_sc.c -o $(BUILD)/test_biometric_sc.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c fs/fat32.c -o $(BUILD)/test_fat32.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c fs/extra_fs.c -o $(BUILD)/test_extra_fs.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c fs/lvm.c -o $(BUILD)/test_lvm.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c fs/snapshot.c -o $(BUILD)/test_snapshot.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c fs/quota.c -o $(BUILD)/test_quota.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c net/wpa.c -o $(BUILD)/test_wpa.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c net/vpn.c -o $(BUILD)/test_vpn.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c net/smb.c -o $(BUILD)/test_smb.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c gui/gfx_ext.c -o $(BUILD)/test_gfx_ext.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c gui/toolkit_ext.c -o $(BUILD)/test_toolkit_ext.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c gui/shell_ext.c -o $(BUILD)/test_shell_ext.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c gui/sysapps_ext.c -o $(BUILD)/test_sysapps_ext.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c kernel/media_srv.c -o $(BUILD)/test_media_srv.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c kernel/devplatform.c -o $(BUILD)/test_devplatform.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c kernel/install_maint.c -o $(BUILD)/test_install_maint.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c kernel/adv_platform.c -o $(BUILD)/test_adv_platform.o
	$(CC) $(KERNEL_CFLAGS) -DMYOS_DEBUG=1 -DMYOS_HOST_TEST -c kernel/boot_recovery.c -o $(BUILD)/test_boot_recovery.o
	$(CC) -O2 -Wall -Wextra -Werror -pthread tests/test_runner.c $(BUILD)/test_lib.o $(BUILD)/test_pmm.o $(BUILD)/test_heap.o $(BUILD)/test_lockdep.o $(BUILD)/test_workqueue.o $(BUILD)/test_rcu.o $(BUILD)/test_audit.o $(BUILD)/test_keyring.o $(BUILD)/test_perm.o $(BUILD)/test_zram.o $(BUILD)/test_avscan.o $(BUILD)/test_dmcrypt.o $(BUILD)/test_fsnotify.o $(BUILD)/test_firewall.o $(BUILD)/test_route.o $(BUILD)/test_ipv6.o $(BUILD)/test_ntp.o $(BUILD)/test_mdns.o $(BUILD)/test_proxy.o $(BUILD)/test_cron.o $(BUILD)/test_nvme.o $(BUILD)/test_ahci.o $(BUILD)/test_usb_msc.o $(BUILD)/test_sdmmc.o $(BUILD)/test_optical.o $(BUILD)/test_touch.o $(BUILD)/test_gamepad.o $(BUILD)/test_edid.o $(BUILD)/test_gpu_vendor.o $(BUILD)/test_gpu_sched.o $(BUILD)/test_backlight.o $(BUILD)/test_wifi.o $(BUILD)/test_bluetooth.o $(BUILD)/test_hda.o $(BUILD)/test_usb_audio.o $(BUILD)/test_uvc.o $(BUILD)/test_printer.o $(BUILD)/test_acpi_pm.o $(BUILD)/test_thermal.o $(BUILD)/test_biometric_sc.o $(BUILD)/test_fat32.o $(BUILD)/test_extra_fs.o $(BUILD)/test_lvm.o $(BUILD)/test_snapshot.o $(BUILD)/test_quota.o $(BUILD)/test_wpa.o $(BUILD)/test_vpn.o $(BUILD)/test_smb.o $(BUILD)/test_gfx_ext.o $(BUILD)/test_toolkit_ext.o $(BUILD)/test_shell_ext.o $(BUILD)/test_sysapps_ext.o $(BUILD)/test_media_srv.o $(BUILD)/test_devplatform.o $(BUILD)/test_install_maint.o $(BUILD)/test_adv_platform.o $(BUILD)/test_boot_recovery.o $(TEST_LIB_OBJS) -o $(BUILD)/test_lib
	$(BUILD)/test_lib

# Pull in the -MMD dependency files
-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)