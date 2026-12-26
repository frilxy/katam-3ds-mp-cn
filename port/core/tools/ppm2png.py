#!/usr/bin/env python3
"""ppm2png.py out.png in.ppm...  -- put PPM pictures side by side in one PNG, 2 rows if many."""
import struct, sys, zlib
def read(p):
    d = open(p, 'rb').read(); f = d.split(None, 4)
    w, h = int(f[1]), int(f[2]); return w, h, d[-w*h*3:]
ims = [read(p) for p in sys.argv[2:]]
cols = min(4, len(ims)); w, h = ims[0][:2]
rows = b''
for r in range(0, len(ims), cols):
    row = ims[r:r+cols]
    for y in range(h):
        rows += b'\0' + b''.join(i[2][y*w*3:(y+1)*w*3] for i in row) + bytes((cols-len(row))*w*3)
n = (len(ims) + cols - 1) // cols
ch = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
open(sys.argv[1], 'wb').write(b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>IIBBBBB', w*cols, h*n, 8, 2, 0, 0, 0))
    + ch(b'IDAT', zlib.compress(rows)) + ch(b'IEND', b''))
