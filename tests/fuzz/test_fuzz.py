#!/usr/bin/env python3
import glob
import os
import sys

failures = []

def check_elf64(path):
    try:
        with open(path, 'rb') as f:
            ident = f.read(20)
    except OSError as exc:
        failures.append(f'{path}: unreadable ({exc})')
        return
    if len(ident) < 20 or ident[:4] != b'\x7fELF':
        failures.append(f'{path}: missing ELF magic')
    elif ident[4] != 2 or ident[5] != 1:
        failures.append(f'{path}: not ELF64 little-endian')
    elif int.from_bytes(ident[18:20], 'little') != 62:
        failures.append(f'{path}: not EM_X86_64')

for path in ['build/kernel.elf', 'build/efi/boot.pe'] + glob.glob('build/user/*.elf'):
    if path.endswith('.pe'):
        continue
    if os.path.exists(path):
        check_elf64(path)
    else:
        failures.append(f'{path}: missing')

for path in glob.glob('scripts/*.ld'):
    text = open(path, 'r', errors='ignore').read()
    if 'OUTPUT_FORMAT(elf32' in text:
        failures.append(f'{path}: contains ELF32 output format')

makefile = open('Makefile', 'r', errors='ignore').read()
if '-m32' in makefile:
    failures.append('Makefile: contains -m32')

for path in glob.glob('kernel/*.asm') + glob.glob('boot/*.asm') + glob.glob('user/*.asm'):
    text = open(path, 'r', errors='ignore').read()
    if 'int 0x80' in text:
        failures.append(f'{path}: contains int 0x80')

if failures:
    print('FUZZ FAIL')
    for item in failures:
        print(' -', item)
    sys.exit(1)

print('FUZZ passed: no ELF32/-m32/int 0x80 artifacts in active build')
