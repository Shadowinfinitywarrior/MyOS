<p align="center">
  <img src="logo.png" alt="MyOS Logo" width="160" />
</p>

<h1 align="center">MyOS</h1>

<p align="center">
  A freestanding 64-bit (<code>x86-64</code>) operating system written from scratch in C and Assembly — featuring a full desktop environment, networking stack, built-in web server &amp; browser, media/camera apps, package manager, and Q16.16 software 3D engine.
</p>

---

## Highlights

- **64-bit Freestanding Kernel (`elf64-x86-64`):** Higher-half paged memory, `x2APIC` + ACPI 64-bit `XSDT`, `SMEP`/`SMAP`/`UMIP`/`CET` when supported, preemptive scheduler, syscalls, IPC, and on-screen framebuffer panic dump.
- **Desktop Environment (`1600x900` BGA):** Neutral Dark / Light / Graphite / Slate themes, floating or full-width top bar, customizable dock, 34 baked app/game icons, baked wallpaper, right-click Windows-style context menus (Desktop &amp; Files), Quick Settings popover, `Alt+Tab` switcher, and persistent settings.
- **Built-In Apps &amp; Games:** Files, Terminal, Browser, Text Editor, Music Player, Video Player, Camera, Archive Manager, Package Manager (`dpkg`), Server Manager, System Monitor, Settings, About, Notes, Calculator, Calendar, Images, Screenshot, 3D Demo, and 12 games.
- **Networking &amp; Server Suite:** `e1000` / `virtio-net` drivers, DHCP, DNS, ARP, ICMP (`ping`), UDP, TCP, built-in `httpd` server (`/var/www` + `/api/status`), 7-service manager, and an optional stdlib Python HTTP-to-HTTPS proxy (`tools/myos_https_proxy.py`).
- **Storage &amp; Filesystems:** `IDE`, `AHCI` (`ich9-ahci`), `NVMe` probe, `VFS`, `ramfs`, `devfs`, `FAT16`/`FAT32`, `ext2`, `NovaFS`, and `.tar`/`.gz`/`.zip`/`.rle` archives.
- **Audio &amp; Camera:** `AC97` / `HDA` audio, WAV/PCM/MIDI playback, virtual + host webcam bridge (`/dev/video0`, `/camera/frame`), filters, mirror, grid, timer, and persistent `/nova/photo_NNN.ppm` gallery.
- **3D Engine:** Freestanding integer-only **Q16.16 fixed-point** software rasterizer (`graphics/gfx3d.c`) with back-face culling, 16-bit depth buffer, and flat shading.

## Prerequisites (Linux / Ubuntu / Debian)

```bash
sudo apt update
sudo apt install build-essential gcc nasm binutils qemu-system-x86 \
    python3 python3-pil mtools dosfstools xorriso ovmf
```

## Build &amp; Run on Another Device

```bash
git clone -b rt/scheduler git@github.com:Shadowinfinitywarrior/MyOS.git
cd MyOS

# Build kernel and bootable disk image
make -j4

# Launch in QEMU (KVM, BGA 1600x900, AC97 audio, e1000 net, auto-starts HTTPS proxy on :8088)
make run

# Fast headless boot test (no GUI or proxy required)
make run-headless

# Optional: run the HTTP-to-HTTPS / webcam bridge proxy standalone
make proxy

# Optional: UEFI boot test (requires OVMF)
make run-uefi
```

## Repository Layout

| Path | Description |
|---|---|
| `boot/` | BIOS (`boot_sector.asm`, `stage2.asm`, `stage3.asm`) and UEFI (`efi_main.c`, `efi_entry.asm`) bootloaders |
| `kernel/` | Core 64-bit kernel, scheduler, PMM/paging, syscalls, ACPI, security, `dpkg`, archive &amp; service registry |
| `drivers/` | AHCI, NVMe, IDE, e1000, VirtIO, AC97, HDA, BGA/GOP framebuffer, PS/2, USB/xHCI, camera |
| `fs/` | VFS, ramfs, devfs, FAT16/32, ext2, NovaFS, procfs, sysfs |
| `net/` | Ethernet, ARP, IPv4, ICMP, UDP, TCP, DHCP, DNS, HTTP client &amp; `httpd` server |
| `gui/` | Window manager, desktop, theme, baked assets, built-in apps, Browser, Server Manager, Camera, games |
| `graphics/` | 2D vector/compositor primitives &amp; Q16.16 fixed-point 3D engine (`gfx3d.c`) |
| `audio/` | Audio codecs &amp; PCM/WAV helpers |
| `user/` | Userspace shell (`sh.c`), libc, daemons (`logd`, `devmgr`, `mountd`, `netmgr`, `audiosrv`, `powersrv`) |
| `tools/` | Asset baking scripts (`bake_*.py`), HTTPS/webcam bridge proxy (`myos_https_proxy.py`), `.deb` tools |
| `icons/` | Source PNG icons baked into `gui/myos_icons_baked.c` |
| `docs/` | Project notes &amp; `ICON_INVENTORY.md` |

## Notes

- Built strictly **64-bit freestanding** with **integer math only** in the kernel.
- `.bss` is marked `NOBITS`/`NOLOAD`.
- `build/kernel.bin` must stay under the `4 MB` limit in `boot/stage3.asm` (currently ~`2.61 MiB`).
