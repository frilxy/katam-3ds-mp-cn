"""Make the HOME Menu's 3D banner model of a logo: its shape cut out of a thick plate.

The outline is traced once; the front, the back and the walls between them all use its points,
so they meet exactly. Nothing is cut out by transparency, and the texture's colours go on beyond
the outline, so no empty pixel can show at an edge. The back is the front seen from behind.

Units are the HOME Menu camera's (view.py): at the origin it sees about 40 x 24.
"""
import math

import cgfx
import picture

WIDTH = 23.0  # of the logo; more than 27 has been seen cut off at the sides while it turns
HEIGHT = 16.0  # at most: a logo nearly as high as wide would not leave the room check.py asks for
LIFT = 1.6  # of its middle. The camera looks level from a height of 1
THICKNESS = 1.3
TEXTURE = (256, 256)
SWATCH = 8  # texels; the bottom row of the texture holds one swatch per wall colour
INSET = 0.8  # pixels the outline runs inside the logo's edge
STRAIGHT = 0.4  # pixels an outline may be off when points along it are left out
SMALLEST = 60  # square pixels; smaller holes are closed
SHADE = 0.8  # of the walls against the logo's rim, so that the depth shows
INK = (147, 64, 0)  # for walls whose rim is too dark for that: deep gold


def softened(rows):
    """Blurred by about a pixel, with an empty rim added."""
    width = len(rows[0]) + 4
    rows = [[0] * width] * 2 + [[0, 0, *row, 0, 0] for row in rows] + [[0] * width] * 2
    for _ in range(2):
        rows = [[(row[max(x - 1, 0)] + 2 * row[x] + row[min(x + 1, width - 1)]) / 4 for x in range(width)] for row in rows]
        rows = [*zip(*rows)]
        width = len(rows[0])
        rows = [[(row[max(x - 1, 0)] + 2 * row[x] + row[min(x + 1, width - 1)]) / 4 for x in range(width)] for row in rows]
        rows = [*zip(*rows)]
        width = len(rows[0])
    return rows


def outlines(alpha, level):
    """Closed lines around where alpha > level (marching squares), y up: outer ones run
    counter-clockwise, holes clockwise."""
    grid = softened(alpha)
    ahead, places = {}, {}
    for y in range(len(grid) - 1):
        for x in range(len(grid[0]) - 1):
            corners = [(y, x), (y, x + 1), (y + 1, x + 1), (y + 1, x)]
            values = [grid[r][c] for r, c in corners]
            inside = [v > level for v in values]
            if all(inside) or not any(inside):
                continue
            borders = []
            for k in range(4):
                n = (k + 1) % 4
                if inside[k] != inside[n]:
                    t = (level - values[k]) / (values[n] - values[k])
                    key = min(corners[k], corners[n]), max(corners[k], corners[n])
                    # Pixel centres are at .5; the rim is 2 wide.
                    places.setdefault(key, (corners[k][1] + (corners[n][1] - corners[k][1]) * t - 1.5,
                                            1.5 - corners[k][0] - (corners[n][0] - corners[k][0]) * t))
                    borders.append((inside[k], key))
            for k, (leaving, key) in enumerate(borders):
                if leaving:
                    ahead[borders[(k + 1) % len(borders)][1]] = key
    lines = []
    while ahead:
        first, key = ahead.popitem()
        line = [places[first]]
        while key != first:
            line.append(places[key])
            key = ahead.pop(key)
        lines.append(line)
    return lines


def area(line):
    return sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(line, line[1:] + line[:1])) / 2


def cross(a, b, c):
    return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])


def simplified(line, tolerance):
    """Douglas and Peucker's, on a closed line."""
    def keep(points):
        a, b = points[0], points[-1]
        length = math.dist(a, b) or 1
        off, k = max(((abs(cross(a, b, p)) / length, k) for k, p in enumerate(points[1:-1], 1)), default=(0, 0))
        return keep(points[:k + 1]) + keep(points[k:]) if off > tolerance else points[:1]

    far = max(range(len(line)), key=lambda k: math.dist(line[0], line[k]))
    return keep(line[:far + 1]) + keep(line[far:] + line[:1])


def contains(line, point):
    x, y = point
    hits = 0
    for a, b in zip(line, line[1:] + line[:1]):
        if (a[1] > y) != (b[1] > y):
            hits += x < a[0] + (b[0] - a[0]) * (y - a[1]) / (b[1] - a[1])
    return hits % 2 == 1


def bridged(outer, holes, at):
    """One ring of point numbers: every hole joined to the outline by a cut there and back."""
    def crosses(p, q, a, b):
        return (cross(p, q, a) > 0) != (cross(p, q, b) > 0) and (cross(a, b, p) > 0) != (cross(a, b, q) > 0)

    ring = list(outer)
    for hole in sorted(holes, key=lambda h: -max(at[n][0] for n in h)):
        start = max(range(len(hole)), key=lambda k: at[hole[k]][0])
        p = at[hole[start]]
        edges = [edge for line in (ring, *holes) for edge in zip(line, line[1:] + line[:1])]
        for k in sorted(range(len(ring)), key=lambda k: math.dist(at[ring[k]], p)):
            q = at[ring[k]]
            if any(crosses(p, q, at[a], at[b]) for a, b in edges if not {a, b} & {hole[start], ring[k]}):
                continue
            before, after = at[ring[k - 1]], at[ring[(k + 1) % len(ring)]]
            sides = cross(before, q, p) > 0, cross(q, after, p) > 0
            if all(sides) if cross(before, q, after) > 0 else any(sides):  # leaves towards the inside
                ring = ring[:k + 1] + hole[start:] + hole[:start + 1] + ring[k:]
                break
        else:
            raise SystemExit("extrude.py: a hole cannot be joined to its outline")
    return ring


def triangles(ring, at):
    """Cut off ears, the least needle-like first."""
    ring = list(ring)

    def quality(k):
        a, b, c = ring[k - 1], ring[k], ring[(k + 1) % len(ring)]
        size = cross(at[a], at[b], at[c])
        if size <= 1e-9:
            return 0
        for n in ring:
            if n not in (a, b, c) and cross(at[a], at[b], at[n]) >= 0 and cross(at[b], at[c], at[n]) >= 0 \
                    and cross(at[c], at[a], at[n]) >= 0:
                return 0
        return size / max(math.dist(at[a], at[b]), math.dist(at[b], at[c]), math.dist(at[c], at[a])) ** 2

    out = []
    ears = [quality(k) for k in range(len(ring))]
    while len(ring) > 3:
        k = max(range(len(ring)), key=ears.__getitem__)
        if not ears[k]:  # maybe one that a cut-off corner was in the way of, or a corner without area
            ears = [quality(k) for k in range(len(ring))]
            k = max(range(len(ring)), key=ears.__getitem__)
            if not ears[k]:
                k = min(range(len(ring)), key=lambda k: abs(cross(*(at[ring[(k + d) % len(ring)]] for d in (-1, 0, 1)))))
                if abs(cross(*(at[ring[(k + d) % len(ring)]] for d in (-1, 0, 1)))) > 1e-6:
                    raise SystemExit("extrude.py: the outline cannot be cut into triangles")
        if ears[k]:
            out.append((ring[k - 1], ring[k], ring[(k + 1) % len(ring)]))
        del ring[k], ears[k]
        for n in (k - 1, k % len(ring)):
            ears[n] = quality(n)
    if cross(*(at[n] for n in ring)) > 1e-9:
        out.append(tuple(ring))
    return out


def dithered(rows):
    """In the texture format's 16 steps a channel, errors spread as Floyd and Steinberg do."""
    rows = [[list(p) for p in row] for row in rows]
    for y, row in enumerate(rows):
        for x, texel in enumerate(row):
            for c in range(3):
                step = min(max(round(texel[c] / 17), 0), 15) * 17
                error, texel[c] = min(max(texel[c], 0), 255) - step, step
                for dx, dy, share in ((1, 0, 7), (-1, 1, 3), (0, 1, 5), (1, 1, 1)):
                    if 0 <= x + dx < len(row) and y + dy < len(rows):
                        rows[y + dy][x + dx][c] += error * share / 16
    return rows


def build(logo):
    """Positions, normals, texture coordinates, triangle corners and texture of the logo's model."""
    height, width = len(logo), len(logo[0])
    # A blur of this kind turns an edge into roughly a slope; higher up on it is further inside.
    level = 255 * .5 * (1 + math.erf(INSET / math.sqrt(2)))
    lines = outlines([[p[3] for p in row] for row in logo], level)
    lines = [simplified(line, STRAIGHT) for line in lines if abs(area(line)) >= SMALLEST]
    colours = picture.carried_on(logo)
    rows = TEXTURE[1] - SWATCH
    texels = picture.resized(colours, TEXTURE[0], rows)
    swatches = []
    scale = min(WIDTH / width, HEIGHT / height)

    def place(p):
        return (p[0] - width / 2) * scale, (p[1] + height / 2) * scale

    def swatch(a, b):
        """Where in the texture the rim's colour between two points of the outline is."""
        seen = []
        for t in (.1, .3, .5, .7, .9):
            x, y = a[0] + (b[0] - a[0]) * t, -a[1] - (b[1] - a[1]) * t
            seen.append(colours[min(max(int(y), 0), height - 1)][min(max(int(x), 0), width - 1)])
        colour = tuple(sorted(s[c] for s in seen)[2] * SHADE for c in range(3))
        if max(colour) < max(INK):
            colour = INK
        fits = [n for n, s in enumerate(swatches) if math.dist(s, colour) < 30]
        if not fits and len(swatches) < TEXTURE[0] // SWATCH:
            swatches.append(colour)
        n = min(range(len(swatches)), key=lambda n: math.dist(swatches[n], colour))
        return (n + .5) * SWATCH / TEXTURE[0], SWATCH / 2 / TEXTURE[1]

    positions, normals, uvs, corners = [], [], [], []

    def add(x, y, z, normal, uv):
        positions.append((x, y, z))
        normals.append(normal)
        uvs.append(uv)

    for shape in (line for line in lines if area(line) > 0):
        inner = [line for line in lines if area(line) < 0 and contains(shape, line[0])]
        points, rings = [], []
        for line in (shape, *inner):
            rings.append(list(range(len(points), len(points) + len(line))))
            points += line
        faces = triangles(bridged(rings[0], rings[1:], points), points)
        whole = sum(area(line) for line in (shape, *inner))
        if abs(sum(cross(*(points[n] for n in face)) / 2 for face in faces) - whole) > 1e-6 * whole:
            raise SystemExit("extrude.py: the triangles do not cover the shape")
        for z, turn in ((THICKNESS / 2, 1), (-THICKNESS / 2, -1)):
            first = len(positions)
            for p in points:
                # v runs up from the texture's last row.
                add(*place(p), z, (0, 0, turn), (p[0] / width, 1 + p[1] / height * rows / TEXTURE[1]))
            corners += [first + n for face in faces for n in face[::turn]]
        for line in (shape, *inner):
            outward = []
            for a, b in zip(line, line[1:] + line[:1]):
                length = math.dist(a, b)
                outward.append(((b[1] - a[1]) / length, (a[0] - b[0]) / length))
            for k, out in enumerate(outward):
                n = (k + 1) % len(line)
                first = len(positions)
                uv = swatch(line[k], line[n])
                for corner, beside in ((k, outward[k - 1]), (n, outward[n])):
                    normal = out
                    if out[0] * beside[0] + out[1] * beside[1] > .6:  # round, but for sharp corners
                        normal = (out[0] + beside[0], out[1] + beside[1])
                        length = math.hypot(*normal)
                        normal = (normal[0] / length, normal[1] / length)
                    for z in (THICKNESS / 2, -THICKNESS / 2):
                        add(*place(line[corner]), z, (*normal, 0), uv)
                corners += [first + n for n in (0, 1, 3, 0, 3, 2)]
    if len(positions) > 0xFFFF:
        raise SystemExit(f"extrude.py: {len(positions)} vertices are too many")
    strip = [swatches[min(x // SWATCH, len(swatches) - 1)] for x in range(TEXTURE[0])]
    strip = [tuple(round(c / 17) * 17 for c in s) for s in strip]
    texels = [[tuple(int(c) for c in p) for p in row] for row in dithered(texels) + [strip] * SWATCH]
    return positions, normals, uvs, corners, texels


def make(logo):
    """The CGFX file of a logo without specks."""
    *mesh, texels = build(logo)
    return cgfx.write("logo", *TEXTURE, cgfx.texture(*TEXTURE, texels), LIFT, *mesh)
