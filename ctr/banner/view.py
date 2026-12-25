#!/usr/bin/env python3
"""Draw a finished banner (.bnr) from several angles, as the HOME Menu's camera sees it.

usage: view.py BANNER.bnr OUT.png

Everything drawn comes out of the file. The camera is the one in pycgfx's banner-camera.gltf.
The light is simplified: half from everywhere, the rest from the viewer's side. Half of the
sheet has a light background, the other half a dark one.
"""
import math
import sys

import bannerfile
import picture

WIDTH, HEIGHT = 400, 240
EYE_Y, EYE_Z, NEAR = 1.0, 44.786, 26.5
SCALE = HEIGHT / 2 / math.tan(math.radians(15))  # 30 degrees from top to bottom
ANGLES = [0, 20, 40, 60, 80, 90, 120, 150, 180, 210, 270, 330]
CLEAR, LIGHT, DARK = (0, 0, 0, 0), (236, 238, 242), (28, 30, 40)


def turned(model, degrees):
    """(x and y on the screen, distance) of every vertex."""
    c, s = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
    out = []
    for x, y, z in model.positions:
        far = EYE_Z - (z * c - x * s)
        out.append((WIDTH / 2 + (x * c + z * s) * SCALE / far, HEIGHT / 2 - (y + model.lift - EYE_Y) * SCALE / far, far))
    return out


def texels(texture):
    """rows[y][x] = (r, g, b, a), the first row at the top (v = 1)."""
    rows = [[None] * texture.width for _ in range(texture.height)]
    size, at = bannerfile.FORMATS[texture.format], 0
    for ty in range(0, texture.height, 8):
        for tx in range(0, texture.width, 8):
            for m in range(64):
                x, y = m & 1 | m >> 1 & 2 | m >> 2 & 4, m >> 1 & 1 | m >> 2 & 2 | m >> 3 & 4
                v = int.from_bytes(texture.data[at:at + size], "little")
                at += size
                rows[ty + y][tx + x] = {1: (v >> 16, v >> 8 & 255, v & 255, 255),
                                        2: ((v >> 11) * 255 // 31, (v >> 6 & 31) * 255 // 31, (v >> 1 & 31) * 255 // 31, (v & 1) * 255),
                                        3: ((v >> 11) * 255 // 31, (v >> 5 & 63) * 255 // 63, (v & 31) * 255 // 31, 255),
                                        4: ((v >> 12) * 17, (v >> 8 & 15) * 17, (v >> 4 & 15) * 17, (v & 15) * 17)}[texture.format]
    return rows


def draw(model, rows, degrees):
    """{(x, y): (r, g, b, a)} of the pixels the model covers."""
    if not model.turns:
        degrees = 0
    points = turned(model, degrees)
    c, s = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
    lit = [min(1, .5 + max(0, n[2] * c - n[0] * s)) for n in model.normals] if model.normals else [1] * len(points)
    wide, high = model.texture.width, model.texture.height
    out, depth = {}, {}

    def texel(x, y):
        return rows[min(max(y, 0), high - 1)][min(max(x, 0), wide - 1)]

    for n in range(0, len(model.corners), 3):
        three = model.corners[n:n + 3]
        (ax, ay, az), (bx, by, bz), (cx, cy, cz) = (points[k] for k in three)
        size = (bx - ax) * (cy - ay) - (cx - ax) * (by - ay)
        if size >= -1e-9:
            continue  # seen from behind, or edge-on
        uv = [model.uvs[k] for k in three]
        for y in range(max(0, math.ceil(min(ay, by, cy) - .5)), min(HEIGHT - 1, math.floor(max(ay, by, cy) - .5)) + 1):
            for x in range(max(0, math.ceil(min(ax, bx, cx) - .5)), min(WIDTH - 1, math.floor(max(ax, bx, cx) - .5)) + 1):
                px, py = x + .5, y + .5
                i = ((bx - px) * (cy - py) - (cx - px) * (by - py)) / size
                j = ((cx - px) * (ay - py) - (ax - px) * (cy - py)) / size
                k = 1 - i - j
                if i < 0 or j < 0 or k < 0:
                    continue
                near = i / az + j / bz + k / cz
                if near <= depth.get((x, y), 0):
                    continue
                depth[x, y] = near
                i, j, k = i / az / near, j / bz / near, k / cz / near
                u = (uv[0][0] * i + uv[1][0] * j + uv[2][0] * k) * wide - .5
                v = (1 - uv[0][1] * i - uv[1][1] * j - uv[2][1] * k) * high - .5
                light = lit[three[0]] * i + lit[three[1]] * j + lit[three[2]] * k
                left, top = math.floor(u), math.floor(v)
                u, v = u - left, v - top
                corners = texel(left, top), texel(left + 1, top), texel(left, top + 1), texel(left + 1, top + 1)
                shares = (1 - u) * (1 - v), u * (1 - v), (1 - u) * v, u * v
                *colour, alpha = (sum(t[ch] * w for t, w in zip(corners, shares)) for ch in range(4))
                out[x, y] = (*(light * c for c in colour), alpha / 255)
    return out


def framing(model):
    """Over a whole turn: free pixels at the left or right, top and bottom, and the least distance to the camera."""
    seen = [p for degrees in (range(360) if model.turns else [0]) for p in turned(model, degrees)]
    return (min(min(p[0] for p in seen), WIDTH - max(p[0] for p in seen)), min(p[1] for p in seen),
            HEIGHT - max(p[1] for p in seen), min(p[2] for p in seen))


def over(texel, ground):
    alpha = texel[3]
    return tuple(int(c * alpha + g * (1 - alpha)) for c, g in zip(texel, ground))


def sheet(model, angles=ANGLES, across=4):
    rows = texels(model.texture)
    drawn = [draw(model, rows, degrees) for degrees in angles]
    out = []
    for ground in (LIGHT, DARK):
        for n in range(0, len(drawn), across):
            line = drawn[n:n + across]
            out += [[over(one.get((x, y), CLEAR), ground) for one in line for x in range(WIDTH)] for y in range(HEIGHT)]
    return out


if __name__ == "__main__":
    with open(sys.argv[1], "rb") as source:
        found = bannerfile.read_cgfx(bannerfile.read_banner(source.read())[0])
    picture.png(sys.argv[2], sheet(found, *([] if found.turns else [[0]])))
    print("free pixels over a whole turn: %.0f at the sides, %.0f above, %.0f below; %.1f from the camera" % framing(found))
