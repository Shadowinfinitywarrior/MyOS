# MyOS FFI Contract & Cross-Language Boundary Specification

## Overview
This specification formally defines the Foreign Function Interface (FFI) and cross-language boundaries between C (kernel core & drivers), Rust (GUI core & window manager), Go/TinyGo (desktop shell), Java (GraalVM AOT apps), and userspace ELF binaries.

## Architectural Boundary Invariants (Aspirational vs Actual)

### Invariant Status (Last Updated: 2026-11-16)

| # | Invariant | Status | Notes |
|---|-----------|--------|-------|
| 1 | ABI Conventions (System V AMD64) | ✅ PASS | All FFI uses `extern "C"` |
| 2 | Memory Layout (`#[repr(C)]`, etc.) | ✅ PASS | window_t aligned (120 bytes); surface_t mismatch documented (no direct crossing) |
| 3 | Boundary Crossing (SYSCALL/SYSRET) | ✅ PASS | Syscall table is clean |
| 4 | Ownership & Pointers (no cross-boundary pointers) | ✅ PASS | sys_gui_create_surface now uses opaque handles; sys_gui_get_window removed; sys_gui_set_framebuffer validates user pointer |
| 5 | Exception Safety | ✅ PASS | No C++ exceptions across boundary |
| 6 | Concurrency (Go scheduler) | ✅ PASS | Go not currently spawned |
| 7 | Rust in Kernel (no_std) | ✅ PASS | Rust GUI compiled with `#![no_std]` |
| 8 | Header Synchronization | ✅ PASS | Headers synchronized; test_ffi_kernel.c built as smoke test |

### Detailed Invariant Definitions

1. **ABI Conventions**: All cross-language functions adhere strictly to the System V AMD64 ABI (`extern "C"`).
2. **Memory Layout**: Cross-language structs must be declared `#[repr(C)]` in Rust, `__attribute__((packed))` or standard C alignment in C/C++, and cgo-compatible in Go.
3. **Boundary Crossing**: Ring 0 / Ring 3 boundary is strictly crossed via `SYSCALL` / `SYSRET` with versioned ABI validation.
4. **Ownership & Pointers**:
   - Memory ownership transfers ONLY at syscall boundaries.
   - The kernel never holds pointers to userspace memory across syscall return.
   - Userspace never holds or dereferences pointers to kernel memory.
   - Opaque handles (`uint64_t`) are used for all cross-boundary object references (windows, surfaces, IPC channels).
5. **Exception Safety**: No C++ or language runtime exceptions across the C boundary.
6. **Concurrency**: Go userspace uses `-scheduler=none` and does not interleave preemptive goroutines across blocking kernel calls without synchronization.
7. **Rust in Kernel**: Any Rust kernel components must be compiled `#![no_std]` without panics, unwinding, or uncontrolled allocations.
8. **Header Synchronization**: All FFI functions are declared in `include/rust_gui.h` and Rust `ffi.rs` with byte-identical signatures.

## Language Boundary Status

### C ↔ Rust (GUI System)

**Status**: ✅ PASS - All critical issues resolved

**Struct Layout**:
- `window_t` (120 bytes): ✅ ALIGNED - C and Rust layouts match with explicit padding; layout assert in Rust: `const _: [u8; 120] = [0; size_of::<Window>()]`
- `surface_t`: ⚠️ DOCUMENTED MISMATCH - C version includes damage tracking (536 bytes), Rust version is minimal (24 bytes). No direct struct crossing; syscalls use IDs. This is intentional.

**Color Convention**:
- ✅ FIXED - Both now use ARGB format (alpha in top byte). C `RGB(r,g,b)` sets alpha=255, `RGBA(r,g,b,a)` respects alpha parameter.

**Pointer/Handle System**:
- ✅ FIXED - `sys_gui_create_surface` now returns opaque handle (index into kernel registry) instead of raw pointer
- ✅ FIXED - `sys_gui_get_window` REMOVED (violated invariant 4; no kernel callers existed). Use `sys_gui_get_window_rect` for window properties.
- ✅ FIXED - `sys_gui_set_framebuffer` validates user pointer range (security fix applied)

**Testing**:
- ✅ ADDED - `gui/rust/test_ffi_kernel.c` built as in-kernel smoke test, called during init_phase8
- ✅ VERIFIED - Window struct layout verified at runtime

### Java / GraalVM

**Status**: ✅ REMOVED - Dead code archived

**Action Taken**: `gui/java_binding.c` moved to `dead_code/` directory and removed from `GUI_SRCS` in Makefile.

**Reasons**:
- JNI symbol naming mismatch (no `Java_` prefix, no class qualification)
- Functions lacked JNI-required `JNIEnv*` and `jclass` parameters
- Impossible execution model (do_syscall in ring 0 would fault)
- No actual Java apps were being built or spawned

**Future**: If Java support is desired, regenerate JNI bindings with correct symbol names and proper signatures.

### Go / TinyGo

**Status**: ✅ CLEAN - Not currently active

**State**: Syscall numbers match kernel table, but spawn is commented out in `init_phase8.c`. No incompatibility found, but the system is dormant.

### MyLang

**Status**: ⚠️ DOCUMENTED - No FFI surface

**State**: 14-opcode stack VM with no extern/FFI declarations. Documentation corrected to use x86_64 toolchain (not i686-elf-gcc) since MyOS is x86_64.

**Known Issues**:
- Host build fails due to kernel header includes
- MyLang compose is a stub
- Not mentioned in FFI specification (intentional - no cross-language boundary)

### MicroPython

**Status**: ❌ DISABLED - Built but never linked

**Action Taken**: `user_python_embed.o` removed from kernel link line. `libpymyos.a` still builds but is not linked.

**Reasons**:
- Calls kernel/driver symbols directly (keyboard_getchar, timer_get_ticks) that wouldn't resolve in userspace
- No spawn code exists in init_phase8.c
- Would require proper syscall layer to work

**Future**: To enable, add syscall wrappers for driver symbols and wire up spawn mechanism.

### user/terminal.c and user/browser.c

**Status**: ⚠️ DOCUMENTED - Not built in userspace

**Action Taken**:
- Fixed `wm_color_blend` calls by adding local `alpha_blend` helper function
- Removed kernel header includes (framebuffer.h, keyboard.h, etc.) that can't link in userspace
- Added documentation explaining the files are not built (excluded from USER_PROGS)

**Reasons**: These files were written for kernel-space builds but included in user/ directory. To enable userspace builds, replace all kernel driver calls with syscalls.

### user/js.c

**Status**: ✅ REMOVED - Stub archived

**Action Taken**: `user/js.c` moved to `dead_code/` directory.

**Reasons**: 5-line stub that only printed "JavaScript interpreter (stub)". Not in Makefile, no implementation exists.

**Future**: If JavaScript support is desired, integrate a JS engine (e.g., QuickJS, duktape) with proper syscall layer.

### NetSurf imgcompat Shims

**Status**: ✅ DOCUMENTED - Minor residual risks

**State**: Well-documented shims with self-aware comments. Known issues:
- bool width mismatch (1-byte `_Bool` in NS vs 4-byte enum in kernel) - documented as safe due to separate include paths
- Kernel's `include/stdint.h` now conforming (fixed: added 64-bit types and C99 limit macros)

**Note**: Safe today because NS TUs compile with dedicated include paths that exclude kernel headers. Added documentation in `imgcompat/include/stdbool.h` explaining the bool width mismatch and why it's safe.

## Type System

### Standard Types

| Type | C Definition | Rust Equivalent | Notes |
|------|--------------|-----------------|-------|
| uint8_t | `unsigned char` | `u8` | |
| uint16_t | `unsigned short` | `u16` | |
| uint32_t | `unsigned int` | `u32` | |
| uint64_t | `unsigned long long` | `u64` | |
| int32_t | `signed int` | `i32` | |
| int64_t | `signed long long` | `i64` | |
| size_t | `uint64_t` | `usize` | |
| uintptr_t | `uint64_t` | `usize` | |

### Color Type

- **Format**: ARGB (alpha in top byte: 0xAARRGGBB)
- **C**: `color_t` (uint32_t), `RGB(r,g,b)` sets alpha=255, `RGBA(r,g,b,a)` respects alpha
- **Rust**: `Color(u32)`, `from_rgb` sets alpha=255, `from_argb` for full control

### Rectangle Type

- **C**: `rect_t` struct { x, y, w, h } (all int32_t)
- **Rust**: `Rect` struct { x, y, w, h } (all i32)
- **Status**: ✅ MATCHES

## Syscall ABI

### Calling Convention

- System V AMD64 ABI
- Registers: rdi (a1), rsi (a2), rdx (a3), r10 (a4), r8 (a5), r9 (a6)
- Return: rax
- Clobbers: rcx, r11

### Syscall Table

- Total syscalls: 83 (NUM_SYSCALLS=256)
- No duplicate numbers
- GUI syscalls: SYS_GUI_* (40-60 range)
- All registered in `kernel/syscall.c`

### Security Notes

- `sys_gui_set_framebuffer`: Now validates pointer is in user space range (USER_ADDR_MIN to USER_ADDR_MAX)
- `sys_gui_push_key_event` / `sys_gui_push_mouse_event`: Allow any process to spoof input (documented limitation)
- TODO: Add process permission checks for input event syscalls

## Verification

### Build-Time Checks

- Rust: `const _: [u8; 120] = [0; size_of::<Window>()]` ensures window_t layout matches
- C: Padding in `window_t` struct ensures 120-byte alignment
- ✅ ADDED: `gui/rust/test_ffi_kernel.c` built and called during init_phase8

### Runtime Checks

- User pointer validation via `in_user_range()` for framebuffer syscalls
- Process checks in most syscalls (process_get_current())
- ✅ ADDED: Runtime FFI test verifies window struct layout and basic operations

### TODO: Add Test Infrastructure

- ✅ DONE: Build `gui/rust/test_ffi_kernel.c` as in-kernel smoke test
- TODO: Add automated layout verification for all FFI structs
- TODO: Add syscall parameter validation tests
- TODO: Add process permission checks for input event syscalls (sys_gui_push_key_event/push_mouse_event)
