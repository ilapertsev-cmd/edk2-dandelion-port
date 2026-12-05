#!/usr/bin/env python3
"""Validate the boot.img `dtb` blob before it is packed by mkbootimg.

The Redmi 9A (dandelion, MT6762G/MT6765) boot header v2 carries the main
device tree as a `mkdtimg` container (DTBO table) with one inner FDT.  LK
skips the table header and copies the first FDT to `tags_addr`; a foreign or
truncated blob (for example the Nokia 3.1 Plus "roo" DTBO) makes LK's
dconfig/DTBO overlay fail and the phone reboots right after the Redmi logo.

Usage: python3 tools/verify_dtb.py blobs/dtb

Exit code 0 = usable dandelion DTB, 1 = invalid.
"""
import struct
import sys

FDT_MAGIC = 0xD00DFEED
DT_TABLE_MAGIC = 0xD7B7AB1E

BAD_MARKERS = (b"nokia",)
GOOD_MARKERS = (b"MT6765", b"MT6762")


def get_inner(data):
    """Return (kind, fdt, container_note)."""
    if len(data) < 4:
        raise ValueError("file is too short")
    magic = struct.unpack_from(">I", data, 0)[0]
    if magic == FDT_MAGIC:
        return "raw FDT", data, "raw FDT"
    if magic != DT_TABLE_MAGIC:
        raise ValueError("neither DTBO (0xD7B7AB1E) nor FDT (0xD00DFEED), "
                         "got 0x%08X" % magic)

    if len(data) < 32:
        raise ValueError("DTBO header is truncated")
    total, hdr, esz, cnt, eoff, pgsz, ver = struct.unpack_from(">7I", data, 4)
    note = ("DTBO total=%d header=%d entry_size=%d count=%d entries_off=%d "
            "page=%d ver=%d" % (total, hdr, esz, cnt, eoff, pgsz, ver))
    if total != len(data):
        raise ValueError("DTBO total_size=%d but file is %d bytes (truncated?)"
                         % (total, len(data)))
    if hdr != 32 or esz != 32:
        raise ValueError("unexpected DTBO header/entry size %d/%d" % (hdr, esz))
    if cnt < 1:
        raise ValueError("DTBO has no entries")
    if eoff + cnt * esz > len(data):
        raise ValueError("DTBO entry table runs past end of file")

    for i in range(cnt):
        eo = eoff + i * esz
        size, off = struct.unpack_from(">II", data, eo)
        if off + size > len(data):
            raise ValueError("entry %d: offset 0x%X + size 0x%X exceeds file "
                             "size 0x%X (truncated DTB)" % (i, off, size, len(data)))
        fdt = data[off:off + size]
        if len(fdt) < 8 or struct.unpack_from(">I", fdt, 0)[0] != FDT_MAGIC:
            raise ValueError("entry %d does not start with an FDT" % i)
        totalsize = struct.unpack_from(">I", fdt, 4)[0]
        if totalsize > size:
            raise ValueError("entry %d: inner FDT totalsize 0x%X > entry size 0x%X"
                             % (i, totalsize, size))
        if i == 0:
            first = fdt
            first_note = "entry 0: size=0x%X offset=0x%X fdt_totalsize=0x%X" % (
                size, off, totalsize)
    return "DTBO table", first, note + "; " + first_note


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    path = sys.argv[1]
    data = open(path, "rb").read()
    try:
        kind, fdt, note = get_inner(data)
    except ValueError as exc:
        print("INVALID %s: %s" % (path, exc))
        return 1

    if fdt[4:8].hex() != "d00dfeed":
        pass
    # The model/compatible strings live in the FDT string table.
    if any(m in fdt for m in BAD_MARKERS):
        print("INVALID %s: contains a foreign board marker (%s); this is not "
              "a dandelion DTB" % (path, ", ".join(m.decode() for m in BAD_MARKERS
                                                   if m in fdt)))
        return 1
    if not any(m in fdt for m in GOOD_MARKERS):
        print("INVALID %s: no MT6765/MT6762 compatible string found" % path)
        return 1

    print("OK %s: %s, %d bytes" % (path, kind, len(data)))
    print("   " + note)
    return 0


if __name__ == "__main__":
    sys.exit(main())
