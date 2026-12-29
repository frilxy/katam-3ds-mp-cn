#!/usr/bin/env python3
"""A QR code for FBI's "Remote Install, Scan QR Code": the download address of a .cia as a picture.

    python3 tools/fbi_qr.py https://example.org/app.cia qr.png

Needs nothing but Python. Byte mode, error correction M, versions 1 to 9 (up to 180 characters).
"""

import struct
import sys
import zlib

# version: (all codewords, error correction codewords per block, [(blocks, data codewords each), ...]), level M
BLOCKS = {
    1: (26, 10, [(1, 16)]), 2: (44, 16, [(1, 28)]), 3: (70, 26, [(1, 44)]),
    4: (100, 18, [(2, 32)]), 5: (134, 24, [(2, 43)]), 6: (172, 16, [(4, 27)]),
    7: (196, 18, [(4, 31)]), 8: (242, 22, [(2, 38), (2, 39)]), 9: (292, 22, [(3, 36), (2, 37)]),
}
ALIGN = {1: [], 2: [6, 18], 3: [6, 22], 4: [6, 26], 5: [6, 30], 6: [6, 34],
         7: [6, 22, 38], 8: [6, 24, 42], 9: [6, 26, 46]}
MASKS = [
    lambda x, y: (x + y) % 2 == 0, lambda x, y: y % 2 == 0, lambda x, y: x % 3 == 0,
    lambda x, y: (x + y) % 3 == 0, lambda x, y: (x // 3 + y // 2) % 2 == 0,
    lambda x, y: x * y % 2 + x * y % 3 == 0, lambda x, y: (x * y % 2 + x * y % 3) % 2 == 0,
    lambda x, y: ((x + y) % 2 + x * y % 3) % 2 == 0,
]

EXP, LOG = [0] * 512, [0] * 256
_v = 1
for _i in range(255):
    EXP[_i], LOG[_v] = _v, _i
    _v <<= 1
    if _v & 0x100:
        _v ^= 0x11D
for _i in range(255, 512):
    EXP[_i] = EXP[_i - 255]


def mul(a, b):
    return 0 if a == 0 or b == 0 else EXP[LOG[a] + LOG[b]]


def correction(data, count):
    """The Reed-Solomon codewords that follow a block of data."""
    gen = [1]  # highest power first
    for i in range(count):
        gen = [a ^ mul(b, EXP[i]) for a, b in zip(gen + [0], [0] + gen)]
    rest = [0] * count
    for byte in data:
        factor = byte ^ rest[0]
        rest = rest[1:] + [0]
        for i in range(count):
            rest[i] ^= mul(gen[i + 1], factor)
    return rest


def codewords(text):
    data = text.encode("utf-8")
    version = next((v for v in sorted(BLOCKS) if sum(n * k for n, k in BLOCKS[v][2]) - 2 >= len(data)), None)
    if version is None:
        sys.exit(f"{len(data)} characters are too many: 180 at most.")
    total, ec, groups = BLOCKS[version]
    room = sum(n * k for n, k in groups)
    bits = "0100" + format(len(data), "08b") + "".join(format(b, "08b") for b in data)
    bits += "0" * min(4, room * 8 - len(bits))
    bits += "0" * (-len(bits) % 8)
    words = [int(bits[i:i + 8], 2) for i in range(0, len(bits), 8)]
    words += [(0xEC, 0x11)[i % 2] for i in range(room - len(words))]
    blocks, at = [], 0
    for count, size in groups:
        for _ in range(count):
            blocks.append(words[at:at + size])
            at += size
    checks = [correction(b, ec) for b in blocks]
    out = [b[i] for i in range(max(map(len, blocks))) for b in blocks if i < len(b)]
    out += [c[i] for i in range(ec) for c in checks]
    assert len(out) == total
    return version, out


def matrix(text):
    version, words = codewords(text)
    size = version * 4 + 17
    dark = [[False] * size for _ in range(size)]
    fixed = [[False] * size for _ in range(size)]

    def put(x, y, value, grid=None):
        (grid or dark)[y][x], fixed[y][x] = bool(value), True

    for i in range(size):
        put(6, i, i % 2 == 0)
        put(i, 6, i % 2 == 0)
    for cx, cy in ((3, 3), (size - 4, 3), (3, size - 4)):
        for dy in range(-4, 5):
            for dx in range(-4, 5):
                if 0 <= cx + dx < size and 0 <= cy + dy < size:
                    put(cx + dx, cy + dy, max(abs(dx), abs(dy)) not in (2, 4))
    places = ALIGN[version]
    for cx in places:
        for cy in places:
            if (cx, cy) in ((6, 6), (6, places[-1]), (places[-1], 6)):
                continue
            for dy in range(-2, 3):
                for dx in range(-2, 3):
                    put(cx + dx, cy + dy, max(abs(dx), abs(dy)) != 1)

    def put_format(mask, grid=None):
        value = mask  # level M is 00
        rest = value
        for _ in range(10):
            rest = (rest << 1) ^ ((rest >> 9) * 0x537)
        bits = ((value << 10) | rest) ^ 0x5412
        bit = lambda i: bits >> i & 1
        for i in range(6):
            put(8, i, bit(i), grid)
        put(8, 7, bit(6), grid)
        put(8, 8, bit(7), grid)
        put(7, 8, bit(8), grid)
        for i in range(9, 15):
            put(14 - i, 8, bit(i), grid)
        for i in range(8):
            put(size - 1 - i, 8, bit(i), grid)
        for i in range(8, 15):
            put(8, size - 15 + i, bit(i), grid)
        put(8, size - 8, True, grid)

    put_format(0)
    if version >= 7:
        rest = version
        for _ in range(12):
            rest = (rest << 1) ^ ((rest >> 11) * 0x1F25)
        bits = version << 12 | rest
        for i in range(18):
            a, b = size - 11 + i % 3, i // 3
            put(a, b, bits >> i & 1)
            put(b, a, bits >> i & 1)

    i, right = 0, size - 1
    while right >= 1:
        if right == 6:
            right = 5
        for vert in range(size):
            for j in range(2):
                x = right - j
                y = size - 1 - vert if (right + 1) & 2 == 0 else vert
                if not fixed[y][x] and i < len(words) * 8:
                    dark[y][x] = bool(words[i >> 3] >> (7 - (i & 7)) & 1)
                    i += 1
        right -= 2
    assert i == len(words) * 8

    best = None
    for number, rule in enumerate(MASKS):
        trial = [[dark[y][x] ^ (rule(x, y) and not fixed[y][x]) for x in range(size)] for y in range(size)]
        put_format(number, trial)
        score = penalty(trial)
        if best is None or score < best[0]:
            best = (score, trial)
    return best[1]


def penalty(m):
    size, score = len(m), 0
    lines = [row for row in m] + [[m[y][x] for y in range(size)] for x in range(size)]
    for line in lines:
        run = 1
        for a, b in zip(line, line[1:]):
            run = run + 1 if a == b else 1
            score += 3 if run == 5 else 1 if run > 5 else 0
        text = "".join("1" if v else "0" for v in line)
        for pattern in ("10111010000", "00001011101"):
            start = text.find(pattern)
            while start >= 0:
                score += 40
                start = text.find(pattern, start + 1)
    for y in range(size - 1):
        for x in range(size - 1):
            if m[y][x] == m[y][x + 1] == m[y + 1][x] == m[y + 1][x + 1]:
                score += 3
    share = sum(map(sum, m)) * 100 // (size * size)
    return score + abs(share - 50) // 5 * 10


def png(m, path, scale=10, border=4):
    side = (len(m) + 2 * border) * scale
    rows = []
    for y in range(side):
        my = y // scale - border
        row = bytearray([255]) * side
        if 0 <= my < len(m):
            for mx, value in enumerate(m[my]):
                if value:
                    left = (mx + border) * scale
                    row[left:left + scale] = bytes(scale)
        rows.append(b"\0" + bytes(row))

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", side, side, 8, 0, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(b"".join(rows), 9)) + chunk(b"IEND", b""))
    return side


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    m = matrix(sys.argv[1])
    side = png(m, sys.argv[2])
    print(f"{sys.argv[2]}: {len(m)}x{len(m)} modules, {side}x{side} pixels, {len(sys.argv[1])} characters")
