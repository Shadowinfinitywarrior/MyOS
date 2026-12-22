#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."

for f in build/kernel.elf build/efi/boot.pe build/myos.img; do
    [ -f "$f" ] || { echo "QA FAIL: missing $f" >&2; exit 1; }
done

file build/kernel.elf | grep -q 'ELF 64-bit LSB executable, x86-64' || { echo "QA FAIL: kernel is not ELF64" >&2; exit 1; }
file build/efi/boot.pe | grep -q 'PE32+ executable.*x86-64' || { echo "QA FAIL: EFI app is not PE32+ x86-64" >&2; exit 1; }

for f in build/user/*.elf; do
    file "$f" | grep -q 'ELF 64-bit LSB executable, x86-64' || { echo "QA FAIL: $f is not ELF64" >&2; exit 1; }
done

sig=$(dd if=build/myos.img bs=1 skip=510 count=2 2>/dev/null | od -An -tx1 | tr -d ' \n')
[ "$sig" = "55aa" ] || { echo "QA FAIL: bad boot signature $sig" >&2; exit 1; }

if grep -RIn 'OUTPUT_FORMAT(elf32' scripts >/dev/null 2>&1; then
    echo "QA FAIL: ELF32 linker script remains" >&2
    exit 1
fi
if grep -n -- '-m32' Makefile >/dev/null 2>&1; then
    echo "QA FAIL: -m32 remains in Makefile" >&2
    exit 1
fi

echo "QA passed: kernel/user ELF64, EFI PE32+, boot image signature OK"
