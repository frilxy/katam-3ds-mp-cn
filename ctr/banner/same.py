#!/usr/bin/env python3
"""Take a banner model that is known to work apart, build it again with cgfx.py and compare.

usage: same.py KNOWN.cgfx    a model made by pycgfx: one textured mesh, RGBA4, nothing animated

Every byte has to be the same but the six numbers of the bounding box, which the HOME Menu does
not use and which may differ in the last bits.
"""
import math
import struct
import sys

import bannerfile
import cgfx


def rebuilt(known):
    m = bannerfile.read_cgfx(known)
    return cgfx.write(m.name, m.texture.width, m.texture.height, m.texture.data, m.lift, m.positions, m.normals,
                      m.uvs, m.corners, m.texture.format)


if __name__ == "__main__":
    with open(sys.argv[1], "rb") as source:
        old = source.read()
    new = rebuilt(old)
    other = [n for n in range(0, len(old), 4) if old[n:n + 4] != new[n:n + 4]]
    close = all(math.isclose(*(struct.unpack_from("<f", d, n)[0] for d in (old, new)), abs_tol=1e-5) for n in other)
    if len(old) != len(new) or len(other) > 6 or not close:
        sys.exit(f"{sys.argv[1]}: differs at {', '.join(hex(n) for n in other[:20])}")
    print(f"{sys.argv[1]}: {len(old)} bytes, rebuilt the same but for {len(other)} numbers of the bounding box")
