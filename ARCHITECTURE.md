# MyOS
## Operating System Architecture and Development Specification

**Project:** MyOS  
**Architecture:** x86_64  
**Kernel design:** Modular monolithic  
**Execution mode:** 64-bit long mode  
**Desktop model:** Native user-space graphical desktop  
**Boot support:** BIOS and UEFI  
**Primary objective:** Develop an independent, general-purpose desktop operating system with its own kernel, hardware abstraction, system services, graphics stack, desktop environment, application platform and development tools.

---

# 1. Project Overview

MyOS is an independently developed operating system intended to provide a complete desktop computing environment. Its architecture should support traditional command-line operation, a modern graphical desktop, multitasking, isolated applications, persistent storage, networking, hardware management and software development.

The system should be developed around the following principles:

- Independent kernel and system architecture.
- Modular monolithic kernel with clearly separated subsystems.
- User-space applications and services.
- Hardware abstraction through a consistent driver interface.
- Process isolation and controlled inter-process communication.
- Native graphics and window management.
- Persistent user accounts, settings and application data.
- A consistent system API and application binary interface.
- A native software installation and package management system.
- A maintainable codebase with testable subsystem boundaries.

MyOS should not depend on a Linux kernel or another operating system kernel to provide its core functionality.

# 2. System Architecture

MyOS should use a layered architecture.

```text
+------------------------------------------------------+
|                    Applications                      |
|  Terminal | Browser | Editor | Settings | Calculator |
+------------------------------------------------------+
|                 Application Framework                |
|       MyOS SDK | Native API | Language Runtimes       |
+------------------------------------------------------+
|                  Desktop Environment                 |
|  Shell | Window Manager | Compositor | Notifications  |
+------------------------------------------------------+
|                   User-Space Services                |
|  Service Manager | Audio | Network | Storage | Login  |
+------------------------------------------------------+
|                 System Call Interface                |
+------------------------------------------------------+
|                    MyOS Kernel                       |
| Process | Scheduler | Memory | IPC | VFS | Security   |
+------------------------------------------------------+
|              Hardware Abstraction Layer              |
+------------------------------------------------------+
|                       Drivers                        |
| CPU | GPU | Storage | USB | Network | Audio | Input   |
+------------------------------------------------------+
|                       Hardware                       |
+------------------------------------------------------+
```

The kernel should provide essential resource management and hardware access. Higher-level functionality should run in user space whenever practical.

The graphical compositor, desktop shell, login manager, audio service and network management service should not be built into the kernel.

# 3. Boot Architecture

MyOS should support both legacy BIOS and UEFI systems.

## 3.1 BIOS boot

The BIOS boot sequence should support the existing staged bootloader architecture.

```text
BIOS
 |
 v
Stage 1 Bootloader
 |
 v
Stage 2 Bootloader
 |
 v
Stage 3 Bootloader
 |
 v
CPU Mode Preparation
 |
 v
Memory Map Preparation
 |
 v
Kernel Loading
 |
 v
Kernel Entry Point
 |
 v
Kernel Initialization
 |
 v
System Initialization
 |
 v
Login Manager
 |
 v
Desktop Environment
```

Responsibilities:

- Locate and load subsequent boot stages.
- Read the required kernel image from storage.
- Enable the required CPU execution mode.
- Prepare the initial page tables.
- Obtain and preserve hardware memory information.
- Pass boot parameters to the kernel.
- Transfer control to the kernel entry point.

## 3.2 UEFI boot

The UEFI loader should use firmware services to locate the kernel and obtain system information.

It should:

- Read the kernel image from the EFI System Partition.
- Obtain the UEFI memory map.
- Obtain the framebuffer information.
- Collect ACPI information.
- Prepare the kernel execution environment.
- Exit UEFI Boot Services at the appropriate stage.
- Transfer control to the kernel.

## 3.3 Boot configuration

Provide a configurable boot menu with support for:

- MyOS normal boot.
- MyOS recovery mode.
- MyOS diagnostic mode.
- Kernel debugging.
- Safe graphics mode.
- Boot logging.
- Kernel command-line parameters.

The bootloader and kernel should use a documented boot information structure so that future bootloader changes do not require major kernel modifications.

# 4. Kernel Architecture

The kernel should remain modular monolithic.

Core kernel components should communicate through well-defined internal interfaces. Drivers and optional modules should use a documented module interface where practical.

## 4.1 Kernel responsibilities

The kernel should manage:

- CPU execution and privilege levels.
- Interrupt handling.
- Physical and virtual memory.
- Process and thread management.
- CPU scheduling.
- System calls.
- Inter-process communication.
- Kernel synchronization.
- Virtual filesystem interfaces.
- Device management.
- Security enforcement.
- Kernel diagnostics.

The kernel should not directly implement desktop applications, visual effects, application menus or high-level user interfaces.

## 4.2 CPU architecture

Initial architecture target:

- x86_64.
- 64-bit long mode.
- Four-level paging.
- Ring 0 for kernel execution.
- Ring 3 for user applications.
- Interrupt Descriptor Table.
- Global Descriptor Table.
- Local and I/O APIC support.
- SYSCALL/SYSRET support.
- TSC-based timing where available.

CPU feature detection should be performed during initialization. Optional features must not be assumed to exist on every supported processor.

## 4.3 Interrupt management

Implement a consistent interrupt subsystem.

Required functionality:

- Interrupt Descriptor Table management.
- Exception handlers.
- Hardware interrupt handlers.
- Interrupt controller abstraction.
- Interrupt routing.
- Interrupt masking and unmasking.
- Interrupt acknowledgement.
- Deferred interrupt processing.
- Interrupt diagnostics.

CPU exceptions should produce useful diagnostic information, including the exception type, error code, instruction pointer and relevant register state.

Long-running work should not be performed inside interrupt handlers. Deferred processing should be used for operations that can safely execute outside interrupt context.

## 4.4 Kernel modules

Define a module interface for optional kernel components.

A module should expose:

- Module identifier.
- Version.
- Required kernel ABI version.
- Initialization function.
- Shutdown function.
- Dependency information.
- Exported interfaces.
- Error reporting.

Module loading and unloading must include dependency checks and resource cleanup.

A module should not be unloaded while active references, interrupts, callbacks or device operations still depend on it.

# 5. Memory Management

Memory management should be divided into physical memory management, virtual memory management and kernel heap management.

## 5.1 Physical Memory Manager

Use a bitmap-based physical memory manager initially.

Responsibilities:

- Track available physical memory.
- Track reserved memory regions.
- Allocate physical pages.
- Release physical pages.
- Support contiguous page allocation where required.
- Reserve kernel memory.
- Reserve bootloader and firmware memory.
- Track memory usage.

The allocator should distinguish usable RAM from reserved regions reported by the firmware.

## 5.2 Virtual Memory Manager

Use four-level x86_64 paging.

The virtual memory subsystem should support:

- PML4.
- PDPT.
- Page Directory.
- Page Table.
- Page mapping and unmapping.
- Address-space creation.
- Address-space destruction.
- Page permission management.
- Kernel higher-half mapping.
- User-space mappings.
- Page faults.
- Copy-on-write as a future capability.
- Shared memory regions.
- Memory-mapped files.

User processes must not be able to access kernel-only memory.

Page permissions should be enforced using the processor's paging features.

## 5.3 Kernel Heap

The kernel heap should provide dynamic memory allocation for kernel components.

Requirements:

- Allocation and deallocation.
- Alignment support.
- Memory boundary validation.
- Fragmentation monitoring.
- Allocation failure handling.
- Debugging information.
- Detection of double-free and invalid-free operations.

Separate allocation strategies may be used for small objects and large memory regions.

## 5.4 Memory protection

Implement hardware-assisted protections when supported:

- NX bit.
- SMEP.
- SMAP.
- Write protection.
- User/supervisor page separation.
- Guard pages.
- Kernel stack protection.
- Address-space isolation.

Kernel APIs must validate user-provided pointers and memory ranges before accessing them.

Never rely on the assumption that a user-space pointer is valid merely because it was supplied through a system call.

# 6. Process and Thread Management

MyOS should support isolated user-space processes and multiple threads.

## 6.1 Process management

Each process should have a Process Control Block containing:

- Process ID.
- Parent process ID.
- Process state.
- Address-space information.
- Thread list.
- File descriptor table.
- Security credentials.
- Environment variables.
- Working directory.
- Exit status.
- Resource usage.
- Signal or event state.

Process states should include:

- Created.
- Ready.
- Running.
- Blocked.
- Sleeping.
- Terminated.

## 6.2 Thread management

Each thread should maintain:

- Thread ID.
- Register context.
- Stack information.
- Scheduling state.
- Priority.
- CPU affinity.
- Kernel/user execution context.
- Thread-local storage.

Thread operations should include creation, termination, joining, blocking and waking.

## 6.3 Scheduler

Use a preemptive scheduler.

The scheduler should support:

- Round-robin scheduling.
- Timer-driven preemption.
- Context switching.
- Thread blocking and waking.
- Idle threads.
- Scheduling statistics.
- CPU affinity.
- Multiple scheduling priorities.

The scheduling time slice should be configurable and benchmarked under different workloads.

Avoid hard-coding a very short time slice without measuring context-switch overhead and interactive responsiveness.

## 6.4 SMP support

The architecture should support multiple processors.

Required components:

- Application Processor initialization.
- Per-CPU data structures.
- Local APIC support.
- Inter-Processor Interrupts.
- Per-CPU scheduler state.
- Spinlocks.
- Atomic operations.
- Memory barriers.
- CPU synchronization.

The scheduler and memory manager must be safe under concurrent execution.

# 7. System Call Interface

MyOS should maintain its own documented system call ABI.

The system call interface should be stable enough for applications and language runtimes to depend on it.

Suggested system call categories:

| Category | Functionality |
|---|---|
| Process | Create, execute, terminate and wait |
| Thread | Create, exit, join and synchronize |
| Memory | Allocate, map, unmap and protect |
| File | Open, read, write, close and seek |
| Directory | Create, remove and enumerate |
| IPC | Send, receive and share resources |
| Time | Read system time and sleep |
| Network | Socket operations |
| Device | Access permitted device interfaces |
| Security | Query identity and permissions |
| System | System information and configuration |

System calls should validate arguments, pointers, buffer lengths and permissions.

The ABI should define:

- System call numbers.
- Register conventions.
- Return-value conventions.
- Error codes.
- Data structure alignment.
- Structure versioning.
- Compatibility rules.

Avoid changing system call structures without an ABI versioning strategy.

# 8. Inter-Process Communication

Implement a controlled IPC subsystem.

Supported mechanisms should include:

- Message passing.
- Shared memory.
- Event notifications.
- Pipes.
- Named pipes.
- Synchronization primitives.
- Local sockets.

IPC endpoints should have explicit ownership and permission rules.

A capability-based resource model should be considered for controlling access to sensitive services and shared resources.

A process should receive only the resources it needs rather than unrestricted access to all system services.

# 9. Hardware Abstraction Layer

The Hardware Abstraction Layer should provide consistent interfaces between the kernel and hardware-specific drivers.

It should separate architecture-specific code from generic kernel functionality.

Suggested HAL components:

- CPU abstraction.
- Interrupt controller abstraction.
- Timer abstraction.
- Physical memory access.
- PCI and PCIe access.
- Device enumeration.
- DMA management.
- I/O port access.
- MMIO management.
- Firmware information.

Drivers should use HAL interfaces rather than duplicating low-level hardware operations.

# 10. Device Driver Architecture

Drivers should be divided into categories.

## 10.1 Display

Support:

- UEFI GOP framebuffer.
- VESA-compatible framebuffer where available.
- Bochs Graphics Adapter for virtual machines.
- Basic VGA text output for early debugging.

The graphical system should use a framebuffer abstraction rather than depending directly on a particular display adapter.

## 10.2 Storage

Support driver interfaces for:

- ATA.
- AHCI.
- NVMe.
- VirtIO block devices.
- USB mass storage.

Storage drivers should provide block-device interfaces to the storage subsystem.

## 10.3 Network

Support:

- RTL8139.
- Intel E1000.
- VirtIO-Net.

Additional physical network adapters should be introduced through the same network-device interface.

## 10.4 Input

Support:

- PS/2 keyboard.
- PS/2 mouse.
- USB keyboard.
- USB mouse.
- USB HID devices.

The input subsystem should provide a unified event interface to user-space services.

## 10.5 Audio

Provide an audio-device abstraction supporting:

- Device discovery.
- Audio output streams.
- Audio input streams.
- Sample-rate configuration.
- Channel configuration.
- Buffer management.
- Volume control.

A user-space audio service should manage application streams and mixing.

## 10.6 USB

Implement USB support through a controller abstraction.

The architecture should allow:

- xHCI.
- EHCI where required.
- USB device enumeration.
- USB descriptors.
- Device classes.
- HID.
- Mass storage.

# 11. Virtual Filesystem

The Virtual Filesystem should provide a common interface for all supported filesystems.

Applications should not need to know which filesystem is mounted.

## 11.1 VFS functionality

Implement:

- File creation.
- File deletion.
- File reading.
- File writing.
- File seeking.
- Directory creation.
- Directory enumeration.
- Mounting and unmounting.
- File metadata.
- Permissions.
- Symbolic links where supported.
- File descriptors.
- Path resolution.

## 11.2 Filesystem support

The filesystem architecture should support:

| Filesystem | Purpose |
|---|---|
| FAT16 | Compatibility and simple storage |
| FAT32 | EFI and removable storage |
| ext2 | Basic native storage support |
| ext4 | Extended storage support |
| ramfs | Temporary in-memory storage |
| devfs | Device interfaces |
| procfs | Process and kernel information |
| Novafs | MyOS-native filesystem |

Filesystem implementations must be tested independently.

For ext4, explicitly document which features are supported. A filesystem should not be advertised as fully compatible if features such as journaling, extents, checksums or other required structures are not implemented.

## 11.3 Storage reliability

Implement:

- GPT partition parsing.
- Partition identification.
- Mount management.
- Filesystem validation.
- Error handling.
- Disk cache management.
- Flush operations.
- Recovery procedures.

A journaling filesystem must correctly handle interrupted writes and recovery. Merely recognising a journal does not constitute complete journaling support.

# 12. System Directory Structure

Use a consistent filesystem hierarchy.

Suggested structure:

```text
/
├── boot/
│   ├── efi/
│   ├── kernel/
│   ├── modules/
│   └── config/
│
├── system/
│   ├── kernel/
│   ├── drivers/
│   ├── libraries/
│   ├── services/
│   ├── frameworks/
│   └── runtimes/
│
├── applications/
│   ├── system/
│   └── user/
│
├── bin/
├── sbin/
│
├── dev/
├── proc/
├── sys/
├── tmp/
│
├── etc/
│   ├── system/
│   ├── security/
│   ├── network/
│   └── services/
│
├── home/
│   └── username/
│       ├── Desktop/
│       ├── Documents/
│       ├── Downloads/
│       ├── Pictures/
│       ├── Music/
│       ├── Videos/
│       └── .config/
│
├── var/
│   ├── log/
│   ├── cache/
│   ├── packages/
│   └── state/
│
└── recovery/
```

The final hierarchy should be documented and enforced by the installer and package manager.

# 13. Networking Subsystem

MyOS should provide native networking rather than depending on an external operating system.

## 13.1 Network architecture

```text
Applications
     |
     v
Socket API
     |
     v
TCP/IP Stack
     |
     +---- TCP
     +---- UDP
     +---- ICMP
     +---- IPv4
     +---- IPv6
     |
     v
Network Interface Layer
     |
     v
Network Drivers
     |
     v
Network Hardware
```

## 13.2 Protocol support

Implement and test:

- Ethernet.
- ARP.
- IPv4.
- IPv6.
- ICMP.
- UDP.
- TCP.
- DHCP.
- DNS.
- Loopback networking.

TCP support should include:

- Connection establishment.
- Connection termination.
- Sequence numbers.
- Acknowledgements.
- Retransmission.
- Flow control.
- Congestion control.

The networking implementation should be tested with packet captures and protocol conformance tests.

## 13.3 Socket interface

Provide user-space socket operations:

- Socket creation.
- Bind.
- Listen.
- Accept.
- Connect.
- Send.
- Receive.
- Shutdown.
- Close.

Network access should be controlled through process permissions and service policies.

## 13.4 Network services

Provide user-space services for:

- DHCP configuration.
- DNS resolution.
- Network interface management.
- Connection monitoring.
- HTTP client functionality.
- HTTP server functionality.
- Firewall configuration.

# 14. Graphics Architecture

The graphics system should be independent of the desktop shell.

It should provide drawing and display services that can be reused by applications.

## 14.1 Graphics backend

Initial graphics backend:

- Framebuffer-based rendering.
- 32-bit pixel format.
- Software rendering.
- Double buffering.
- Backbuffer management.
- Surface allocation.
- Alpha blending.
- Rectangle and line drawing.
- Gradient rendering.
- Image rendering.
- Font rendering.
- Damage tracking.

The default development resolution may be 1024×768, with support for other detected resolutions.

## 14.2 Graphics API

Provide an internal graphics API with operations such as:

```text
create_surface()
destroy_surface()
draw_pixel()
draw_line()
draw_rectangle()
fill_rectangle()
draw_image()
draw_text()
blend_surface()
present_surface()
```

The API should define coordinate systems, pixel formats, clipping behaviour and memory ownership.

## 14.3 Compositor

The compositor should run in user space.

Its responsibilities should include:

- Window surface management.
- Surface composition.
- Alpha blending.
- Window visibility.
- Damage tracking.
- Display updates.
- Cursor composition.
- Screen scaling.
- Multi-monitor support when available.

Applications should submit drawing surfaces rather than directly modifying the display framebuffer.

## 14.4 Future GPU acceleration

Keep the graphics architecture ready for hardware acceleration.

Potential future components:

- GPU device discovery.
- Graphics command submission.
- GPU memory management.
- Hardware-accelerated composition.
- Texture management.
- Synchronization.
- Display synchronization.

Do not make the initial desktop dependent on GPU acceleration. Software rendering should remain a usable fallback.

# 15. Desktop Environment

The MyOS Desktop should provide a complete graphical user experience.

Its design should have an independent visual identity rather than copying the exact interface of another operating system.

## 15.1 Desktop components

```text
+------------------------------------------------------+
|                     Status Bar                       |
| Logo | Applications | System Status | Clock | User   |
+------------------------------------------------------+
|                                                      |
|                                                      |
|                   Desktop Area                       |
|                                                      |
|             Windows and Applications                 |
|                                                      |
|                                                      |
|                                                      |
+------------------------------------------------------+
|                    Application Dock                  |
+------------------------------------------------------+
```

Core components:

- Desktop shell.
- Window manager.
- Compositor.
- Application launcher.
- Taskbar or dock.
- System tray.
- Notification center.
- Wallpaper manager.
- Desktop icons.
- Login screen.
- Lock screen.
- Settings interface.

## 15.2 Window manager

The window manager should support:

- Window creation.
- Window destruction.
- Window positioning.
- Window resizing.
- Window focus.
- Z-order management.
- Minimize.
- Maximize.
- Restore.
- Full-screen mode.
- Window snapping.
- Keyboard navigation.
- Multi-window operation.

Applications should communicate with the window manager through a documented window-management protocol.

## 15.3 Visual design

The default MyOS appearance should use a modern desktop style.

Design characteristics:

- Dark and light themes.
- Acrylic or translucent surfaces.
- Controlled blur.
- Rounded window corners.
- Consistent typography.
- Clear iconography.
- Subtle shadows.
- Smooth transitions.
- Consistent spacing.
- High-contrast accessibility options.

Visual effects should be optional and configurable. The interface must remain usable when effects are disabled.

## 15.4 Display scaling

Support:

- 96 DPI.
- 120 DPI.
- 144 DPI.
- Configurable interface scaling.
- Font scaling.
- Application scaling.
- Resolution changes.

Applications should use logical display coordinates rather than assuming a fixed physical pixel density.

# 16. Desktop Services

Desktop functionality should be divided into separate user-space services.

Suggested services:

| Service | Responsibility |
|---|---|
| Display service | Display configuration |
| Compositor | Surface composition |
| Window manager | Window lifecycle and placement |
| Input service | Keyboard and mouse events |
| Audio service | Audio routing and mixing |
| Network service | Network configuration |
| Notification service | System notifications |
| Power service | Power and battery management |
| Login manager | Authentication and sessions |
| Settings service | System configuration |
| File service | File operations |
| Clipboard service | Clipboard management |

A native service manager should supervise these components.

If a desktop service crashes, the service manager should record the failure and attempt a controlled restart when appropriate.

The failure of the compositor should not automatically require a kernel restart.

# 17. Application Platform

MyOS should provide a consistent native application environment.

## 17.1 Native application API

Provide APIs for:

- Windows.
- Graphics.
- Input.
- Filesystem access.
- Networking.
- Audio.
- Notifications.
- Clipboard.
- Configuration.
- Process management.
- IPC.

The application API should be independent of the internal kernel implementation.

## 17.2 Application lifecycle

Applications should support:

- Installation.
- Launch.
- Execution.
- Window creation.
- Resource access.
- Background operation.
- Termination.
- Crash reporting.
- Uninstallation.

Applications should not receive unrestricted access to system resources.

## 17.3 Native applications

The initial application collection may include:

| Application | Function |
|---|---|
| MyOS Terminal | Command-line interface |
| MyOS Explorer | File management |
| MyOS Settings | System configuration |
| MyOS Calculator | Mathematical operations |
| MyOS Text Editor | Text editing |
| MyOS Browser | Web browsing |
| MyOS Calendar | Calendar management |
| MyOS Music | Audio playback |
| MyOS System Monitor | Resource monitoring |
| MyOS Task Manager | Process management |
| MyOS Archive Manager | Archive operations |
| MyOS Image Viewer | Image viewing |

Each application should use the native application API and follow consistent UI guidelines.

# 18. Language and Runtime Support

MyOS should have a native development environment while supporting additional programming languages through optional runtimes.

Suggested language roles:

| Language | Intended use |
|---|---|
| C | Low-level kernel and hardware interfaces |
| Assembly | Bootloader and CPU-specific operations |
| Rust | Memory-safe kernel components and native services |
| Go/TinyGo | Selected user-space applications and services |
| Java | Optional managed application runtime |
| MicroPython | Scripting and automation |
| MyLang | Future native language and toolchain |

These language environments should not all be mandatory components of the base installation.

## 18.1 MyOS SDK

The SDK should provide:

- System headers.
- Native libraries.
- API documentation.
- Application templates.
- Compiler integration.
- Linker configuration.
- Debugging tools.
- Build tools.
- Example applications.

## 18.2 Future MyLang

A future MyOS-native language should have a defined development plan.

Its toolchain may include:

```text
MyLang Source
      |
      v
Lexer
      |
      v
Parser
      |
      v
Abstract Syntax Tree
      |
      v
Semantic Analysis
      |
      v
Intermediate Representation
      |
      v
Code Generator
      |
      v
Object Files
      |
      v
Linker
      |
      v
Executable
```

The language should have a documented type system, memory model, module system, error handling model and ABI integration.

# 19. Security Architecture

Security should be enforced across the kernel, services, applications and storage layers.

## 19.1 User accounts

Support:

- User IDs.
- Group IDs.
- Password authentication.
- Account permissions.
- Session management.
- User directories.
- Account locking.
- Password change functionality.

The system should distinguish normal users from administrative users.

## 19.2 Process isolation

Each user process should have:

- Its own virtual address space.
- Restricted access to kernel memory.
- A separate file descriptor table.
- Controlled access to devices.
- Controlled IPC permissions.
- Defined execution permissions.

## 19.3 Access control

Implement:

- File ownership.
- File permissions.
- Directory permissions.
- Device permissions.
- Service permissions.
- IPC permissions.
- Administrative access control.

A capability-based permission model can be introduced for sensitive resources.

## 19.4 Security protections

Support hardware and software security controls where available:

- NX.
- SMEP.
- SMAP.
- Kernel/user memory separation.
- Stack protection.
- Address-space randomisation.
- Input validation.
- System call validation.
- Secure authentication.
- Restricted device access.
- Safe module loading.

## 19.5 Application security

Applications should use explicit permissions for sensitive operations.

Examples:

- Camera access.
- Microphone access.
- Network access.
- User files.
- System configuration.
- Device access.

Applications should not be able to modify kernel memory or access arbitrary devices.

# 20. Process Supervision and System Services

A native service manager should control the lifecycle of user-space services.

It should provide:

- Service registration.
- Service startup.
- Dependency management.
- Shutdown ordering.
- Restart policies.
- Crash reporting.
- Service status.
- Logging.
- Resource monitoring.

Services should define their startup dependencies.

For example:

```text
Kernel
  |
  v
Init Process
  |
  v
Service Manager
  |
  +---- Storage Service
  |
  +---- Device Service
  |
  +---- Network Service
  |
  +---- Login Manager
           |
           v
      User Session
           |
           +---- Compositor
           |
           +---- Window Manager
           |
           +---- Desktop Shell
           |
           +---- Applications
```

The service manager should distinguish between critical system services and optional desktop services.

# 21. System Configuration and Persistence

MyOS should maintain configuration and user data across reboots.

Configuration should be stored in documented formats with clear ownership and access rules.

Required configuration areas:

- Display.
- Keyboard.
- Mouse.
- Network.
- Audio.
- Power.
- Themes.
- Desktop layout.
- User preferences.
- Installed applications.
- Service configuration.

Configuration changes should be validated before being applied.

The system should support safe defaults and recovery from invalid configuration.

# 22. Power Management

Implement power management through ACPI and hardware-specific interfaces.

Required functionality:

- Shutdown.
- Restart.
- Suspend.
- Resume.
- Idle CPU management.
- Display power management.
- Battery status.
- Power profiles.
- Thermal monitoring where supported.

The system should distinguish between a requested shutdown, an emergency shutdown and a kernel panic.

# 23. System Diagnostics and Logging

MyOS should have a central logging system.

Log categories should include:

- Kernel.
- Boot.
- Memory.
- Scheduler.
- Drivers.
- Storage.
- Networking.
- Services.
- Authentication.
- Desktop.
- Applications.

Each log entry should contain an appropriate timestamp, severity, source and message.

Provide diagnostic utilities for:

- CPU information.
- Memory usage.
- Process information.
- Storage devices.
- Mounted filesystems.
- Network interfaces.
- Driver status.
- Service status.
- System uptime.
- Kernel version.

A kernel panic should preserve enough information to support debugging.

# 24. Command-Line Environment

The command-line interface should remain available independently of the graphical desktop.

The shell should support:

- Command execution.
- Arguments.
- Environment variables.
- Pipes.
- Redirection.
- Background processes.
- Job control.
- Command history.
- Built-in commands.
- Script execution.

Suggested native commands:

```text
help
clear
ls
cd
pwd
mkdir
rmdir
cp
mv
rm
cat
echo
find
ps
kill
top
free
mount
umount
disk
network
ip
ping
service
systemctl
pkg
reboot
shutdown
```

Command names can be finalised as part of the MyOS shell specification. Commands should have consistent arguments, exit codes and error messages.

# 25. Package Management

MyOS should have a native package manager named `pkg`.

The package manager should support:

- Package installation.
- Package removal.
- Package updates.
- Package search.
- Package metadata.
- Dependency resolution.
- Version management.
- Package verification.
- Repository configuration.
- Installation logs.

A package manifest should describe:

- Package name.
- Version.
- Architecture.
- Dependencies.
- Files.
- Installation scripts, if supported.
- Permissions.
- Description.
- Publisher.
- Integrity information.

Package installation should be transactional where possible. An interrupted installation should not leave the system in an undefined state.

# 26. Installation and Recovery

MyOS should have a graphical installer and a command-line installation mode.

The installer should support:

- Hardware detection.
- Disk identification.
- GPT partitioning.
- EFI System Partition setup.
- Bootloader installation.
- Filesystem creation.
- User creation.
- Timezone configuration.
- Keyboard configuration.
- Installation logs.

Provide a recovery environment capable of:

- Mounting installed filesystems.
- Inspecting system logs.
- Repairing boot configuration.
- Checking filesystem consistency.
- Resetting user configuration.
- Restoring a previous system configuration where backups exist.

The installer must clearly distinguish the selected target disk from other attached disks. Destructive operations must require explicit confirmation.

# 27. Development Environment

The MyOS development environment should support reproducible builds and debugging.

Suggested repository layout:

```text
MyOS/
├── boot/
│   ├── bios/
│   └── uefi/
│
├── kernel/
│   ├── arch/
│   │   └── x86_64/
│   ├── cpu/
│   ├── memory/
│   ├── process/
│   ├── scheduler/
│   ├── interrupts/
│   ├── syscall/
│   ├── ipc/
│   ├── security/
│   ├── vfs/
│   └── modules/
│
├── hal/
│
├── drivers/
│   ├── display/
│   ├── storage/
│   ├── network/
│   ├── input/
│   ├── audio/
│   ├── usb/
│   └── pci/
│
├── libraries/
│   ├── libc/
│   ├── graphics/
│   └── system/
│
├── services/
│   ├── init/
│   ├── service-manager/
│   ├── login/
│   ├── network/
│   ├── audio/
│   └── storage/
│
├── desktop/
│   ├── compositor/
│   ├── window-manager/
│   ├── shell/
│   ├── launcher/
│   ├── notifications/
│   └── settings/
│
├── applications/
│
├── runtimes/
│
├── sdk/
│
├── tools/
│   ├── image-builder/
│   ├── filesystem/
│   ├── debugger/
│   └── packaging/
│
├── tests/
│   ├── kernel/
│   ├── memory/
│   ├── process/
│   ├── storage/
│   ├── network/
│   ├── graphics/
│   └── applications/
│
├── documentation/
│
├── scripts/
│
└── build/
```

The repository should separate source code, generated files, build outputs, disk images and test artifacts.

# 28. Testing and Validation

Every subsystem should have explicit acceptance tests.

## 28.1 Boot testing

Validate:

- BIOS boot.
- UEFI boot.
- Kernel loading.
- Boot parameter transfer.
- Memory map handling.
- Boot failure reporting.
- Recovery boot.

## 28.2 Kernel testing

Validate:

- Interrupt handling.
- Page faults.
- System calls.
- Memory allocation.
- Process creation.
- Process termination.
- Context switching.
- Scheduler behaviour.
- Kernel panic reporting.

## 28.3 Memory testing

Validate:

- Physical page allocation.
- Physical page release.
- Virtual mapping.
- Page permission enforcement.
- Invalid pointer handling.
- Address-space isolation.
- Memory exhaustion behaviour.
- Heap integrity.

## 28.4 Process testing

Validate:

- Multiple processes.
- Multiple threads.
- Process isolation.
- Thread synchronization.
- Process termination.
- Application crashes.
- Invalid system calls.
- Resource cleanup.

## 28.5 Storage testing

Validate:

- File creation.
- File reading and writing.
- Directory operations.
- Filesystem mounting.
- Filesystem unmounting.
- Large-file handling.
- Disk-full behaviour.
- Interrupted writes.
- Recovery after unexpected shutdown.

## 28.6 Network testing

Validate:

- Network interface detection.
- DHCP.
- DNS.
- ICMP.
- TCP connections.
- UDP communication.
- Socket isolation.
- Network failure handling.

## 28.7 Graphics testing

Validate:

- Framebuffer initialisation.
- Resolution changes.
- Surface allocation.
- Alpha blending.
- Window movement.
- Window resizing.
- Multi-window rendering.
- Cursor movement.
- Application rendering.
- Compositor restart.

## 28.8 Desktop testing

Validate:

- Login and logout.
- Application launching.
- Window focus.
- Task switching.
- Notifications.
- Desktop settings.
- Theme switching.
- Display scaling.
- Application crashes.
- Desktop service crashes.

## 28.9 Performance measurement

Record measurable values rather than relying on visual impressions.

Useful measurements include:

- Firmware-to-kernel handoff time.
- Kernel initialisation time.
- Time to login screen.
- Time to usable desktop.
- Idle RAM consumption.
- Idle CPU usage.
- Context-switch overhead.
- System call latency.
- Filesystem throughput.
- Network throughput.
- Frame presentation time.
- Application startup time.

Performance results should include hardware specifications, build configuration, test conditions and repeated measurements.

# 29. Virtual Machine and Hardware Compatibility

QEMU should be used as the primary development and regression-testing environment.

Test configurations should include:

- BIOS boot.
- UEFI boot.
- Multiple CPU cores.
- Different RAM sizes.
- VirtIO storage.
- VirtIO networking.
- BGA or compatible display.
- Keyboard and mouse.
- Disk image installation.
- Reboot and recovery.

Physical hardware testing should be performed separately.

Maintain a hardware compatibility document containing:

- Device model.
- Vendor ID.
- Device ID.
- Driver used.
- Supported functionality.
- Known limitations.
- Test results.

A driver should only be marked supported after actual hardware or representative virtual hardware testing.

# 30. System Editions

MyOS should provide two editions using the same kernel and system ABI.

## MyOS Core

A lightweight operating system environment containing:

- Kernel.
- Bootloader.
- Essential drivers.
- Memory management.
- Process management.
- VFS.
- Command-line shell.
- Core system services.
- Basic networking.
- Diagnostic tools.

## MyOS Desktop

A full desktop installation containing:

- MyOS Core.
- Compositor.
- Window manager.
- Desktop shell.
- Login manager.
- Native applications.
- Desktop services.
- Graphics libraries.
- Optional language runtimes.
- Package manager.
- Settings and configuration tools.

Both editions should share the same system call interface, filesystem conventions and application ABI.

# 31. Documentation Requirements

Maintain separate documentation for each major subsystem.

Suggested documents:

```text
documentation/
├── architecture.md
├── boot-process.md
├── kernel-design.md
├── memory-management.md
├── process-management.md
├── scheduler.md
├── syscall-abi.md
├── ipc.md
├── security-model.md
├── driver-framework.md
├── filesystem.md
├── networking.md
├── graphics-architecture.md
├── compositor.md
├── window-manager.md
├── desktop-design.md
├── application-api.md
├── sdk.md
├── package-manager.md
├── installation.md
├── recovery.md
├── testing.md
└── hardware-compatibility.md
```

Each document should describe:

- Purpose.
- Architecture.
- Internal components.
- Public interfaces.
- Data structures.
- Dependencies.
- Error handling.
- Security requirements.
- Testing procedure.
- Known limitations.

# 32. Engineering Rules

The following rules should apply across the MyOS codebase.

1. Keep kernel and user-space responsibilities separate.
2. Do not put desktop functionality inside the kernel.
3. Use documented interfaces between subsystems.
4. Validate every user-space request crossing into the kernel.
5. Keep hardware-specific code behind driver and HAL interfaces.
6. Avoid unnecessary dependencies between unrelated components.
7. Use consistent error codes and logging.
8. Document memory ownership and resource lifetimes.
9. Test failure conditions, not only successful execution.
10. Do not advertise a feature as complete until it passes its acceptance tests.
11. Keep optional runtimes outside the minimal installation.
12. Preserve ABI compatibility or explicitly version breaking changes.
13. Maintain reproducible build configurations.
14. Keep diagnostic and recovery mechanisms available independently of the desktop.
15. Record known limitations rather than hiding incomplete functionality.

# 33. Definition of a Complete MyOS System

MyOS should be considered a complete general-purpose desktop operating system when it can independently:

- Boot on supported BIOS and UEFI systems.
- Initialise its kernel and hardware interfaces.
- Manage memory safely.
- Execute isolated user-space processes.
- Schedule multiple processes and threads.
- Handle application failures without crashing the kernel.
- Read and write persistent files.
- Manage user accounts and permissions.
- Connect to networks.
- Run independent system services.
- Display and manage multiple application windows.
- Recover from desktop service failures.
- Install and remove applications.
- Preserve user settings and files across reboots.
- Provide system diagnostics and recovery.
- Build and execute native applications through its SDK.

The operating system should be evaluated through repeatable tests on both virtual machines and supported physical hardware.

---

## Final Project Definition

**MyOS is an independent x86_64 desktop operating system built around a modular monolithic kernel, isolated user-space applications, native system services, a custom graphics and window-management stack, persistent storage, networking and a native application development platform.**

Its objective is to provide a complete, maintainable and extensible computing environment with its own system architecture and software ecosystem.
