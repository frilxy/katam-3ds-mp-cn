#!/usr/bin/env python3
"""sheet.py out.png picture.bin...   240x160 BGR555 pictures side by side, three in a row."""
import struct, sys, zlib

out, names = sys.argv[1], sys.argv[2:]
rows = -(-len(names) // 3)
img = bytearray(720 * rows * 160 * 3)
for n, name in enumerate(names):
    px = struct.unpack('<38400H', open(name, 'rb').read())
    for i, c in enumerate(px):
        o = ((n // 3 * 160 + i // 240) * 720 + n % 3 * 240 + i % 240) * 3
        img[o:o + 3] = bytes(((c >> s & 31) * 255 // 31) for s in (0, 5, 10))
raw = b''.join(b'\0' + bytes(img[y * 2160:(y + 1) * 2160]) for y in range(rows * 160))
chunk = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
open(out, 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>2I5B', 720, rows * 160, 8, 2, 0, 0, 0))
                      + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))
