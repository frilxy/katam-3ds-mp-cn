#!/usr/bin/env python3
"""sheet.py OUT.png COLUMNS SCREENSHOT.bmp...   screenshots of test/autotest.c in one picture"""
import struct, sys, zlib

out, cols, names = sys.argv[1], int(sys.argv[2]), sys.argv[3:]
W, H = 406, 246
rows = -(-len(names) // cols)
img = [bytearray(b"\x30" * (cols * W * 3)) for _ in range(rows * H)]
for n, name in enumerate(names):
    d = open(name, "rb").read()
    w, h = struct.unpack_from("<ii", d, 18)
    for y in range(h):
        src, row = d[54 + (h - 1 - y) * w * 3:][:w * 3], bytearray(w * 3)
        row[0::3], row[1::3], row[2::3] = src[2::3], src[1::3], src[0::3]
        x = n % cols * W * 3
        img[n // cols * H + y][x:x + w * 3] = row
chunk = lambda k, d: struct.pack(">I", len(d)) + k + d + struct.pack(">I", zlib.crc32(k + d))
open(out, "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", cols * W, len(img), 8, 2, 0, 0, 0))
                      + chunk(b"IDAT", zlib.compress(b"".join(b"\0" + bytes(r) for r in img))) + chunk(b"IEND", b""))
