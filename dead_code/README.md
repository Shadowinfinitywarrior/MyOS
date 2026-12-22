# Dead Code Archive

This directory contains code that was removed from the build but kept for reference.

## java_binding.c

**Original Location**: `gui/java_binding.c`

**Reason for Removal**:
- JNI symbol naming mismatch (no `Java_` prefix, no class qualification)
- Functions lacked JNI-required `JNIEnv*` and `jclass` parameters
- Impossible execution model (do_syscall in ring 0 would cause #GP/#UC fault)
- No actual Java apps were being built or spawned
- Violated FFI.md invariant 4 (returned raw kernel pointers to userspace)

**Status**: Moved here on 2026-11-16 as part of FFI boundary cleanup.

**Future**: If Java support is desired, regenerate JNI bindings with:
- Correct symbol names: `Java_myos_binding_NativeGUI_*`
- Proper JNI signatures with `JNIEnv*` and `jclass` parameters
- User-space execution model (not compiled into kernel)
- Opaque handles instead of raw pointers

## js.c

**Original Location**: `user/js.c`

**Reason for Removal**:
- 5-line stub that only printed "JavaScript interpreter (stub)"
- Not in Makefile USER_PROGS (never built)
- No JavaScript implementation exists

**Status**: Moved here on 2026-11-16 as part of cleanup.

**Future**: If JavaScript support is desired, integrate a JS engine (e.g., QuickJS, duktape) with proper syscall layer.
