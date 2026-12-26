#!/usr/bin/env python3
"""Makes source/rom_ranges.c: ranges.py ROM art.txt sound.txt OUT, or without OUT: is the table right for this ROM?"""
import hashlib, re, sys

PAGE = 0x1000  # whole pages: the card is read in blocks anyway
GAP = 0x8000   # reading this much takes about as long as another place on the card
OUT = "source/rom_ranges.c"


def load(name):
    with open(name) as f:
        return [tuple(map(int, line.split())) for line in f]


def join(ranges):
    out = []
    for at, size in sorted(ranges):
        start, end = at // PAGE * PAGE, -(-(at + size) // PAGE) * PAGE
        if out and start - out[-1][1] <= GAP:
            out[-1][1] = max(out[-1][1], end)
        else:
            out.append([start, end])
    return out


def without(ranges, taken):
    out = []
    for start, end in ranges:
        for a, b in taken:
            if b <= start or a >= end:
                continue
            if a > start:
                out.append([start, a])
            start = b
        if start < end:
            out.append([start, end])
    return out


def digest(rom, ranges):
    return hashlib.sha1(b"".join(rom[a:b] for a, b in ranges)).digest()


def show(name, ranges):
    items = ["{0x%06x, 0x%05x}" % (a, b - a) for a, b in ranges]
    lines = ["    " + ", ".join(items[i:i + 5]) + "," for i in range(0, len(items), 5)]
    return "static const RomRange %s[] = {\n%s\n};\n" % (name, "\n".join(lines))


rom = open(sys.argv[1], "rb").read()
if len(sys.argv) > 4:
    art = join(load(sys.argv[2]) + [(0, 0x100)])  # with the header
    sound = without(join(load(sys.argv[3])), art)
    parts = [("art", art), ("sound", sound)]
    text = "// Made by test/ranges.mk: the parts of the ROM that the menu needs first, {offset, size}. Do not edit.\n"
    text += '#include "romread.h"\n\n' + "\n".join(show(n, r) for n, r in parts)
    text += "\nconst RomPlan rom_plan = {0x%x, {\n" % len(rom)
    for n, r in parts:
        text += "    {%s, %d, {%s}},\n" % (n, len(r), ", ".join("0x%02x" % b for b in digest(rom, r)))
    text += "}};\n"
    with open(sys.argv[4], "w") as f:
        f.write(text)
text = open(sys.argv[4] if len(sys.argv) > 4 else OUT).read()
bad = False
taken = []
for name, body in re.findall(r"RomRange (\w+)\[\] = \{(.*?)\};", text, re.S):
    r = [(int(a, 16), int(a, 16) + int(n, 16)) for a, n in re.findall(r"\{(0x\w+), (0x\w+)\}", body)]
    want = re.search(r"\{%s, (\d+), \{(.*?)\}\}" % name, text)
    right = want and int(want[1]) == len(r) and bytes(int(v, 16) for v in want[2].split(", ")) == digest(rom, r)
    right = right and r == sorted(r) and r[-1][1] <= len(rom)
    taken = sorted(taken + r)
    right = right and all(a[1] <= b[0] for a, b in zip(taken, taken[1:]))
    bad |= not right
    print("%s %s: %d places, %d KB" % ("ok  " if right else "FAIL", name, len(r), sum(b - a for a, b in r) // 1024))
sys.exit(bad or not taken)
