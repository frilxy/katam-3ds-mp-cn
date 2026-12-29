#!/usr/bin/env python3
"""Sum up the speedtest.txt of a console: what is wrong, the verdicts, the main times.

usage: read_speedtest.py <speedtest.txt>
Exit status: 0 nothing wrong, 1 something is, 2 not a complete result of a console.
"""
import re, sys

if len(sys.argv) != 2:
    sys.exit(__doc__)
lines = open(sys.argv[1], encoding="utf-8", errors="replace").read().splitlines()
if not lines or not lines[0].startswith("Speed test"):
    sys.exit("This is not a file of the speed test.")
unusable = []
if "END" not in (line.strip() for line in lines):
    unusable.append("The test did not finish. It stopped after: " + lines[-1].strip())
if any(line.startswith("EMULATOR") for line in lines):
    unusable.append("Made in an emulator: the times say nothing about a console.")

BAD = re.compile(r"\bFAIL\b|\bWRONG\b|\bMISSING\b|\bABOVE\b|does not fit|over the limit|will stop the program|^Memory map: (?!good)")
SHOW = re.compile(r"^(Host|Clock|Cores (?:that run|for threads)|Memory map:|Page at address 0:|Game memory:|Classic view|Wide view|Wide frames|Frame,|Busiest|Replayed frame|"
                  r"Covers:|Snapshot|Restore|Lean |Drawing by |Rollback \d+|Old way|(classic|268x160|400x240), |Check of|\s*\d+ (replayed frames|frames back))")
# Over the target: 16, and more than the 4 frames that an Old 3DS rolls back.
over = ("16 ", " 8 frames back", "12 frames back") if any(re.match(r"(ON|AS) AN OLD 3DS", line) for line in lines) else ("16 ",)
bad = [line.strip() for line in lines if BAD.search(line) and not line.startswith(over + ("For comparison",))]
for title, part in (("NOT USABLE", unusable), ("WRONG OR TOO SLOW", bad),
                    ("RESULTS", [line.strip() for line in lines if SHOW.search(line) and line.strip() not in bad])):
    if part:
        print(title + "\n  " + "\n  ".join(dict.fromkeys(part)))
sys.exit(2 if unusable else 1 if bad else 0)
