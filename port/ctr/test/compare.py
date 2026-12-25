#!/usr/bin/env python3
"""First difference between the console trace and the node trace, and between memory dumps.

compare.py <console trace> <reference dir> <test.elf> [dump frames...]

Function pointers differ by design: an address inside the program on the console, a small table
index in wasm. A pair counts as equal if the same address always meets the same index.
"""
import bisect, os, struct, subprocess, sys

con, ref, elf, frames = sys.argv[1], sys.argv[2], sys.argv[3], [int(a) for a in sys.argv[4:]]
NM = "/opt/devkitpro/devkitARM/bin/arm-none-eabi-nm"


def load(path):
    d = {}
    for line in open(path):
        k, *v = line.split()
        d[k] = v
    return d


a, b = load(con), load(os.path.join(ref, "ref-trace.txt"))
for name, i in (("VRAM", 0), ("palettes", 1), ("OAM", 2), ("random number", 3), ("picture", None)):
    keys = [k for k in a if k in b and (k[0] == "p") == (i is None)]
    bad = [k for k in keys if (a[k] != b[k] if i is None else a[k][i] != b[k][i])]
    print(f"{name:14} {len(keys)} frames compared, {len(bad)} differ" + (f", first: {bad[0]}" if bad else ""))

sym = sorted((int(p[0], 16) & ~1, p[2]) for p in
             (l.split() for l in subprocess.run([NM, elf], capture_output=True, text=True, check=True).stdout.splitlines())
             if len(p) == 3 and p[1] in "tTdDbBrRWA" and 0x100000 <= int(p[0], 16) < 0x1000000)
addr = [s[0] for s in sym]
end = next(s[0] for s in sym if s[1] == "__end__")


def where(v):
    i = bisect.bisect(addr, v) - 1
    return f"{sym[i][1]}+{(v & ~1) - sym[i][0]:#x}"


for f in frames:
    x, y = (open(os.path.join(d, n), "rb").read() for d, n in ((os.path.dirname(con), f"dump-{f}.bin"), (ref, f"ref-dump-{f}.bin")))
    fwd, back, pointers, diff = {}, {}, 0, []
    for o in range(0, len(x), 4):
        p, q = struct.unpack_from("<I", x, o)[0], struct.unpack_from("<I", y, o)[0]
        if p == q:
            continue
        if 0x100000 <= p < end and q < 0x4000 and fwd.setdefault(p, q) == q and back.setdefault(q, p) == p:
            pointers += 1
            continue
        at = 0x02000000 + o if o < 0x40000 else 0x03000000 + o - 0x40000
        if not 0x030017F0 <= at < 0x030019F0:  # the interrupt routine's RAM copy; the node build has none
            diff.append((at, p, q))
    print(f"dump {f}: {pointers} function pointers, {len(diff)} other words differ")
    for at, p, q in diff[:30]:
        print(f"   {at:08X}: console {p:08X} node {q:08X}" + (f"  {where(p)}" if 0x100000 <= p < end else ""))
