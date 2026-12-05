#!/usr/bin/env python3
"""Compare an Android boot image (stock) with a boot-uefi.img build.

Usage:
    python tools/compare_bootimg.py STOCK.img [OURS.img]

Prints every header field side by side, derived load addresses, payload
layout, kernel compression info, DTB/DTBO details and overlap checks.
"""

import hashlib
import os
import struct
import sys
import zlib

PAGE_FALLBACK = 2048


def align(x, a):
    return (x + a - 1) & ~(a - 1)


def u32(data, off):
    return struct.unpack_from("<I", data, off)[0]


def u64(data, off):
    return struct.unpack_from("<Q", data, off)[0]


def cstr(data, off, size):
    raw = data[off:off + size]
    return raw.split(b"\0", 1)[0].decode("utf-8", "replace")


def parse_boot(path):
    with open(path, "rb") as f:
        data = f.read()
    if len(data) < 0x660:
        raise SystemExit("%s: file too small for a boot image" % path)

    magic = data[0:8]
    (kernel_size, kernel_addr, ramdisk_size, ramdisk_addr,
     second_size, second_addr, tags_addr, page_size,
     header_version, os_version) = struct.unpack_from("<10I", data, 8)

    name = cstr(data, 48, 16)
    cmdline = cstr(data, 64, 512)
    extra_cmdline = cstr(data, 608, 1024)

    rec_dtbo_size = rec_dtbo_offset = header_size = 0
    dtb_size = dtb_addr = 0
    if header_version >= 1 and len(data) >= 1648:
        rec_dtbo_size = u32(data, 1632)
        rec_dtbo_offset = u64(data, 1644 - 8)  # 1636
        header_size = u32(data, 1644)
    if header_version >= 2 and len(data) >= 1660:
        dtb_size = u32(data, 1648)
        dtb_addr = u64(data, 1652)

    if page_size == 0:
        page_size = PAGE_FALLBACK

    # Android boot image layout: header, kernel, ramdisk, second,
    # recovery_dtbo, dtb; every section starts on a page boundary.
    o = page_size
    kernel_off = o
    o = align(o + kernel_size, page_size)
    ramdisk_off = o
    o = align(o + ramdisk_size, page_size)
    second_off = o
    o = align(o + second_size, page_size)
    rec_off = o
    o = align(o + rec_dtbo_size, page_size)
    dtb_off = o
    o = align(o + dtb_size, page_size)

    img = {
        "path": path,
        "size": len(data),
        "magic": magic,
        "kernel_size": kernel_size,
        "kernel_addr": kernel_addr,
        "ramdisk_size": ramdisk_size,
        "ramdisk_addr": ramdisk_addr,
        "second_size": second_size,
        "second_addr": second_addr,
        "tags_addr": tags_addr,
        "page_size": page_size,
        "header_version": header_version,
        "os_version": os_version,
        "name": name,
        "cmdline": cmdline,
        "extra_cmdline": extra_cmdline,
        "rec_dtbo_size": rec_dtbo_size,
        "rec_dtbo_offset": rec_dtbo_offset,
        "header_size": header_size,
        "dtb_size": dtb_size,
        "dtb_addr": dtb_addr,
        "kernel_off": kernel_off,
        "ramdisk_off": ramdisk_off,
        "second_off": second_off,
        "rec_off": rec_off,
        "dtb_off": dtb_off,
        "computed_size": o,
        "kernel_data": data[kernel_off:kernel_off + kernel_size],
        "dtb_data": data[dtb_off:dtb_off + dtb_size],
        "sha256": hashlib.sha256(data).hexdigest(),
    }
    return img


def describe_kernel(img):
    k = img["kernel_data"]
    info = {
        "magic": k[:4].hex(),
        "compression": "raw",
        "raw_size": len(k),
        "uncompressed_size": None,
        "payload_fv_off": None,
        "payload_fv_size": None,
        "payload_fv_len": None,
        "uncompressed": None,
        "trailing_size": 0,
        "trailing_magic": "",
    }
    if k[:2] == b"\x1f\x8b":
        info["compression"] = "gzip"
        try:
            obj = zlib.decompressobj(31)
            raw = obj.decompress(k) + obj.flush()
            info["uncompressed"] = raw
            info["uncompressed_size"] = len(raw)
            info["trailing_size"] = len(obj.unused_data)
            if obj.unused_data:
                info["trailing_magic"] = obj.unused_data[:4].hex()
            # EDK2 FV starts right after BootShim: look for _FVH.
            pos = raw.find(b"_FVH", 0, 0x2000)
            if pos >= 0:
                fv_header = pos - 0x28  # _FVH is at FV header + 0x28
                if fv_header >= 0:
                    info["payload_fv_off"] = fv_header
                    if fv_header + 0x38 <= len(raw):
                        info["payload_fv_size"] = u64(raw, fv_header + 0x20)
                        info["payload_fv_len"] = u64(raw, fv_header + 0x20)
        except OSError as exc:
            info["compression"] = "gzip (bad: %s)" % exc
    elif k[:4] == b"\x04\x22\x4d\x18":
        info["compression"] = "lz4"
    elif k[:5] == b"\xfd7zXZ":
        info["compression"] = "xz"
    return info


def describe_dtb(img):
    d = img["dtb_data"]
    out = {
        "size": len(d),
        "sha256": hashlib.sha256(d).hexdigest(),
        "kind": "empty",
        "entries": [],
        "fdt_hash": None,
        "fdt_bytes": None,
    }
    if not d:
        return out
    be_magic = struct.unpack_from(">I", d, 0)[0] if len(d) >= 4 else 0
    if be_magic == 0xD00DFEED:
        out["kind"] = "raw FDT"
        out["fdt_hash"] = out["sha256"]
        out["fdt_bytes"] = d
    elif be_magic == 0xD7B7AB1E:
        out["kind"] = "DTBO table"
        if len(d) >= 32:
            total_size, header_size, entry_size, entry_count, entries_off, page_size, version = \
                struct.unpack_from(">7I", d, 4)
            out["dtbo"] = {
                "total_size": total_size,
                "header_size": header_size,
                "entry_size": entry_size,
                "entry_count": entry_count,
                "entries_offset": entries_off,
                "page_size": page_size,
                "version": version,
            }
            for i in range(min(entry_count, 16)):
                eo = entries_off + i * entry_size
                if eo + 8 > len(d):
                    break
                esize = struct.unpack_from(">I", d, eo)[0]
                eoff = struct.unpack_from(">I", d, eo + 4)[0]
                fdt = d[eoff:eoff + esize]
                emagic = struct.unpack_from(">I", fdt, 0)[0] if len(fdt) >= 4 else 0
                out["entries"].append({
                    "index": i,
                    "size": esize,
                    "offset": eoff,
                    "magic": "0x%08X" % emagic,
                    "sha256": hashlib.sha256(fdt).hexdigest(),
                })
                if i == 0 and emagic == 0xD00DFEED:
                    out["fdt_hash"] = out["entries"][-1]["sha256"]
                    out["fdt_bytes"] = fdt
    else:
        out["kind"] = "unknown (magic 0x%08X)" % be_magic
    return out


def fmt_addr(v):
    if not v:
        return "0 (none)"
    return "0x%08X" % v


def row(name, stock, ours, note=""):
    print("  %-22s %-20s %-20s %s" % (name, stock, ours, note))


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    stock_path = sys.argv[1]
    ours_path = sys.argv[2] if len(sys.argv) > 2 else os.path.join(
        os.path.dirname(__file__), "..", "boot-uefi.img")

    stock = parse_boot(stock_path)
    ours = parse_boot(ours_path)
    sk = describe_kernel(stock)
    ok = describe_kernel(ours)
    sd = describe_dtb(stock)
    od = describe_dtb(ours)

    print("=" * 92)
    print("BOOT IMAGE HEADER COMPARISON")
    print("=" * 92)
    print("  stock : %s (%d bytes)" % (stock["path"], stock["size"]))
    print("  ours  : %s (%d bytes)" % (ours["path"], ours["size"]))
    print()
    row("field", "stock", "boot-uefi.img", "match")
    pairs = [
        ("magic", stock["magic"], ours["magic"]),
        ("kernel_size", str(stock["kernel_size"]), str(ours["kernel_size"])),
        ("kernel_addr", fmt_addr(stock["kernel_addr"]), fmt_addr(ours["kernel_addr"])),
        ("ramdisk_size", str(stock["ramdisk_size"]), str(ours["ramdisk_size"])),
        ("ramdisk_addr", fmt_addr(stock["ramdisk_addr"]), fmt_addr(ours["ramdisk_addr"])),
        ("second_size", str(stock["second_size"]), str(ours["second_size"])),
        ("second_addr", fmt_addr(stock["second_addr"]), fmt_addr(ours["second_addr"])),
        ("tags_addr", fmt_addr(stock["tags_addr"]), fmt_addr(ours["tags_addr"])),
        ("page_size", str(stock["page_size"]), str(ours["page_size"])),
        ("header_version", str(stock["header_version"]), str(ours["header_version"])),
        ("os_version", "0x%08X" % stock["os_version"], "0x%08X" % ours["os_version"]),
        ("header_size", str(stock["header_size"]), str(ours["header_size"])),
        ("recovery_dtbo_size", str(stock["rec_dtbo_size"]), str(ours["rec_dtbo_size"])),
        ("dtb_size", str(stock["dtb_size"]), str(ours["dtb_size"])),
        ("dtb_addr", fmt_addr(stock["dtb_addr"]), fmt_addr(ours["dtb_addr"])),
    ]
    for name, a, b in pairs:
        if isinstance(a, bytes):
            a = a.decode("latin1"); b = b.decode("latin1")
        print("  %-22s %-20s %-20s %s" % (name, a, b, "OK" if str(a) == str(b) else "DIFF"))
    row("cmdline", stock["cmdline"], ours["cmdline"],
        "OK" if stock["cmdline"] == ours["cmdline"] else "DIFF")
    row("extra_cmdline", repr(stock["extra_cmdline"]), repr(ours["extra_cmdline"]),
        "OK" if stock["extra_cmdline"] == ours["extra_cmdline"] else "DIFF")
    row("file sha256", stock["sha256"][:16] + "...", ours["sha256"][:16] + "...")

    print()
    print("=" * 92)
    print("DERIVED LOAD ADDRESSES")
    print("=" * 92)
    base = 0x40078000
    for name, addr in [("kernel_addr", stock["kernel_addr"]),
                       ("ramdisk_addr", stock["ramdisk_addr"]),
                       ("second_addr", stock["second_addr"]),
                       ("tags_addr", stock["tags_addr"]),
                       ("dtb_addr", stock["dtb_addr"])]:
        print("  %-14s 0x%08X  (base 0x%08X + offset 0x%08X)" % (name, addr, base, addr - base))
    print("  kernel_size 0x%X, ramdisk_size 0x%X, second_size 0x%X, dtb_size 0x%X" % (
        ours["kernel_size"], ours["ramdisk_size"], ours["second_size"], ours["dtb_size"]))

    print()
    print("=" * 92)
    print("PAYLOAD LAYOUT")
    print("=" * 92)
    for label, im in (("stock", stock), ("ours ", ours)):
        print("  %s: header=%d kernel@0x%X(+0x%X) ramdisk@0x%X(+0x%X) "
              "second@0x%X(+0x%X) rec@0x%X(+0x%X) dtb@0x%X(+0x%X) end=0x%X" % (
                  label, im["page_size"], im["kernel_off"], im["kernel_size"],
                  im["ramdisk_off"], im["ramdisk_size"], im["second_off"], im["second_size"],
                  im["rec_off"], im["rec_dtbo_size"], im["dtb_off"], im["dtb_size"],
                  im["computed_size"]))
        if im["computed_size"] > im["size"]:
            print("    WARNING: declared payload end 0x%X exceeds file size 0x%X" % (
                im["computed_size"], im["size"]))

    print()
    print("=" * 92)
    print("KERNEL PAYLOAD (BootShim + EDK2 FD)")
    print("=" * 92)
    for label, ki in (("stock", sk), ("ours ", ok)):
        print("  %s: %s, compressed=%d, uncompressed=%s, trailing=%d (%s)" % (
            label, ki["compression"], ki["raw_size"],
            ki["uncompressed_size"] if ki["uncompressed_size"] is not None else "?",
            ki["trailing_size"], ki["trailing_magic"] or "-"))
        if ki["payload_fv_off"] is not None:
            print("    EDK2 FV at decompressed+0x%X, FV length=0x%X" % (
                ki["payload_fv_off"], ki["payload_fv_len"] or 0))

    if ok["uncompressed"] is not None and ok["payload_fv_off"] is not None:
        shim = ok["payload_fv_off"]
        need = shim + 0x200000
        print("    BootShim size = 0x%X, copy window = 0x%X bytes" % (shim, 0x200000))
        print("    decompressed image covers [KERNEL+0x0 .. KERNEL+0x%X]" % ok["uncompressed_size"])
        print("    BootShim source  = [KERNEL+0x%X .. KERNEL+0x%X]" % (shim, shim + 0x200000))
        print("    BootShim dest    = [0x50000000 .. 0x50200000]")
        if ok["uncompressed_size"] < need:
            print("    WARNING: decompressed payload is shorter than the 2 MB copy window")
        if ok["payload_fv_len"] and ok["payload_fv_len"] > 0x200000:
            print("    WARNING: FV length 0x%X exceeds the 2 MB BootShim window" % ok["payload_fv_len"])

    print()
    print("=" * 92)
    print("DTB PAYLOAD")
    print("=" * 92)
    for label, di in (("stock", sd), ("ours ", od)):
        print("  %s: %s, %d bytes, sha256=%s" % (label, di["kind"], di["size"], di["sha256"][:16] + "..."))
        if di.get("dtbo"):
            print("    DTBO: %s" % di["dtbo"])
        for e in di["entries"]:
            print("      entry %d: size=%d offset=0x%X magic=%s sha256=%s..." % (
                e["index"], e["size"], e["offset"], e["magic"], e["sha256"][:16]))
    if sd["fdt_hash"] and od["fdt_hash"]:
        print("  FDT inside stock  : %s" % sd["fdt_hash"])
        print("  FDT used by ours  : %s" % od["fdt_hash"])
        print("  FDT identical     : %s" % (sd["fdt_hash"] == od["fdt_hash"]))
    if sd["fdt_bytes"] and od["fdt_bytes"]:
        diff = sum(1 for a, b in zip(sd["fdt_bytes"], od["fdt_bytes"]) if a != b)
        print("  first differing bytes: %d (lengths %d vs %d)" % (
            diff, len(sd["fdt_bytes"]), len(od["fdt_bytes"])))

    print()
    print("=" * 92)
    print("ADDRESS SAFETY (MT6765 dandelion)")
    print("=" * 92)
    shim = ok["payload_fv_off"] or 0
    kernel = ours["kernel_addr"]
    src_lo = kernel + shim
    src_hi = src_lo + 0x200000
    dst_lo, dst_hi = 0x50000000, 0x50200000
    regions = [
        ("LK kernel window (max)", 0x40080000, 0x47880000),
        ("LK DT (tags)", 0x47880000, 0x47C80000),
        ("ATF Reserved", 0x47D80000, 0x47DD0000),
        ("LK image", 0x48000000, 0x48900000),
        ("LK scratch/DL", 0x48B00000, 0x50B00000),
        ("Ramdisk", 0x51B00000, 0x55B00000),
        ("Trusty TEE", 0x55B00000, 0x59700000),
        ("TEE", 0x70000000, 0x73C00000),
        ("Display Reserved", 0x7EC50000, 0x80000000),
    ]

    def overlaps(a0, a1, b0, b1):
        return a0 < b1 and b0 < a1

    for name, lo, hi in regions:
        s = overlaps(src_lo, src_hi, lo, hi)
        d = overlaps(dst_lo, dst_hi, lo, hi)
        print("  %-24s [0x%08X..0x%08X)  src_overlap=%-5s dst_overlap=%s" % (
            name, lo, hi, s, d))
    print("  BootShim source window [0x%08X..0x%08X)" % (src_lo, src_hi))
    print("  BootShim dest window   [0x%08X..0x%08X)" % (dst_lo, dst_hi))
    print("  source/dest overlap    : %s" % overlaps(src_lo, src_hi, dst_lo, dst_hi))
    if overlaps(src_lo, src_hi, dst_lo, dst_hi):
        print("  *** BootShim would overwrite itself while copying ***")
    if overlaps(dst_lo, dst_hi, 0x48B00000, 0x50B00000):
        print("  NOTE: dest lies in the tail of the LK download window; the boot image")
        print("        is 0x%X bytes and is unpacked below 0x48000000, so it cannot" % ours["size"])
        print("        collide with the 0x50000000 copy destination.")


if __name__ == "__main__":
    main()
