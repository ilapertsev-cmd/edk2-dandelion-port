# -*- coding: utf-8 -*-
"""Validate a winpe_cache.img against what WinPeRamDiskDxe expects.

The DXE driver reads the first 320 MiB of the `cache` partition, requires an
MBR signature at 0x1FE, a FAT32 partition (type 0x0B/0x0C) with a FAT32 BPB
("FAT32   " at offset 0x52, 512-byte sectors) and then serves the volume as a
RAM disk. A raw image that fails any of those checks is rejected by the
driver with EFI_COMPROMISED_DATA.

Usage: python tools/verify_winpe_img.py [path-to-image]
"""

import argparse
import struct
import sys

DRIVER_READ_SIZE = 0x14000000  # WINPE_RAM_DISK_SIZE, 320 MiB
SECTOR_SIZE = 512
FAT32_TYPES = (0x0B, 0x0C)


def read_dir_entries(image, fat_offset, data_offset, cluster_size, cluster):
    entries = []
    seen = set()
    raw = b""
    while 2 <= cluster < 0x0FFFFFF8 and cluster not in seen:
        seen.add(cluster)
        pos = data_offset + (cluster - 2) * cluster_size
        raw += image[pos:pos + cluster_size]
        cluster = struct.unpack_from("<I", image, fat_offset + cluster * 4)[0] & 0x0FFFFFFF

    lfn = ""
    for i in range(0, len(raw), 32):
        entry = raw[i:i + 32]
        if len(entry) < 32 or entry[0] == 0x00:
            break
        if entry[0] == 0xE5:
            lfn = ""
            continue
        attr = entry[11]
        if attr == 0x0F:
            part = entry[1:11] + entry[14:26] + entry[28:32]
            lfn = part.decode("utf-16le", "replace").split("\x00")[0] + lfn
            continue
        name = entry[0:8].decode("ascii", "replace").rstrip()
        ext = entry[8:11].decode("ascii", "replace").rstrip()
        short = name + ("." + ext if ext else "")
        high = struct.unpack_from("<H", entry, 20)[0]
        low = struct.unpack_from("<H", entry, 26)[0]
        size = struct.unpack_from("<I", entry, 28)[0]
        if attr & 0x08:  # volume label
            lfn = ""
            continue
        entries.append((lfn or short, attr, size, low | (high << 16)))
        lfn = ""
    return entries


def walk(image, fat_offset, data_offset, cluster_size, cluster, prefix=""):
    for name, attr, size, child in read_dir_entries(
            image, fat_offset, data_offset, cluster_size, cluster):
        if name in (".", ".."):
            continue
        kind = "DIR " if attr & 0x10 else "FILE"
        print("  " + prefix + kind + " " + name.ljust(14) + " size=" + str(size))
        if attr & 0x10:
            walk(image, fat_offset, data_offset, cluster_size, child, prefix + "  ")


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("image", nargs="?",
                        default=r"C:\UEFI-Dandelion\06_output\winpe_cache.img")
    args = parser.parse_args()

    with open(args.image, "rb") as handle:
        image = handle.read()

    errors = []
    print("image          : " + args.image)
    print("size           : " + str(len(image)) + " bytes = "
          + str(round(len(image) / float(2 ** 20), 2)) + " MiB")
    if len(image) > DRIVER_READ_SIZE:
        errors.append("image is larger than the 320 MiB the driver reads")
    if image[510:512] != b"\x55\xaa":
        errors.append("no MBR signature at 0x1FE")
        print("driver check   : FAIL")
        for error in errors:
            print("  - " + error)
        return 1

    partition = None
    for index in range(4):
        entry = image[446 + index * 16: 446 + (index + 1) * 16]
        ptype = entry[4]
        lba = struct.unpack_from("<I", entry, 8)[0]
        count = struct.unpack_from("<I", entry, 12)[0]
        if ptype in FAT32_TYPES and count:
            print("partition      : type=0x%02X start_lba=%d sectors=%d (%.1f MiB)"
                  % (ptype, lba, count, count * SECTOR_SIZE / float(2 ** 20)))
            partition = (lba, count)
            break
    if partition is None:
        errors.append("no FAT32 (0x0B/0x0C) partition in the MBR")

    if partition:
        offset = partition[0] * SECTOR_SIZE
        boot = image[offset:offset + SECTOR_SIZE]
        if boot[510:512] != b"\x55\xaa":
            errors.append("no boot signature in the FAT32 boot sector")
        if boot[11:13] != b"\x00\x02":
            errors.append("FAT32 BPB does not use 512-byte sectors")
        if boot[82:90] != b"FAT32   ":
            errors.append("FAT32 filesystem string is missing")

        bps = struct.unpack_from("<H", boot, 11)[0]
        spc = boot[13]
        reserved = struct.unpack_from("<H", boot, 14)[0]
        nfats = boot[16]
        spf = struct.unpack_from("<I", boot, 36)[0]
        total = struct.unpack_from("<I", boot, 32)[0]
        root = struct.unpack_from("<I", boot, 44)[0]
        print("filesystem     : FAT32, %d bytes/sector, %d sectors/cluster, %d MiB"
              % (bps, spc, total * bps / float(2 ** 20)))
        if partition[1] * SECTOR_SIZE < total * bps:
            errors.append("FAT32 volume is larger than its MBR partition")
        if not errors:
            fat_offset = offset + reserved * bps
            data_offset = offset + (reserved + nfats * spf) * bps
            print("contents       :")
            walk(image, fat_offset, data_offset, spc * bps, root)

    print("driver check   : " + ("PASS" if not errors else "FAIL"))
    for error in errors:
        print("  - " + error)
    return 0 if not errors else 1


if __name__ == "__main__":
    sys.exit(main())
