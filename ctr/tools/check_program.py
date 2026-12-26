#!/usr/bin/env python3
"""Fail unless a finished .cia holds this program, and it is one with real online play and no test parts.

usage: check_program.py <file.cia> <program.elf>
"""
import os, pathlib, struct, subprocess, sys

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


def code(cia):
    d = pathlib.Path(cia).read_bytes()
    head, _, _, certs, ticket, tmd = struct.unpack_from("<IHHIII", d)
    ncch = sum((n + 63) & ~63 for n in (head, certs, ticket, tmd))
    assert d[ncch + 0x100:ncch + 0x104] == b"NCCH"
    exefs = ncch + struct.unpack_from("<I", d, ncch + 0x1A0)[0] * 0x200
    for i in range(10):
        name, at, size = struct.unpack_from("<8sII", d, exefs + i * 16)
        if name.rstrip(b"\0") == b".code":
            part = d[exefs + 0x200 + at:][:size]
            return unpack(part) if d[ncch + 0x200 + 0xD] & 1 else part
    sys.exit(cia + ": no program in it")


def segments(elf):
    d = pathlib.Path(elf).read_bytes()
    start, size, count = struct.unpack_from("<I", d, 28)[0], *struct.unpack_from("<HH", d, 42)
    for i in range(count):
        kind, at, _, _, length = struct.unpack_from("<5I", d, start + i * size)
        if kind == 1 and length:
            yield d[at:at + length]


cia, elf = sys.argv[1:]
program, wrong = code(cia), []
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
print("%s: holds %s, with online play, without test parts" % (cia, os.path.basename(elf)))
