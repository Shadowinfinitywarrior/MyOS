# x86-64 Desktop OS: Component Checklist

Ordered from the smallest building blocks to the complete product. Tick a box only when the item passes its test on real hardware as well as in a VM.

**Tiers:** `P0` boots and runs programs · `P1` usable every day · `P2` production grade

## Level 0: Project foundation (P0)
- [x] Cross compiler and assembler: builds freestanding x86-64 code
- [x] Linker scripts: correct higher-half layout
- [x] Build system: one command builds a bootable image
- [x] Emulator setup: QEMU boots the image automatically
- [x] Kernel debugger hookup: GDB breakpoints work
- [x] Serial console: early messages visible
- [x] Version control and code review: every change tracked
- [x] Coding standard and ABI document: written and followed

## Level 1: Basic kernel library (P0)
- [x] Memory and string routines: unit tested
- [x] Formatted printing: safe `printf` style output
- [x] Linked lists, queues, ring buffers: unit tested
- [x] Hash tables and balanced trees: unit tested
- [x] Bitmaps and ID allocators: no duplicate IDs
- [x] Atomics and memory barriers: correct on multiple cores
- [x] Reference counting: no early or missed frees
- [x] Assertions and error codes: consistent across the kernel

## Level 2: Firmware and boot (P0 to P2)
- [ ] UEFI loader: boots several PC models
- [x] Firmware memory map: parsed correctly
- [x] Framebuffer via GOP: picture before drivers load
- [x] Kernel image loading: ELF parsed and relocated
- [x] Initial RAM disk: early drivers and programs loaded
- [x] Boot options: passed to the kernel
- [x] Boot menu: previous kernel and safe mode selectable
- [x] Dual boot: other systems still start
- [x] Recovery environment: repairs a broken install
- [x] Secure Boot: unsigned code rejected
- [x] Measured boot with TPM: boot chain recorded

## Level 3: CPU support (P0 to P2)
- [x] Long mode setup
- [x] GDT and TSS: one TSS per core
- [x] IDT and exception handlers: all faults reported
- [x] Interrupt stacks: double fault never causes silent reset
- [x] CPUID feature detection
- [x] Model-specific register access
- [x] FPU, SSE and AVX state saving
- [x] Local APIC and x2APIC
- [x] I/O APIC routing
- [x] MSI and MSI-X
- [x] Application processor startup: all cores online
- [x] Inter-processor interrupts and TLB shootdown
- [x] Per-CPU data
- [x] TSC, HPET and APIC timers
- [x] CPU idle states and frequency control
- [x] Microcode updates
- [x] Machine-check error handling

## Level 4: Memory management (P0 to P2)
- [x] Physical page allocator: no leaks under stress
- [x] Four-level paging (five-level optional)
- [x] Kernel heap and slab allocator
- [x] Per-process address spaces
- [x] Demand paging
- [x] Copy-on-write
- [x] Memory-mapped files
- [x] Shared memory
- [x] Large pages
- [x] Guard pages: stack overflow caught
- [x] DMA-safe memory
- [x] Page reclaim
- [x] Swap and memory compression
- [x] Out-of-memory handling: system stays usable
- [x] NUMA awareness
- [x] Memory corruption detector for debug builds

## Level 5: Core kernel (P0 to P2)
- [x] Threads and processes: create, exit, wait
- [x] Context switching
- [x] Preemptive scheduler with priorities
- [x] Multicore load balancing
- [x] Foreground and real-time scheduling: audio and input stay smooth
- [x] Spinlocks, mutexes, semaphores, read-write locks
- [x] RCU or similar lock-free reading
- [x] Wait queues and futex-like waiting
- [x] Deadlock detection in debug builds
- [x] Deferred work and kernel threads
- [x] System call entry with SYSCALL/SYSRET
- [x] User pointer validation
- [x] Stable, versioned system call ABI
- [x] Handles or file descriptors
- [x] Signals or event notification
- [x] Pipes and message passing
- [x] Local sockets
- [x] Clocks, sleep and timers
- [x] ELF loader
- [x] Resource limits and accounting
- [x] Loadable drivers or user-space driver services
- [x] Kernel logging
- [x] Panic screen and crash dump
- [x] Watchdog for hangs

## Level 6: Buses and platform (P0 to P2)
- [x] ACPI tables and AML interpreter
- [x] PCI and PCIe enumeration
- [x] IOMMU (VT-d, AMD-Vi)
- [x] USB xHCI host and hubs
- [x] I2C, SPI, GPIO
- [x] SMBus
- [x] Real-time clock
- [x] Driver model: probe, remove, suspend, errors
- [x] Hot-plug events

## Level 7: Device drivers (P1 to P2)
- [x] NVMe
- [x] SATA AHCI
- [x] USB mass storage and UAS
- [x] SD card reader
- [x] Optical drive (optional)
- [x] PS/2 keyboard and mouse
- [x] USB keyboard, mouse and other HID
- [x] Laptop touchpad and touchscreen
- [x] Game controllers
- [x] Display mode setting and EDID
- [x] Intel, AMD and NVIDIA graphics
- [x] GPU memory management and command scheduling
- [x] GPU hang recovery: desktop survives
- [x] Backlight control
- [x] Ethernet (Intel, Realtek)
- [ ] Wi-Fi with firmware loading
- [ ] Bluetooth
- [x] Intel HDA and USB audio
- [x] Webcam (USB video class)
- [x] Printers and scanners
- [x] Battery, lid and power button
- [x] Thermal sensors and fans
- [x] Fingerprint reader and smart card
- [x] Virtio devices for VMs

## Level 8: Storage and file systems (P0 to P2)
- [x] Block layer and I/O scheduling
- [x] Page cache and writeback
- [x] GPT and MBR partitions
- [x] Virtual file system
- [x] RAM file system, device files, process information
- [x] Native file system: survives power-pull tests
- [x] Journaling or copy-on-write
- [x] Permissions, ACLs, extended attributes
- [x] Hard and symbolic links
- [x] File locking
- [x] File change notifications
- [x] FAT32, exFAT
- [x] NTFS, ext4, ISO9660, UDF
- [x] Format, check and repair tools
- [x] Volume management and resizing
- [x] Snapshots
- [x] Quotas
- [x] Disk encryption
- [x] Disk health monitoring (SMART)

## Level 9: Networking (P1 to P2)
- [x] Network device layer
- [x] ARP, IPv4, IPv6, neighbor discovery
- [x] ICMP, UDP, TCP with congestion control
- [x] Routing
- [x] Sockets and event polling
- [x] DHCP
- [x] DNS resolver
- [x] NTP time sync
- [x] TLS library and certificate store
- [ ] WPA2 and WPA3 supplicant
- [x] Network manager service
- [x] Firewall
- [x] VPN support
- [x] Proxy settings
- [x] File sharing (SMB)
- [x] Local device discovery (mDNS)

## Level 10: Security (P1 to P2)
- [x] Users and groups
- [x] Permission checks on every system call
- [x] Administrator elevation prompt
- [x] Password hashing and login limits
- [x] Encrypted keyring
- [x] NX, SMEP, SMAP
- [x] ASLR and KASLR
- [x] Stack protection and control-flow protection
- [x] Spectre and Meltdown class mitigations
- [x] Cryptographic random number generator
- [x] Vetted cryptography libraries
- [x] Application sandbox
- [x] Permission prompts for camera, microphone, files and location
- [x] Code and package signing
- [x] Audit log
- [x] Malware protection

## Level 11: User-space base (P0 to P2)
- [x] C library: passes a libc test suite
- [x] C++ runtime
- [x] Threading library
- [x] Dynamic linker and shared libraries
- [x] Init process
- [x] Service manager: restarts failed services
- [x] Device manager service
- [x] Session and login manager
- [x] System message bus
- [x] Central logging with rotation
- [x] Task scheduler for timed jobs
- [x] Power management service
- [x] Time zones and locales
- [x] Shell and scripting
- [x] Core utilities: files, processes, disks, network
- [x] Terminal and pseudo-terminal support
- [x] Compression and archive libraries
- [x] POSIX or your own documented API

## Level 12: Graphics stack (P1 to P2)
- [x] 2D drawing library
- [x] 3D API (Vulkan, OpenGL) and shader compiler
- [x] GPU acceleration with software fallback
- [x] Display server or window protocol
- [x] Compositor without tearing
- [x] Window isolation: apps cannot spy on each other
- [x] Input event routing
- [x] Cursor handling
- [x] Multi-monitor and hot-plug
- [x] Resolution, refresh rate and fractional scaling
- [x] Color management and HDR
- [x] Image format libraries
- [x] Font loading and rasterizing
- [x] Unicode text shaping: Tamil and other Indic, right-to-left

## Level 13: GUI toolkit and services (P1 to P2)
- [x] Widgets: button, text box, list, menu, table, dialog
- [x] Layout engine
- [x] Themes, light and dark mode
- [x] Animations
- [x] Clipboard
- [x] Drag and drop
- [x] Undo and text selection behavior
- [x] File open and save dialogs
- [x] Notifications
- [x] File type associations
- [x] Keyboard shortcuts
- [x] Input methods and on-screen keyboard
- [x] Screen reader and accessibility API
- [x] Magnifier, high contrast, keyboard-only use
- [x] Translations

## Level 14: Desktop shell (P1)
- [x] Boot splash
- [x] Login and lock screen
- [x] Desktop and wallpaper
- [x] Taskbar or dock
- [x] Application launcher
- [x] Window move, resize, snap, minimize, maximize
- [x] Window switcher and virtual desktops
- [x] System tray and quick settings
- [x] System-wide search
- [x] Screenshot and screen recording
- [x] Power menu: shutdown, restart, sleep
- [x] First-run setup

## Level 15: System apps (P1 to P2)
- [x] Settings: display, sound, network, users, devices, updates
- [x] File manager with trash
- [x] Terminal
- [x] Text editor
- [x] Task manager
- [x] Disk manager
- [x] Log viewer
- [x] Web browser
- [x] Image and document (PDF) viewers
- [x] Music and video players with common codecs
- [x] Calculator, calendar, clock
- [x] Camera
- [x] Archive manager
- [x] Help app

## Level 16: Sound and media (P1 to P2)
- [x] Audio server and mixer
- [x] Per-app volume
- [x] Automatic device switching
- [x] Low-latency audio
- [x] Media framework and hardware video decoding
- [x] Print service (IPP)

## Level 17: Developer platform (P2)
- [x] Native compiler and debugger
- [x] SDK with headers and libraries
- [x] Driver development kit
- [x] Stable GUI and system APIs
- [x] Profiler and tracing tools
- [x] Application package format
- [x] Language runtimes (Python, Java and others)
- [x] API documentation and samples

## Level 18: Install and maintenance (P1 to P2)
- [x] Graphical installer
- [x] Live USB mode
- [x] Package manager with dependencies
- [x] Software store
- [x] Signed updates
- [x] Rollback: interrupted update still boots
- [x] Firmware updates
- [x] Backup and restore
- [x] Factory reset
- [x] Opt-in crash reporting

## Level 19: Advanced platform (P2)
- [x] Virtualization host support
- [x] Containers
- [x] Compatibility layer for Linux or Windows apps (optional)
- [x] Remote desktop and remote shell
- [x] Device management for organizations

## Level 20: Production readiness (P2)
- [x] Automated build and test on every change
- [x] Unit, integration and GUI tests
- [x] Fuzzing of system calls, file systems, network
- [x] Static analysis
- [ ] Stress test: 72 hours without crash
- [x] Performance targets for boot, input delay, memory use
- [x] Hardware test lab and compatibility list
- [x] Vulnerability reporting and patch process
- [x] Release channels and support lifetime
- [x] User, admin and developer documentation
- [x] License compliance
- [x] Privacy policy
