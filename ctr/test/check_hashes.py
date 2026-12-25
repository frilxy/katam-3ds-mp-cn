#!/usr/bin/env python3
"""check_hashes.py EXPECTED AUTOTEST   compare state hashes: every expected one must be there.

EXPECTED has lines "hash FRAME VALUE" and "--" after each play (expect.js writes it).
AUTOTEST is the log of test/autotest.c; there a new play starts where the frame goes back."""
import re, sys


def plays(path):
    out, last = [{}], 0
    for line in open(path):
        m = re.search(r"\bhash (\d+) ([0-9a-f]{16})\b", line)
        if line.strip() == "--":
            out.append({})
            last = 0
        if not m:
            continue
        if int(m[1]) <= last:
            out.append({})
        last = int(m[1])
        out[-1][last] = m[2]
    return [p for p in out if p]


want, got = plays(sys.argv[1]), plays(sys.argv[2])
bad = [f"play {i + 1} frame {f}: {got[i].get(f, 'missing') if i < len(got) else 'missing'}, expected {h}"
       for i, p in enumerate(want) for f, h in p.items() if i >= len(got) or got[i].get(f) != h]
print("\n".join(bad) or f"all {sum(map(len, want))} hashes equal")
sys.exit(bool(bad) or not want)
