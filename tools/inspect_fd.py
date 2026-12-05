#!/usr/bin/env python3
"""Minimal EDK2 firmware-volume / FFS walker.

Usage: python tools/inspect_fd.py FILE [OFFSET]
FILE can be a raw FD, a gzipped payload or an Android boot image. OFFSET is the
FV base inside the (decompressed) file; auto-detected when omitted.
"""
import gzip
import struct
import sys

FVH = b"_FVH"


def load(path):
    d = open(path, "rb").read()
    if d[:8] == b"ANDROID!":
        page = struct.unpack_from("<I", d, 8 + 7 * 4)[0]
        ksz = struct.unpack_from("<I", d, 8)[0]
        d = d[page:page + ksz]
    if d[:2] == b"\x1f\x8b":
        d = gzip.decompress(d)
    return d


def guid(b):
    a, b2, c = struct.unpack_from("<IHH", b, 0)
    return "%08x-%04x-%04x-%s-%s" % (
        a, b2, c, b[8:10].hex(), b[10:16].hex())


def walk(d, base):
    if base + 0x38 > len(d) or d[base + 0x28:base + 0x2c] != FVH:
        print("no _FVH at 0x%X" % base)
        return
    zero = d[base:base + 16]
    fv_len = struct.unpack_from("<Q", d, base + 0x20)[0]
    sig, attr, hdr_len, csum, ext_off, rev = struct.unpack_from("<IIHHBB", d, base + 0x28)
    print("FV @0x%X" % base)
    print("  ZeroVector : %s" % zero.hex())
    if zero[:4] != b"\0\0\0\0":
        op = struct.unpack_from("<I", zero, 0)[0]
        if (op & 0xFC000000) == 0x14000000:
            imm = op & 0x03FFFFFF
            if imm & 0x02000000:
                imm -= 0x04000000
            print("  first word is BRANCH -> 0x%X" % ((base + 4 + imm * 4) & 0xFFFFFFFFFFFFFFFF))
        else:
            print("  first word 0x%08X (not a branch)" % op)
    print("  FvLength=%d (0x%X)  HeaderLength=%d  Revision=%d  Attr=0x%X"
          % (fv_len, fv_len, hdr_len, rev, attr))
    pos = base + hdr_len
    end = min(len(d), base + fv_len)
    idx = 0
    while pos + 24 <= end:
        if d[pos:pos + 16] == b"\xff" * 16:
            break
        name = guid(d[pos:pos + 16])
        ic, ftype, fattr = struct.unpack_from("<HBB", d, pos + 16)
        size = d[pos + 20] | (d[pos + 21] << 8) | (d[pos + 22] << 16)
        state = d[pos + 23]
        print("  [%02d] off=0x%-6X size=0x%-6X type=0x%02X state=0x%02X %s"
              % (idx, pos - base, size, ftype, state, name))
        if size < 24 or pos + size > end:
            print("       bad size, stop")
            break
        # first section header type is at pos+24, 3-byte size follows
        sp = pos + 24
        if sp + 4 <= pos + size:
            stype = d[sp + 3]
            ssize = d[sp] | (d[sp + 1] << 8) | (d[sp + 2] << 16)
            print("       first section type=0x%02X size=0x%X" % (stype, ssize))
        pos += (size + 7) & ~7
        idx += 1
        if ftype == 0xF0:  # FV_IMAGE file, nested FV may follow
            pass


if __name__ == "__main__":
    data = load(sys.argv[1])
    if len(sys.argv) > 2:
        base = int(sys.argv[2], 0)
    else:
        i = data.find(FVH)
        base = i - 0x28 if i >= 0 else 0
    print("file=%s decompressed=%d FV base=0x%X" % (sys.argv[1], len(data), base))
    walk(data, base)
