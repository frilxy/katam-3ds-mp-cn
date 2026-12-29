"""Pictures as rows of (r, g, b, a): read, crop, clean up, resize, write. ffmpeg does the decoding."""
import math
import struct
import subprocess
import zlib

SPECK = 0.01  # loose bits smaller than this part of the biggest one are left out


def read(path, ffmpeg="ffmpeg"):
    done = subprocess.run([ffmpeg, "-v", "error", "-i", str(path), "-frames:v", "1", "-pix_fmt", "rgba",
                           "-f", "image2pipe", "-c:v", "pam", "-"], stdout=subprocess.PIPE)
    if done.returncode:
        raise SystemExit(f"{path}: cannot be read")
    head, _, body = done.stdout.partition(b"ENDHDR\n")
    size = dict(line.split(b" ", 1) for line in head.splitlines()[1:])
    width, height = int(size[b"WIDTH"]), int(size[b"HEIGHT"])
    if int(size[b"DEPTH"]) != 4 or len(body) != width * height * 4:
        raise SystemExit(f"{path}: cannot be read")
    texels = list(struct.iter_unpack("4B", body))
    return [texels[y * width:(y + 1) * width] for y in range(height)]


def read_plain(path):
    """A PNG as png() writes them."""
    data = path.read_bytes()
    at, body = 8, b""
    while at < len(data):
        size, kind = struct.unpack_from(">I4s", data, at)
        chunk = data[at + 8:at + 8 + size]
        if kind == b"IHDR":
            width, height, depth, colour = struct.unpack_from(">IIBB", chunk)
        body += chunk if kind == b"IDAT" else b""
        at += size + 12
    raw, line = zlib.decompress(body), 1 + 4 * width
    if (depth, colour) != (8, 6) or any(raw[::line]):
        raise SystemExit(f"{path}: another kind of PNG than expected")
    return [list(struct.iter_unpack("4B", raw[y * line + 1:(y + 1) * line])) for y in range(height)]


def without_specks(picture):
    """The picture with loose specks (a tiny "TM") made transparent, cropped to what is left."""
    height, width = len(picture), len(picture[0])
    seen = [[p[3] < 32 for p in row] for row in picture]
    pieces = []
    for y in range(height):
        for x in range(width):
            if seen[y][x]:
                continue
            seen[y][x] = True
            piece, stack = [], [(y, x)]
            while stack:
                r, c = stack.pop()
                piece.append((r, c))
                for near in ((r + 1, c), (r - 1, c), (r, c + 1), (r, c - 1)):
                    if 0 <= near[0] < height and 0 <= near[1] < width and not seen[near[0]][near[1]]:
                        seen[near[0]][near[1]] = True
                        stack.append(near)
            pieces.append(piece)
    if not pieces:
        raise SystemExit("the logo is empty")
    biggest = max(map(len, pieces))
    keep = [at for piece in pieces if len(piece) >= SPECK * biggest for at in piece]
    out = [[(0, 0, 0, 0)] * width for _ in range(height)]
    for r, c in keep:
        out[r][c] = picture[r][c]
    top, bottom = min(r for r, _ in keep), max(r for r, _ in keep)
    left, right = min(c for _, c in keep), max(c for _, c in keep)
    return [row[left:right + 1] for row in out[top:bottom + 1]]


def carried_on(picture, reach=24):
    """(r, g, b) without transparency: the colours just inside the edge go on beyond it. The
    outermost pixels are not used, because they hold some of the background they were cut from."""
    height, width = len(picture), len(picture[0])
    near = [(0, 1), (1, 0), (0, -1), (-1, 0), (1, 1), (1, -1), (-1, 1), (-1, -1)]

    def around(y, x):
        return [(y + dy, x + dx) for dy, dx in near if 0 <= y + dy < height and 0 <= x + dx < width]

    solid = [[p[3] >= 250 for p in row] for row in picture]
    out = [[p[:3] if solid[y][x] and all(solid[r][c] for r, c in around(y, x)) else None
            for x, p in enumerate(row)] for y, row in enumerate(picture)]
    edge = {(y, x) for y in range(height) for x in range(width)
            if out[y][x] is None and any(out[r][c] for r, c in around(y, x))}
    for _ in range(reach):
        fresh = {}
        for y, x in edge:
            known = [out[r][c] for r, c in around(y, x) if out[r][c]]
            fresh[y, x] = tuple(sum(k[n] for k in known) / len(known) for n in range(3))
        for (y, x), colour in fresh.items():
            out[y][x] = colour
        edge = {at for y, x in edge for at in around(y, x) if out[at[0]][at[1]] is None}
    return [[p or (0, 0, 0) for p in row] for row in out]


def enlarged(picture, least=480):
    """Pixel art made of whole squares, so that outlines and texture keep its pixels: every pixel
    repeated until the longer side has at least this many. Larger pictures stay as they are."""
    times = -(-least // max(len(picture), len(picture[0])))
    if times < 2:
        return picture
    return [[p for p in row for _ in range(times)] for row in picture for _ in range(times)]


def resized(rows, width, height):
    """Lanczos, any number of channels, results not rounded. Transparency must be premultiplied."""
    def weights(old, new):
        stretch = max(1, old / new)
        out = []
        for n in range(new):
            middle = (n + .5) * old / new - .5
            taps = {}
            for k in range(math.ceil(middle - 3 * stretch), math.floor(middle + 3 * stretch) + 1):
                t = math.pi * (k - middle) / stretch
                at = min(max(k, 0), old - 1)
                taps[at] = taps.get(at, 0) + (3 * math.sin(t) * math.sin(t / 3) / (t * t) if t else 1)
            total = sum(taps.values())
            out.append([(k, w / total) for k, w in taps.items()])
        return out

    channels = range(len(rows[0][0]))
    across, down = weights(len(rows[0]), width), weights(len(rows), height)
    narrow = [[tuple(sum(row[k][c] * w for k, w in taps) for c in channels) for taps in across] for row in rows]
    return [[tuple(sum(narrow[k][x][c] * w for k, w in taps) for c in channels) for x in range(width)] for taps in down]


def fitted(picture, width, height, box):
    """The picture as large as fits into box = (left, top, width, height) of an empty one."""
    scale = min(box[2] / len(picture[0]), box[3] / len(picture))
    w, h = round(len(picture[0]) * scale), round(len(picture) * scale)
    small = resized([[(r * a / 255, g * a / 255, b * a / 255, a) for r, g, b, a in row] for row in picture], w, h)
    left, top = box[0] + (box[2] - w) // 2, box[1] + (box[3] - h) // 2
    out = [[(0, 0, 0, 0)] * width for _ in range(height)]
    for y, row in enumerate(small):
        for x, (r, g, b, a) in enumerate(row):
            a = min(max(a, 0), 255)
            if a >= .5:
                out[top + y][left + x] = (*(min(max(round(c * 255 / a), 0), 255) for c in (r, g, b)), round(a))
    return out


def png(path, rows):
    kind = {3: 2, 4: 6}[len(rows[0][0])]
    raw = b"".join(b"\0" + b"".join(bytes(p) for p in row) for row in rows)

    def chunk(name, data):
        return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))

    with open(path, "wb") as out:
        out.write(b"\x89PNG\r\n\x1a\n"
                  + chunk(b"IHDR", struct.pack(">IIBBBBB", len(rows[0]), len(rows), 8, kind, 0, 0, 0))
                  + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))
