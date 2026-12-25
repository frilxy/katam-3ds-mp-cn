#!/usr/bin/env python3
"""Compare video_tile() with devkitPro's own tex3ds on the same random picture.

usage: check_tiles.py <test_main> <tex3ds> <scratch dir>
"""
import pathlib, random, struct, subprocess, sys, zlib

test_main, tex3ds, scratch = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3])
W, H = 240, 160
rng = random.Random(1)
px = [rng.randrange(0x8000) for _ in range(W * H)]


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def wide(v):
    return v << 3 | v >> 2


rows = bytearray()
for y in range(H):
    rows.append(0)
    for p in px[y * W:(y + 1) * W]:
        rows += bytes((wide(p & 31), wide(p >> 5 & 31), wide(p >> 10 & 31), 255))
names = [scratch / n for n in ("tile.raw", "tile.png", "ours.bin", "theirs.bin")]
raw, png, ours, theirs = names
try:
    raw.write_bytes(struct.pack("<%dH" % len(px), *px))
    png.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 6, 0, 0, 0))
                    + chunk(b"IDAT", zlib.compress(bytes(rows))) + chunk(b"IEND", b""))
    subprocess.run([test_main, "--tile", raw, ours], check=True)
    subprocess.run([tex3ds, "-r", "-f", "rgba5551", "-z", "none", "-o", theirs, png], check=True)
    a, b = ours.read_bytes(), theirs.read_bytes()
finally:
    for n in names:
        n.unlink(missing_ok=True)

if b[:4] == bytes((0, 0, 0, 2)):  # "not compressed, 0x20000 bytes"
    b = b[4:]
if len(b) != 256 * 256 * 2:
    sys.exit("check_tiles: unexpected tex3ds output of %d bytes" % len(b))
bad = 0
for y in range(H):
    for x in range(W):
        z = sum((x >> i & 1) << 2 * i | (y >> i & 1) << 2 * i + 1 for i in range(3))
        at = ((y // 8 * 32 + x // 8) * 64 + z) * 2
        bad += a[at:at + 2] != b[at:at + 2]
print("check_tiles: %d of %d pixels differ from tex3ds" % (bad, W * H))
sys.exit(bad != 0)
