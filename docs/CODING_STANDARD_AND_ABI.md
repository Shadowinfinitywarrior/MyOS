# Coding Standard and ABI

## Code Style

### Naming Conventions
- **Files:** snake_case.c, snake_case.h
- **Functions:** snake_case()
- **Types:** snake_case_t (or just snake_case for structs)
- **Constants:** UPPER_SNAKE_CASE
- **Variables:** snake_case
- **Macros:** UPPER_SNAKE_CASE

### Function Declarations
```c
/* Good */
int foo_init(void);
void bar_process(bar_t *ctx, const char *input);

/* Avoid */
int fooInit();  // inconsistent naming
void bar_process(bar_t *ctx, char *input);  // missing const
```

### Header Guards
```c
#ifndef FOO_H
#define FOO_H
// declarations
#endif
```

## ABI Requirements

### Struct Layout
- Use explicit padding for cross-platform compatibility
- Align members to natural boundaries
- Never change struct field order after release

### Calling Conventions
- x86-64: System V ABI
- All public kernel interfaces use `cdecl` convention

### Memory Layout
- Kernel code: high half (0xffffffff80000000+)
- Userspace: low half (0x00000000-0x7fffffff)

## Build Requirements

### Compiler Flags
- `-ffreestanding` - no standard library
- `-fno-builtin` - no built-in functions
- `-nostdlib` - no standard library linking
- `-Wall -Wextra -Werror` - strict warnings

### Linker Script
- Uses `scripts/linker.ld` for kernel
- Fixed entry point at `0xffffffff80000000`

## Documentation Files to Keep

- `AGENTS.md` - Agent rules and workflows
- `docs/CODING_STANDARD_AND_ABI.md` - This document
- Any other documentation that describes project conventions or requirements