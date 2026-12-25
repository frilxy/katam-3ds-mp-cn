#!/usr/bin/env python3
"""Every relocated word of a .3dsx must hold an offset inside the program: anything else is a
GBA address or an instruction that the loader would change."""
import struct, sys

d = open(sys.argv[1], 'rb').read()
_, hs, rhs, _, _, code, ro, data, bss = struct.unpack_from('<4sHHIIIIII', d)
counts = [struct.unpack_from('<II', d, hs + i * rhs) for i in range(3)]
page = lambda n: (n + 0xFFF) & ~0xFFF
total, sizes = page(code) + page(ro) + data, (code, ro, data - bss)
pos, start, bad, n = hs + 3 * rhs + sum(sizes), hs + 3 * rhs, 0, 0
for seg in range(3):
    for kind in range(2):
        at = 0
        for _ in range(counts[seg][kind]):
            skip, patch = struct.unpack_from('<HH', d, pos)
            pos, at = pos + 4, at + skip * 4
            for _ in range(patch):
                v = struct.unpack_from('<I', d, start + at)[0] & 0x0FFFFFFF if at < sizes[seg] else -1
                n += 1
                if not 0 <= v <= total:
                    bad += 1
                    print(f'segment {seg} offset {at:#x}: {v:#x}')
                at += 4
    start += sizes[seg]
print(f'{n} relocations, {bad} outside the program')
sys.exit(bad != 0)
