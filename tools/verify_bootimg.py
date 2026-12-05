#!/usr/bin/env python3
"""Sanity-check a built boot-uefi.img against the stock dandelion layout.

Usage: python3 tools/verify_bootimg.py boot-uefi.img blobs/dtb

The Redmi 9A bootloader (MTK LK) takes the kernel load addresses from the
Android boot header and the DTB from the v2 "dtb" field.  A mismatch in any of
them, or a DTB that does not belong to the installed firmware, makes LK panic
before it ever jumps to the EDK2 payload.  This script fails the build instead
of producing a silently unbootable image.

Exit code 0 = every invariant holds, 1 = at least one check failed.
"""
import gzip
import hashlib
import struct
import sys
import zlib

FDT_MAGIC = 0xD00DFEED
DT_TABLE_MAGIC = 0xD7B7AB1E

# Byte-for-byte values from the stock dandelion (V12.5.7.0.RCDRUXM) boot.img.
EXPECT = [
    ("kernel_addr", 0x40080000),
    ("ramdisk_addr", 0x51B00000),
    ("tags_addr", 0x47880000),
    ("dtb_addr", 0x47880000),
    ("page_size", 2048),
    ("header_version", 2),
    ("second_size", 0),
]


def u32(data, off):
    return struct.unpack_from("<I", data, off)[0]


def u64(data, off):
    return struct.unpack_from("<Q", data, off)[0]


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    img_path, dtb_path = sys.argv[1], sys.argv[2]
    data = open(img_path, "rb").read()
    blob = open(dtb_path, "rb").read()

    errors = []
    warns = []

    if data[:8] != b"ANDROID!":
        print("FAIL: %s is not an Android boot image" % img_path)
        return 1

    vals = {
        "kernel_size": u32(data, 8),
        "kernel_addr": u32(data, 12),
        "ramdisk_size": u32(data, 16),
        "ramdisk_addr": u32(data, 20),
        "second_size": u32(data, 24),
        "second_addr": u32(data, 28),
        "tags_addr": u32(data, 32),
        "page_size": u32(data, 36),
        "header_version": u32(data, 40),
        "os_version": u32(data, 44),
        "recovery_dtbo_size": u32(data, 1632),
        "dtb_size": u32(data, 1648),
        "dtb_addr": u64(data, 1652),
    }
    for name, want in EXPECT:
        if vals[name] != want:
            errors.append("%s = 0x%X, expected 0x%X" % (name, vals[name], want))

    for name in ("kernel_size", "ramdisk_size"):
        if vals[name] == 0:
            errors.append("%s must not be zero" % name)

    page = vals["page_size"]
    off = page
    for key in ("kernel_size", "ramdisk_size", "second_size",
                "recovery_dtbo_size"):
        off = (off + vals[key] + page - 1) // page * page

    dtb_size = vals["dtb_size"]
    dtb = data[off:off + dtb_size]
    if len(dtb) != dtb_size:
        errors.append("dtb field is truncated: %d of %d bytes"
                      % (len(dtb), dtb_size))
    if dtb != blob:
        errors.append("dtb field differs from %s (sha256 %s vs %s)"
                      % (dtb_path, hashlib.sha256(dtb).hexdigest()[:16],
                         hashlib.sha256(blob).hexdigest()[:16]))
    else:
        magic = struct.unpack_from(">I", dtb, 0)[0] if len(dtb) >= 4 else 0
        if magic == DT_TABLE_MAGIC:
            total = struct.unpack_from(">I", dtb, 4)[0]
            if total != len(dtb):
                errors.append("DTBO total_size=%d but dtb field is %d bytes"
                              % (total, len(dtb)))
        elif magic != FDT_MAGIC:
            errors.append("dtb field is neither DTBO nor FDT (magic 0x%08X)"
                          % magic)

    # Kernel: gzip(BootShim + FD).  The shim must be a multiple of 16 and the
    # FD must start exactly after it.
    kernel = data[page:page + vals["kernel_size"]]
    shim_size = None
    fd_size = None
    if kernel[:2] != b"\x1f\x8b":
        errors.append("kernel payload is not gzip (magic %s)" % kernel[:2].hex())
    else:
        obj = zlib.decompressobj(31)
        raw = obj.decompress(kernel) + obj.flush()
        if obj.unused_data:
            warns.append("%d trailing bytes after the gzip stream"
                         % len(obj.unused_data))
        shim_size = raw.find(b"_FVH")
        if shim_size < 0:
            errors.append("no _FVH signature in the decompressed payload")
        else:
            shim_size -= 40           # FV header: zero vector(16)+guid(16)+len(8)
            if shim_size % 16:
                errors.append("BootShim size 0x%X is not 16-byte aligned"
                              % shim_size)
            fv_len = struct.unpack_from("<Q", raw, shim_size + 32)[0]
            fd_size = len(raw) - shim_size
            if fv_len != fd_size:
                errors.append("FV length 0x%X != FD size 0x%X after the shim"
                              % (fv_len, fd_size))
            branch = struct.unpack_from("<I", raw, shim_size)[0]
            if (branch & 0xFC000000) != 0x14000000:
                errors.append("FV entry point is not an ARM64 branch (0x%08X)"
                              % branch)

    print("image   : %s (%d bytes, sha256 %s)"
          % (img_path, len(data), hashlib.sha256(data).hexdigest()[:16]))
    print("header  : v%d page=%d kernel=0x%08X ramdisk=0x%08X tags=0x%08X"
          % (vals["header_version"], page, vals["kernel_addr"],
             vals["ramdisk_addr"], vals["tags_addr"]))
    print("sizes   : kernel=%d ramdisk=%d dtb=%d"
          % (vals["kernel_size"], vals["ramdisk_size"], dtb_size))
    if shim_size is not None:
        print("payload : BootShim=0x%X FD=0x%X decompressed=0x%X"
              % (shim_size, fd_size, shim_size + fd_size))
    for w in warns:
        print("WARN: " + w)
    for e in errors:
        print("FAIL: " + e)
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
