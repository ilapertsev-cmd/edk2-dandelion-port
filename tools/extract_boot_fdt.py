#!/usr/bin/env python3
"""Extract the DTB from an Android boot image v1/v2 and dump useful FDT nodes."""
import struct
import sys
import os
import json


def align(x, page):
    return (x + page - 1) // page * page


def extract_dtb(path):
    with open(path, "rb") as f:
        data = f.read()

    assert data[:8] == b"ANDROID!", "not a boot image"
    kernel_size = struct.unpack_from("<I", data, 8)[0]
    ramdisk_size = struct.unpack_from("<I", data, 16)[0]
    second_size = struct.unpack_from("<I", data, 24)[0]
    page_size = struct.unpack_from("<I", data, 36)[0]
    header_version = struct.unpack_from("<I", data, 40)[0]
    if header_version < 2:
        raise SystemExit(f"header v{header_version} has no dtb")

    dtb_size = struct.unpack_from("<I", data, 1648)[0]
    dtb_addr = struct.unpack_from("<Q", data, 1652)[0]

    off = page_size
    off += align(kernel_size, page_size)
    off += align(ramdisk_size, page_size)
    off += align(second_size, page_size)
    if header_version >= 1:
        rec_size = struct.unpack_from("<I", data, 1632)[0]
        off += align(rec_size, page_size)
    blob = data[off:off + dtb_size]
    magic = struct.unpack_from(">I", blob, 0)[0]
    print(f"dtb: offset=0x{off:X} size=0x{dtb_size:X} addr=0x{dtb_addr:X} magic=0x{magic:08X}")

    if magic == 0xD7B7AB1E:  # Android DTBO container wrapping the real DTB
        (dtbo_magic, total_size, header_size, entry_size, entry_count,
         entries_offset, dtbo_page_size, dtbo_version) = struct.unpack_from(">8I", blob, 0)
        print(f"DTBO: total=0x{total_size:X} header=0x{header_size:X} "
              f"entry=0x{entry_size:X} count={entry_count} entries_off=0x{entries_offset:X}")
        dt_size, dt_offset = struct.unpack_from(">II", blob, entries_offset)
        print(f"DTBO entry 0: size=0x{dt_size:X} offset=0x{dt_offset:X}")
        dtb = blob[dt_offset:dt_offset + dt_size]
        inner_magic = struct.unpack_from(">I", dtb, 0)[0]
        print(f"inner DTB magic=0x{inner_magic:08X}")
        if inner_magic != 0xD00DFEED:
            raise SystemExit("inner DTB magic mismatch")
        return dtb

    if magic != 0xD00DFEED:
        raise SystemExit("bad DTB magic")
    return blob


def fdt_strings(dtb, off_strings):
    end = dtb.find(b"\0", off_strings)
    strings = {}
    pos = off_strings
    while pos < len(dtb):
        end = dtb.find(b"\0", pos)
        if end < 0:
            break
        strings[pos - off_strings] = dtb[pos:end].decode("ascii", "replace")
        pos = end + 1
    return strings


def dump_fdt(dtb):
    magic, totalsize, off_struct, off_strings, off_rsvmap, version, last_comp, boot_cpuid, size_strings, size_struct = \
        struct.unpack_from(">10I", dtb, 0)
    if magic != 0xD00DFEED:
        raise SystemExit("bad FDT magic")
    strings = fdt_strings(dtb, off_strings)

    print(f"FDT totalsize={totalsize} version={version}")
    print("memory reserve map:")
    pos = off_rsvmap
    while True:
        addr, size = struct.unpack_from(">QQ", dtb, pos)
        pos += 16
        if addr == 0 and size == 0:
            break
        print(f"  0x{addr:016X} - 0x{addr + size:016X} (0x{size:X})")

    path = []
    pos = off_struct
    interesting = {"compatible", "reg", "status", "memory-region", "bootargs", "stdout-path", "phandle", "interrupts"}
    while True:
        tok = struct.unpack_from(">I", dtb, pos)[0]
        pos += 4
        if tok == 1:  # BEGIN_NODE
            end = dtb.find(b"\0", pos)
            name = dtb[pos:end].decode("ascii", "replace")
            pos = (end + 1 + 3) & ~3
            path.append(name)
        elif tok == 2:  # END_NODE
            if path:
                path.pop()
        elif tok == 3:  # PROP
            length, nameoff = struct.unpack_from(">II", dtb, pos)
            pos += 8
            value = dtb[pos:pos + length]
            pos += length
            pos = (pos + 3) & ~3
            name = strings.get(nameoff, f"<{nameoff}>")
            fullpath = "/" + "/".join(path)
            if name == "reg" or name == "compatible" or name == "bootargs":
                if name == "compatible":
                    txt = value.rstrip(b"\0").replace(b"\0", b" | ").decode("ascii", "replace")
                elif name == "bootargs":
                    txt = value.rstrip(b"\0").decode("ascii", "replace")
                else:
                    txt = " ".join(f"0x{struct.unpack_from('>I', value, i)[0]:X}"
                                   for i in range(0, length - length % 4, 4))
                print(f"{fullpath} : {name} = {txt}")
            elif fullpath.startswith("/reserved-memory") or fullpath == "/memory":
                if name in ("status", "no-map"):
                    print(f"{fullpath} : {name} = {value.rstrip(b'\\0').decode('ascii', 'replace')}")
                elif length and length % 4 == 0 and length <= 64:
                    txt = " ".join(f"0x{struct.unpack_from('>I', value, i)[0]:X}"
                                   for i in range(0, length, 4))
                    print(f"{fullpath} : {name} = {txt}")
                else:
                    print(f"{fullpath} : {name} = {value[:32].hex()}")
            elif name in interesting and length <= 32:
                print(f"{fullpath} : {name} = {value.hex()}")
        elif tok == 4:  # NOP
            continue
        elif tok == 9:  # END
            break
        else:
            raise SystemExit(f"bad FDT token {tok} at 0x{pos - 4:X}")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit(f"usage: {sys.argv[0]} <boot.img>")
    dtb = extract_dtb(sys.argv[1])
    out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "stock_dandelion.dtb")
    with open(out, "wb") as f:
        f.write(dtb)
    print(f"saved: {out}")
    print()
    dump_fdt(dtb)
