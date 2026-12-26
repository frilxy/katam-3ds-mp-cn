#!/usr/bin/env python3
"""Fail unless a finished .cia holds this program, and it is one with real online play and no test parts.

usage: check_program.py <file.cia> <program.elf> [<icon.png>]

With an icon (48x48), the file must show that picture in the HOME Menu, in both sizes.
"""
import os, pathlib, struct, subprocess, sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "banner"))
import picture

# In every program with the real network code, and in none with a stand-in for it.
WANTED = ["kn_session_init", "kn_session_frame", "kn_client_join", "kn_rb_run", "kn_udp_open"]
# Texts of parts that only test builds have.
FORBIDDEN = ["go on without it", "Test pattern", "Online play comes with a later version", "input.txt", "autotest"]


def unpack(d):
    """Undo the compression of a program: it runs from the end to the start."""
    sizes, more = struct.unpack("<II", d[-8:])
    out = bytearray(d) + bytes(more)
    stop, at, to = len(d) - (sizes & 0xFFFFFF), len(d) - (sizes >> 24), len(out)
    while at > stop:
        at -= 1
        flags = out[at]
        for bit in range(7, -1, -1):
            if at <= stop:
                break
            if flags >> bit & 1:
                at -= 2
                pair = out[at] | out[at + 1] << 8
                back = (pair & 0xFFF) + 3
                for _ in range((pair >> 12) + 3):
                    to -= 1
                    out[to] = out[to + back]
            else:
                at -= 1
                to -= 1
                out[to] = out[at]
    return bytes(out)


def part_of(cia, wanted):
    """A part of the program file, and whether programs in it are compressed."""
    d = pathlib.Path(cia).read_bytes()
    head, _, _, certs, ticket, tmd = struct.unpack_from("<IHHIII", d)
    ncch = sum((n + 63) & ~63 for n in (head, certs, ticket, tmd))
    assert d[ncch + 0x100:ncch + 0x104] == b"NCCH"
    exefs = ncch + struct.unpack_from("<I", d, ncch + 0x1A0)[0] * 0x200
    for i in range(10):
        name, at, size = struct.unpack_from("<8sII", d, exefs + i * 16)
        if name.rstrip(b"\0") == wanted:
            return d[exefs + 0x200 + at:][:size], d[ncch + 0x200 + 0xD] & 1
    sys.exit("%s: no %s in it" % (cia, wanted.decode()))


def code(cia):
    part, packed = part_of(cia, b".code")
    return unpack(part) if packed else part


def icon(smdh, at, size):
    """An icon of the HOME Menu as rows of (r, g, b): RGB565, in tiles of 8x8, each in Z-order."""
    rows = [[None] * size for _ in range(size)]
    for i, (v,) in enumerate(struct.iter_unpack("<H", smdh[at:at + size * size * 2])):
        tile, n = divmod(i, 64)
        x = tile % (size // 8) * 8 + (n & 1 | n >> 1 & 2 | n >> 2 & 4)
        y = tile // (size // 8) * 8 + (n >> 1 & 1 | n >> 2 & 2 | n >> 3 & 4)
        rows[y][x] = (v >> 11) * 255 / 31, (v >> 5 & 63) * 255 / 63, (v & 31) * 255 / 31
    return rows


def icon_differs(smdh, png):
    """The largest difference of a colour, above what 16 bits per pixel explain; None if it is the same picture."""
    drawn = picture.read(png)
    if len(drawn) != 48 or len(drawn[0]) != 48:
        return "not 48x48"
    for at, size in (0x2040, 24), (0x24C0, 48):
        want = drawn if size == 48 else picture.fitted(drawn, 24, 24, (0, 0, 24, 24))
        off = max(abs(a - b) for p, q in zip(icon(smdh, at, size), want) for x, y in zip(p, q) for a, b in zip(x, y))
        if off > 9:
            return "%dx%d: off by %d" % (size, size, off)
    return None


def segments(elf):
    d = pathlib.Path(elf).read_bytes()
    start, size, count = struct.unpack_from("<I", d, 28)[0], *struct.unpack_from("<HH", d, 42)
    for i in range(count):
        kind, at, _, _, length = struct.unpack_from("<5I", d, start + i * size)
        if kind == 1 and length:
            yield d[at:at + length]


cia, elf, *png = sys.argv[1:]
program, wrong = code(cia), []
if png:
    if not os.path.exists(png[0]):
        sys.exit("%s is missing: the release would get another icon." % png[0])
    differs = icon_differs(part_of(cia, b"icon")[0], png[0])
    if differs:
        sys.exit("%s: its icon is not %s (%s)." % (cia, png[0], differs))
at = 0
for part in segments(elf):
    found = program.find(part, at)
    if found < 0:
        sys.exit("%s does not hold the program %s." % (cia, elf))
    at = found + len(part)
nm = os.path.join(os.environ.get("DEVKITARM", "/opt/devkitpro/devkitARM"), "bin", "arm-none-eabi-nm")
names = {line.split()[-1] for line in subprocess.run([nm, elf], check=True, capture_output=True, text=True).stdout.splitlines() if line.split()[-2] in "tT"}
wrong += ["without " + name for name in WANTED if name not in names]
wrong += ["with the text %r" % text for text in FORBIDDEN if text.encode() in program]
if wrong:
    sys.exit("%s: a program %s." % (cia, ", ".join(wrong)))
print("%s: holds %s, with online play, without test parts%s" % (cia, os.path.basename(elf), ", with the right icon" if png else ""))
