#!/usr/bin/env python3
"""smdh_flags.py FILE.smdh: visible, 3D allowed, play time recorded. smdhtool has no option for it."""
import struct, sys

with open(sys.argv[1], "r+b") as f:
    if f.read(4) != b"SMDH":
        sys.exit("smdh_flags.py: not an SMDH file")
    f.seek(0x2028)
    f.write(struct.pack("<I", 0x105))
