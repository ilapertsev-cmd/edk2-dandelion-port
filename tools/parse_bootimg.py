#!/usr/bin/env python3
"""Parse Android boot image headers (v0-v4) and print packaging parameters."""
import struct
import sys
import os
import hashlib

MAGIC = b"ANDROID!"


def u32(buf, off):
    return struct.unpack_from("<I", buf, off)[0]


def u64(buf, off):
    return struct.unpack_from("<Q", buf, off)[0]


def cstr(buf, off, size):
    raw = buf[off:off + size]
    return raw.split(b"\0", 1)[0].decode("ascii", "replace")


def parse(path):
    size = os.path.getsize(path)
    with open(path, "rb") as f:
        data = f.read(4096)

    print(f"file            : {path}")
    print(f"size            : {size} bytes (0x{size:X})")
    with open(path, "rb") as f:
        h = hashlib.sha256(f.read()).hexdigest()
    print(f"sha256          : {h}")
    print(f"magic           : {data[:8]!r}")

    if data[:8] != MAGIC:
        print("Not an Android boot image (magic mismatch)")
        return 1

    kernel_size = u32(data, 8)
    kernel_addr = u32(data, 12)
    ramdisk_size = u32(data, 16)
    ramdisk_addr = u32(data, 20)
    second_size = u32(data, 24)
    second_addr = u32(data, 28)
    tags_addr = u32(data, 32)
    page_size = u32(data, 36)
    header_version = u32(data, 40)
    os_version = u32(data, 44)
    name = cstr(data, 48, 16)
    cmdline = cstr(data, 64, 512)
    extra_cmdline = cstr(data, 608, 1024) if len(data) >= 1632 else ""

    print(f"header_version  : {header_version}")
    print(f"page_size       : {page_size} (0x{page_size:X})")
    print(f"os_version      : 0x{os_version:08X}")
    print(f"name            : {name!r}")
    print(f"cmdline         : {cmdline!r}")
    if extra_cmdline:
        print(f"extra_cmdline   : {extra_cmdline!r}")
    print(f"kernel_size     : {kernel_size} (0x{kernel_size:X})")
    print(f"kernel_addr     : 0x{kernel_addr:08X}")
    print(f"ramdisk_size    : {ramdisk_size} (0x{ramdisk_size:X})")
    print(f"ramdisk_addr    : 0x{ramdisk_addr:08X}")
    print(f"second_size     : {second_size} (0x{second_size:X})")
    print(f"second_addr     : 0x{second_addr:08X}")
    print(f"tags_addr       : 0x{tags_addr:08X}")

    dtb_size = dtb_addr = None
    if header_version >= 1:
        recovery_dtbo_size = u32(data, 1632)
        recovery_dtbo_offset = u64(data, 1636)
        header_size = u32(data, 1644)
        print(f"recovery_dtbo_size  : {recovery_dtbo_size}")
        print(f"recovery_dtbo_offset: 0x{recovery_dtbo_offset:X}")
        print(f"header_size         : {header_size}")
    if header_version >= 2:
        dtb_size = u32(data, 1648)
        dtb_addr = u64(data, 1652)
        print(f"dtb_size        : {dtb_size} (0x{dtb_size:X})")
        print(f"dtb_addr        : 0x{dtb_addr:016X}")

    # Derive mkbootimg --base assuming the standard dandelion kernel offset.
    # addr = base + offset  =>  base = addr - offset
    print()
    print("Derived mkbootimg arguments")
    print("---------------------------")
    print(f"--base           0x{kernel_addr - 0x00008000:08X}   (kernel_addr - 0x8000)")
    print(f"--kernel_offset  0x{kernel_addr - (kernel_addr - 0x00008000):08X}   (kernel_addr - base)")
    if dtb_addr:
        base = kernel_addr - 0x00008000
        print(f"--dtb_offset     0x{dtb_addr - base:08X}")
    if tags_addr:
        base = kernel_addr - 0x00008000
        print(f"--tags_offset    0x{tags_addr - base:08X}")
    return 0


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print(f"usage: {sys.argv[0]} <boot.img>")
        sys.exit(2)
    sys.exit(parse(sys.argv[1]))
