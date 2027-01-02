#!/usr/bin/env bash
# Builds MyOS Ring 3 Browser Worker ELF (QuickJS + stb_image + DOM bridge).
# Strictly user-space (elf64-x86-64 freestanding) — NEVER linked into kernel.bin.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

mkdir -p build/user/qjs

CFLAGS="-ffreestanding -fno-builtin -fno-stack-protector -nostdlib -nostdinc \
-m64 -mno-red-zone -fno-pie -fcf-protection=none -O2 \
-Iuser/browser_shim/include -Ithird_party/quickjs -include alloca.h \
-DCONFIG_VERSION=\"myos\" -DCONFIG_BIGNUM=0"

nasm -f elf64 user/browser_shim/setjmp.asm -o build/user/qjs/setjmp.o
gcc $CFLAGS -c user/browser_shim/browser_shim.c -o build/user/qjs/browser_shim.o
gcc $CFLAGS -c user/browser_worker_img.c -o build/user/qjs/stb_image_myos.o
gcc $CFLAGS -c third_party/quickjs/cutils.c -o build/user/qjs/cutils.o
gcc $CFLAGS -c third_party/quickjs/dtoa.c -o build/user/qjs/dtoa.o
gcc $CFLAGS -c third_party/quickjs/libregexp.c -o build/user/qjs/libregexp.o
gcc $CFLAGS -c third_party/quickjs/libunicode.c -o build/user/qjs/libunicode.o
gcc $CFLAGS -c third_party/quickjs/quickjs.c -o build/user/qjs/quickjs.o
ar rcs build/user/quickjs_myos.a \
    build/user/qjs/quickjs.o build/user/qjs/libregexp.o \
    build/user/qjs/libunicode.o build/user/qjs/cutils.o build/user/qjs/dtoa.o

gcc $CFLAGS -c user/browser_worker.c -o build/user/qjs/browser_worker.o
ld -m elf_x86_64 -T scripts/linker_user64.ld -nostdlib \
    -o build/user/browser_worker.elf \
    build/user/crt0.o \
    build/user/qjs/browser_worker.o \
    build/user/qjs/stb_image_myos.o \
    build/user/qjs/browser_shim.o \
    build/user/qjs/setjmp.o \
    build/user/quickjs_myos.a

echo "[OK] Built build/user/browser_worker.elf ($(stat -c %s build/user/browser_worker.elf) bytes)"
