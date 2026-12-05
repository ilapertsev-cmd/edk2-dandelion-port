#!/usr/bin/env python3
"""Print /memory, /reserved-memory and /chosen from a raw FDT or the inner FDT
of a DTBO container (e.g. the boot.img dtb field)."""
import struct
import sys

FDT_MAGIC = 0xD00DFEED
DT_TABLE_MAGIC = 0xD7B7AB1E


def get_fdt(data):
    if len(data) >= 4 and struct.unpack_from(">I", data, 0)[0] == FDT_MAGIC:
        return data
    if len(data) >= 4 and struct.unpack_from(">I", data, 0)[0] == DT_TABLE_MAGIC:
        cnt = struct.unpack_from(">I", data, 16)[0]
        if cnt:
            off = struct.unpack_from(">I", data, 36)[0]
            size = struct.unpack_from(">I", data, 32)[0]
            return data[off:off + size]
    return None


def parse(fdt):
    totalsize, off_struct, off_strings, off_rsv, ver, last, boot, sz_str, sz_struct = \
        struct.unpack_from(">9I", fdt, 4)
    strings = fdt[off_strings:off_strings + sz_str]

    def s(off):
        e = strings.find(b"\0", off)
        return strings[off:e].decode("utf-8", "replace")

    path = []
    pos = off_struct
    values = {}
    while pos < off_struct + sz_struct:
        tok = struct.unpack_from(">I", fdt, pos)[0]
        pos += 4
        if tok == 1:
            e = fdt.find(b"\0", pos)
            path.append(fdt[pos:e].decode("utf-8", "replace"))
            pos = (e + 1 + 3) & ~3
        elif tok == 2:
            if path:
                path.pop()
        elif tok == 3:
            ln, nameoff = struct.unpack_from(">II", fdt, pos)
            pos += 8
            val = fdt[pos:pos + ln]
            pos = (pos + ln + 3) & ~3
            full = "/" + "/".join(x for x in path if x)
            values[(full, s(nameoff))] = val
        elif tok == 4:
            pass
        elif tok == 9:
            break
        else:
            break
    return values


def show(path):
    data = open(path, "rb").read()
    fdt = get_fdt(data)
    if fdt is None:
        print(path, "no FDT")
        return
    vals = parse(fdt)
    print("=== %s ===" % path)
    for (node, prop), val in vals.items():
        if node == "/memory" or node.startswith("/reserved-memory") or \
                (node == "/chosen" and prop in ("bootargs", "linux,initrd-start", "linux,initrd-end")) or \
                (node == "/" and prop in ("model", "compatible")):
            if prop in ("reg", "compatible", "no-map", "status", "size", "alignment",
                        "model", "bootargs", "linux,initrd-start", "linux,initrd-end",
                        "mediatek,memory-attr") or node == "/model":
                if prop == "reg" and len(val) % 4 == 0:
                    cells = struct.unpack(">" + "I" * (len(val) // 4), val)
                    pretty = " ".join("0x%X" % c for c in cells)
                elif prop == "compatible":
                    pretty = val.rstrip(b"\0").decode("utf-8", "replace")
                elif prop == "model":
                    pretty = val.rstrip(b"\0").decode("utf-8", "replace")
                elif prop == "bootargs":
                    pretty = val.rstrip(b"\0").decode("utf-8", "replace")
                else:
                    pretty = val.hex()
                print("%-48s %-18s %s" % (node, prop, pretty))


if __name__ == "__main__":
    for p in sys.argv[1:]:
        show(p)
        print()
