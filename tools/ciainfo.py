#!/usr/bin/env python3
"""Print what a .cia asks the console for, read back from the built file.
usage: ciainfo.py FILE.cia   (unencrypted homebrew only)"""
import struct, sys

import app_version

d = open(sys.argv[1], "rb").read()
up = lambda n: (n + 63) & ~63
hdr, _, _, cert, tik, tmd, meta, size = struct.unpack_from("<IHHIIIIQ", d)
tik_at = up(hdr) + up(cert)
tmd_at = tik_at + up(tik)
ncch = tmd_at + up(tmd)
assert d[ncch + 0x100:ncch + 0x104] == b"NCCH", "content is encrypted or missing"
ex = ncch + 0x200
print("title id        %016x" % struct.unpack_from(">Q", d, tik_at + 0x1DC)[0])
version = struct.unpack_from(">H", d, tmd_at + 0x140 + 0x9C)[0]
print("title version   %d, shown as %s" % (version, app_version.text(version)))
print("product code   ", d[ncch + 0x150:ncch + 0x160].rstrip(b"\0").decode())
print("name           ", d[ex:ex + 8].rstrip(b"\0").decode())
print("stack size      0x%x" % struct.unpack_from("<I", d, ex + 0x1C)[0])
acc = ex + 0x200                       # ARM11 local capabilities
f1, f2, f0, prio = d[acc + 0xC], d[acc + 0xD], d[acc + 0xE], d[acc + 0xF]
print("L2 cache        %s" % bool(f1 & 1))
print("804 MHz         %s" % bool(f1 & 2))
print("New 3DS memory  %s" % {0: "legacy (64 MB)", 1: "124 MB", 2: "178 MB"}.get(f2 & 15, f2 & 15))
print("Old 3DS memory  mode %d, affinity mask %d, ideal core %d, priority %d" % (f0 >> 4, f0 >> 2 & 3, f0 & 3, prio))
print("services       ", " ".join(d[acc + 0x50 + i * 8:acc + 0x58 + i * 8].rstrip(b"\0").decode() for i in range(34)).split("  ")[0])
svcs, flags = set(), 0
for i in range(28):
    w = struct.unpack_from("<I", d, acc + 0x170 + i * 4)[0]
    if w >> 27 == 0b11110:
        svcs |= {(w >> 24 & 7) * 24 + b for b in range(24) if w >> b & 1}
    elif w >> 23 == 0b111111110:
        flags = w & 0x7FFFFF
print("kernel flags    0x%x: core 2 %s, memory type %d" % (flags, bool(flags & 0x2000), flags >> 8 & 15))
print("system calls   ", len(svcs), "allowed; Luma ones:", sorted(hex(s) for s in svcs if s >= 0xA0))
