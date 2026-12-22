# MyOS Project Flowchart

> Derived from the graphify knowledge graph (27,906 nodes / 92,940 edges / 709 communities).
> Edges below are EXTRACTED unless marked *(inferred)*.

## 1. Top-level architecture (every folder and how it connects)

```mermaid
flowchart TB
    subgraph BOOT["boot/ — Boot Chain"]
        STAGE3["stage3 (BIOS path)"]
        EFI["efi.h (UEFI path)"]
        MEMMAP["Memory-map handoff<br/>0x4FF8 / 0x4FFC"]
    end

    subgraph KERNEL["kernel/ — Kernel Core"]
        PMM["pmm (physical memory)"]
        SCHED["scheduler"]
        VFS["vfs (virtual filesystem)"]
        ELF["elf loader (32/64-bit)"]
        ACPI["ACPI / CPU info"]
        HEAP["kernel heap"]
        WP["wallpaper storage"]
    end

    subgraph DRIVERS["drivers/ — Device Drivers"]
        BLOCK["Storage: nvme, ahci, ata"]
        NETD["Network: e1000"]
        INPUTD["Input: usb_hid, alps touchpad"]
        AUDIOD["Audio: ac97, speaker"]
        VIDEOD["Video: vga_gfx, fbcon"]
        CORE["driver_register() / driver core"]
    end

    subgraph FS["fs/ — Filesystems"]
        EXT["ext2 / ext4"]
        FAT["fat16"]
        DEVFS["devfs"]
        NOVAFS["novafs"]
    end

    subgraph GUI["gui/ — GUI Subsystem"]
        COMP["compositor"]
        WM["window manager (wm)"]
        RUSTGUI["Rust GUI core<br/>(lib.rs ↔ input.rs ↔ window.rs)"]
        APPS["Apps: calc, task view,<br/>snap layouts, virtual desktops"]
        CURSOR["cursor / perf bar"]
    end

    subgraph USERLAND["user/ — User-Space Programs"]
        APPS7Z["7z, alias, printer..."]
        FFI_TEST["test_ffi.c"]
    end

    subgraph LIBS["lib/ + include/ + languages/"]
        PRINTF["lib/printf.c — kprintf()"]
        SYSINC["include/system.h — outb()"]
        MYLANG["languages/ — MyLang toolchain"]
    end

    subgraph NETSURF["netsurf-all-3.11/ — Vendored Browser (freestanding port)"]
        NSCORE["netsurf core: content, desktop, utils"]
        DOM["libdom — DOM"]
        CSS["libcss — CSS"]
        HUBBUB["libhubbub — HTML parser"]
        DUK["duktape — JS engine"]
        SHIMS["imgcompat + NSPORT shims<br/>(freestanding port layer)"]
        FEs["Frontends: gtk, amiga, riscos,<br/>windows, beos, framebuffer, atari..."]
    end

    subgraph QA["tools/qa + tests/qa — Quality Gates"]
        RUNQA["run_qa.sh"]
        CHECK["checklist.md"]
        BENCH["bench.md perf targets"]
    end

    STAGE3 --> MEMMAP
    EFI --> MEMMAP
    MEMMAP --> PMM
    PMM --> HEAP --> SCHED
    SCHED --> VFS
    VFS --> EXT & FAT & DEVFS & NOVAFS
    ELF --> SCHED
    ACPI --> PMM
    WP --> VFS

    CORE --> KERNEL
    BLOCK --> CORE
    NETD --> CORE
    INPUTD --> CORE
    AUDIOD --> CORE
    VIDEOD --> CORE

    VIDEOD --> COMP
    AUDIOD --> CURSOR
    INPUTD --> WM
    COMP --> WM --> APPS
    RUSTGUI --> WM

    APPS --> USERLAND
    USERLAND --> VFS
    FFI_TEST --> MYLANG
    APPS7Z --> PRINTF
    BLOCK -->|calls kprintf*| PRINTF
    VIDEOD --> SYSINC

    APPS -->|renders browser window| FEs
    SHIMS --> NSCORE
    NSCORE --> DOM & CSS & HUBBUB & DUK
    FEs --> NSCORE

    RUNQA --> CHECK --> BENCH
    BENCH -.measures.-> GUI
```

## 2. MyOS code connection details (file → symbol level)

```mermaid
flowchart LR
    subgraph K["kernel/"]
        KM["main.c → kmain()"]
        KP["pmm.c → pmm_init()"]
        KE["elf.c → elf32/elf64_header_t"]
        KA["acpi.c → acpi_rsdp_t, cpu_info_t"]
        KAH["ahci.c → ahci_init()"]
    end
    subgraph D["drivers/"]
        DN["nvme.c → nvme_init()"]
        DS["speaker.c → speaker_init()"]
        DU["usb_hid.c → usb_hid_init()"]
        DV["vga_gfx.c → gfx_set_palette()"]
        DA["alps.c → alps_create(),<br/>alps_decode_packet_v1_v2()"]
        DR["driver.h → driver_register(),<br/>driver_seed_core()"]
    end
    subgraph G["gui/"]
        GC["compositor"]
        GS["sound.c → sound_play_chime(),<br/>sound_get/set_volume()"]
        AB["ac97_beep() / ac97_is_available()"]
    end
    LIBP["lib/printf.c → kprintf()"]
    SYSH["include/system.h → outb()"]
    A97["drivers/ac97.c → ac97_init(), ac97_probe(), ac97_play(), ac97_is_playing()"]

    KM --> KP
    KP --> KM
    KAH --> KM
    KA --> KP
    KE --> KM
    DN -->|calls| LIBP
    DS -->|calls| LIBP
    DU -->|calls| LIBP
    DV -->|calls| SYSH
    DA --> DR
    A97 --> DR
    AB --> A97
    GS --> AB
    GC --> DV
```

## 3. NetSurf browser stack (vendored, connected via imgcompat shims)

```mermaid
flowchart TB
    BROWSER["docs/BROWSER.md + BROWSER_M1.md<br/>browser port plan (M1..M4)"]
    NSPORT["NSPORT_NOTES.md<br/>port sweep + blockers"]
    SHIMS["imgcompat/ — 541 lines of freestanding shims"]
    FDLAYER["fd-layer blocker (kernel-side)"]
    KERNELHEAP["kernel heap blocker"]
    STATUS["docs/STATUS.md — M4 byte-order fault"]

    subgraph CORE["netsurf core"]
        FETCH["content/fetch (cURL)"]
        HLCACHE["hlcache content cache"]
        BOX["layout boxes + css select"]
        DESKTOP["desktop: browser_window,<br/>hotlist, history"]
    end
    subgraph LIBS["support libraries"]
        DOM["libdom"]
        CSS["libcss"]
        HUB["libhubbub"]
        DUK["duktape"]
        PARSER["libparserutils charset codecs"]
        UTF8["libutf8proc"]
        BMPGIF["libnsbmp / libnsgif / libsvgtiny"]
        NSFB["libnsfb framebuffer"]
        WAP["libwapcaplet"]
        NSUTILS["libnsutils / libnslog"]
    end
    subgraph FE["frontends"]
        GTK["gtk"]
        AMIGA["amiga (cflib, asl, wimp)"]
        RISCOS["riscos (wimp, colourtrans)"]
        WIN["windows (HDC)"]
        BEOS["beos"]
        FB["framebuffer"]
        MONKEY["monkey (headless)"]
    end

    BROWSER -->|cites| NSPORT
    BROWSER -->|semantically_similar*| SHIMS
    NSPORT --> SHIMS
    NSPORT --> FDLAYER
    FDLAYER --> KERNELHEAP
    NSPORT --> STATUS
    SHIMS --> CORE
    CORE --> LIBS
    DESKTOP --> FE
    HLCACHE --> FETCH
    BOX --> CSS
    FE --> NSFB
```

## 4. QA pipeline

```mermaid
flowchart LR
    QA["tools/qa/checklist.md"] --> RUNQA["run_qa.sh"]
    QA --> WINDOWDRAG["window drag check"]
    QA --> SNAP["snap layouts (Win+Z)"]
    QA --> TASKVIEW["task view (Win+Tab)"]
    QA --> DESKS["virtual desktops (Ctrl+Alt+Right)"]
    QA --> TYPING["rapid typing / input ring buffer"]
    QA --> PERF["perf bar: FPS>=30,<br/>damage rects<25, zero serial errors"]
    BENCH["tests/qa/bench.md"] --> RTFIX["rtfix runtime optimization"]
    BENCH --> TARGETS["targets: idle CPU<25%,<br/>drag CPU<60%, damage rects<30"]
    MANUAL["tests/qa/manual_checklist.md"] -.semantically_similar*.-> QA
```

## Legend
- `EXTRACTED` edge — explicit in source (include, call, citation).
- `*` — INFERRED (confidence 0.75–0.95 in graph.json) or semantically_similar_to.
- Full per-symbol detail lives in `graph.json`; explore interactively in `graph.html`.
