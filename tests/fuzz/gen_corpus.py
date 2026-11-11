#!/usr/bin/env python3

import argparse
import shutil
import struct
from pathlib import Path

ELF_HEADER = struct.Struct("<16sHHIQQQIHHHHHH")
ELF_PHDR = struct.Struct("<IIQQQQQQ")
JBD2_MAGIC = 0xC03B3998
JBD2_DESCRIPTOR = 1
JBD2_COMMIT = 2
JBD2_SUPERBLOCK = 4
EXT2_MAGIC = 0xEF53


def write_seed(directory, name, data):
    (directory / name).write_bytes(data)


def elf_header(ident=None, machine=62, entry=0x400000, phoff=64,
               phentsize=56, phnum=1):
    if ident is None:
        ident = b"\x7fELF\x02\x01\x01" + b"\x00" * 9
    return ELF_HEADER.pack(
        ident, 2, machine, 1, entry, phoff, 0, 0, 64,
        phentsize, phnum, 0, 0, 0,
    )


def elf64_image(ident=None, machine=62, phnum=1, phentsize=56, phoff=64,
                payload=b"myos-fuzz-payload", vaddr=0x400000,
                filesz=None, memsz=None, p_offset=None, two_segments=False):
    if ident is None:
        ident = b"\x7fELF\x02\x01\x01" + b"\x00" * 9
    if filesz is None:
        filesz = len(payload)
    if memsz is None:
        memsz = filesz + 16
    segment_count = 2 if two_segments else 1
    if p_offset is None:
        p_offset = 64 + 56 * segment_count

    header = elf_header(
        ident=ident, machine=machine, phoff=phoff,
        phentsize=phentsize, phnum=phnum,
    )
    first = ELF_PHDR.pack(
        1, 5, p_offset, vaddr, vaddr, filesz, memsz, 0x1000,
    )
    if not two_segments:
        return header + first + payload

    second_payload = b"second-segment"
    second = ELF_PHDR.pack(
        1, 4, p_offset + len(payload), vaddr + 0x1000, vaddr + 0x1000,
        len(second_payload), len(second_payload) + 16, 0x1000,
    )
    return header + first + second + payload + second_payload


def ext2_superblock(log_block_size=0, magic=EXT2_MAGIC):
    data = bytearray(1024)
    struct.pack_into("<I", data, 0, 8192)
    struct.pack_into("<I", data, 4, 32768)
    struct.pack_into("<I", data, 12, 30000)
    struct.pack_into("<I", data, 16, 8000)
    struct.pack_into("<I", data, 20, 1 if log_block_size == 0 else 0)
    struct.pack_into("<I", data, 24, log_block_size)
    struct.pack_into("<I", data, 28, log_block_size)
    struct.pack_into("<I", data, 32, 8192)
    struct.pack_into("<I", data, 36, 8192)
    struct.pack_into("<I", data, 40, 8192)
    struct.pack_into("<H", data, 52, 1)
    struct.pack_into("<H", data, 54, 1)
    struct.pack_into("<H", data, 56, magic)
    struct.pack_into("<H", data, 58, 1)
    struct.pack_into("<I", data, 76, 1)
    struct.pack_into("<I", data, 80, 0)
    struct.pack_into("<I", data, 84, 0)
    struct.pack_into("<H", data, 90, 128)
    struct.pack_into("<H", data, 92, 0)
    return bytes(data)


def sdt_header(signature, length, revision=1):
    header = bytearray(36)
    header[0:4] = signature
    struct.pack_into("<I", header, 4, length)
    header[5] = revision
    header[8:14] = b"MYOS  "
    header[14:22] = b"FUZZ    "
    struct.pack_into("<I", header, 22, 1)
    struct.pack_into("<I", header, 26, 1)
    struct.pack_into("<I", header, 30, 1)
    return header


def checksum_table(table, length):
    if length <= len(table):
        table[7] = (0x100 - (sum(table[:length]) & 0xFF)) & 0xFF


def make_child(signature, length, checksum_valid=True, apic_entry_length=8):
    allocation = max(36, length if length <= 4096 else 36)
    child = bytearray(allocation)
    header = sdt_header(signature, length)
    child[:36] = header
    if signature == b"APIC" and length >= 44:
        child[36] = 0
        child[37] = apic_entry_length
        struct.pack_into("<I", child, 40, 0)
    if checksum_valid:
        checksum_table(child, length)
    return bytes(child)


def acpi_image(root_signature=b"XSDT", root_length=44,
               child_signature=b"FACP", child_length=244,
               child_checksum_valid=True, apic_entry_length=8):
    image = bytearray(1024)
    root = bytearray(max(36, root_length if root_length <= 1024 else 36))
    root[:36] = sdt_header(root_signature, root_length)
    if root_signature == b"XSDT" and len(root) >= 44:
        struct.pack_into("<Q", root, 36, 0)
    elif root_signature == b"RSDT" and len(root) >= 40:
        struct.pack_into("<I", root, 36, 0)
    checksum_table(root, root_length)
    image[:len(root)] = root

    child = make_child(
        child_signature, child_length, child_checksum_valid,
        apic_entry_length=apic_entry_length,
    )
    image[256:256 + len(child)] = child
    return bytes(image)


def rsdp_image(revision=2, valid_checksum=True):
    data = bytearray(36)
    data[0:8] = b"RSD PTR "
    data[9:15] = b"MYOS  "
    data[15] = revision
    struct.pack_into("<I", data, 16, 0)
    struct.pack_into("<I", data, 20, 36)
    struct.pack_into("<Q", data, 24, 0)
    if valid_checksum:
        data[8] = (0x100 - (sum(data[:20]) & 0xFF)) & 0xFF
        data[32] = (0x100 - (sum(data[:32]) & 0xFF)) & 0xFF
    return bytes(data)


def jbd2_block(block_type, sequence, magic=JBD2_MAGIC):
    return struct.pack("<III", magic, block_type, sequence) + bytes(4096 - 12)


def generate_elf(directory):
    write_seed(directory, "valid_one_segment.elf", elf64_image())
    write_seed(directory, "valid_two_segments.elf",
               elf64_image(phnum=2, two_segments=True))
    write_seed(directory, "malformed_truncated_header.elf", elf_header()[:32])
    write_seed(directory, "malformed_bad_magic.elf",
               elf64_image(ident=b"\x7fELG\x02\x01\x01" + b"\x00" * 9))
    write_seed(directory, "malformed_wrong_class.elf",
               elf64_image(ident=b"\x7fELF\x01\x01\x01" + b"\x00" * 9))
    write_seed(directory, "malformed_wrong_machine.elf", elf64_image(machine=3))
    write_seed(directory, "malformed_zero_phnum.elf", elf_header(phnum=0))
    write_seed(directory, "malformed_short_phentsize.elf", elf64_image(phentsize=55))
    write_seed(directory, "malformed_phoff_overflow.elf",
               elf_header(phoff=(1 << 64) - 16))
    write_seed(directory, "malformed_phoff_past_eof.elf", elf_header(phoff=4096))
    write_seed(directory, "malformed_segment_file_overflow.elf",
               elf64_image(p_offset=(1 << 64) - 4, filesz=16))
    write_seed(directory, "malformed_segment_vaddr_low.elf",
               elf64_image(vaddr=0x1000))
    write_seed(directory, "malformed_segment_vaddr_high.elf",
               elf64_image(vaddr=0xC0000000))
    write_seed(directory, "malformed_segment_vaddr_overflow.elf",
               elf64_image(vaddr=(1 << 64) - 8, memsz=16))
    write_seed(directory, "malformed_truncated_phdr_table.elf",
               elf64_image(phnum=2)[:120])


def generate_acpi(directory):
    write_seed(directory, "valid_xsdt_facp.acpi", acpi_image())
    write_seed(directory, "valid_rsdt_facp.acpi",
               acpi_image(root_signature=b"RSDT", root_length=40))
    write_seed(directory, "valid_xsdt_apic.acpi",
               acpi_image(child_signature=b"APIC", child_length=44))
    write_seed(directory, "valid_rsdp.acpi", rsdp_image())
    write_seed(directory, "malformed_xsdt_short_length.acpi",
               acpi_image(root_length=35))
    write_seed(directory, "malformed_xsdt_huge_length.acpi",
               acpi_image(root_length=0xFFFFFFFF))
    write_seed(directory, "malformed_rsdt_short_length.acpi",
               acpi_image(root_signature=b"RSDT", root_length=35))
    write_seed(directory, "malformed_rsdt_huge_length.acpi",
               acpi_image(root_signature=b"RSDT", root_length=0xFFFFFFFF))
    write_seed(directory, "malformed_child_huge_length.acpi",
               acpi_image(child_length=0xFFFFFFFF))
    write_seed(directory, "malformed_child_checksum.acpi",
               acpi_image(child_checksum_valid=False))
    write_seed(directory, "malformed_rsdp_checksum.acpi",
               rsdp_image(valid_checksum=False))
    write_seed(directory, "malformed_rsdp_revision1.acpi", rsdp_image(revision=1))
    write_seed(directory, "malformed_madt_zero_entry_length.acpi",
               acpi_image(child_signature=b"APIC", child_length=44,
                          apic_entry_length=0))
    write_seed(directory, "repro_xsdt_length_underflow.acpi",
               b"XSDT" + struct.pack("<I", 35) + bytes(28))


def generate_jbd2(directory):
    descriptor = jbd2_block(JBD2_DESCRIPTOR, 1)
    commit = jbd2_block(JBD2_COMMIT, 2)
    write_seed(directory, "valid_descriptor.jbd2", descriptor)
    write_seed(directory, "valid_commit.jbd2", commit)
    write_seed(directory, "valid_superblock.jbd2",
               jbd2_block(JBD2_SUPERBLOCK, 0))
    write_seed(directory, "valid_descriptor_commit.jbd2", descriptor + commit)
    write_seed(directory, "malformed_bad_magic.jbd2",
               jbd2_block(JBD2_DESCRIPTOR, 1, 0xDEADBEEF))
    write_seed(directory, "malformed_unknown_type.jbd2",
               jbd2_block(0xFFFFFFFF, 1))
    write_seed(directory, "malformed_truncated_header.jbd2",
               struct.pack("<III", JBD2_MAGIC, JBD2_DESCRIPTOR, 1))
    write_seed(directory, "malformed_max_sequence.jbd2",
               jbd2_block(JBD2_DESCRIPTOR, 0xFFFFFFFF))


def generate_ext2(directory):
    write_seed(directory, "valid_1k_blocks.ext2", ext2_superblock(0))
    write_seed(directory, "valid_2k_blocks.ext2", ext2_superblock(1))
    write_seed(directory, "valid_4k_blocks.ext2", ext2_superblock(2))
    write_seed(directory, "boundary_8k_blocks.ext2", ext2_superblock(3))
    write_seed(directory, "malformed_bad_magic.ext2", ext2_superblock(0, 0))
    write_seed(directory, "malformed_16k_blocks.ext2", ext2_superblock(4))
    write_seed(directory, "malformed_shift_21.ext2", ext2_superblock(21))
    write_seed(directory, "malformed_shift_31.ext2", ext2_superblock(31))
    write_seed(directory, "malformed_shift_32.ext2", ext2_superblock(32))
    write_seed(directory, "malformed_shift_255.ext2", ext2_superblock(255))


def main():
    parser = argparse.ArgumentParser(
        description="Generate deterministic MyOS parser fuzz seeds",
    )
    parser.add_argument(
        "corpus",
        nargs="?",
        type=Path,
        default=Path(__file__).resolve().parent / "corpus",
    )
    args = parser.parse_args()

    root = args.corpus.resolve()
    for target, generator in (
        ("elf", generate_elf),
        ("acpi", generate_acpi),
        ("jbd2", generate_jbd2),
        ("ext2", generate_ext2),
    ):
        directory = root / target
        if directory.exists():
            shutil.rmtree(directory)
        directory.mkdir(parents=True, exist_ok=True)
        generator(directory)
        print("generated {} seeds in {}".format(target, directory))


if __name__ == "__main__":
    main()
