#!/usr/bin/env python3
"""Draw the icon and banner and synthesise the banner sound. Original work: four
plain coloured balls and a mirror. Python standard library only.

usage: make_art.py <output dir>    writes icon.png, banner.png, banner.wav
"""
import math, pathlib, struct, sys, wave, zlib

OUT = pathlib.Path(sys.argv[1])
COLOURS = [(255, 150, 190), (255, 220, 70), (255, 95, 80), (110, 220, 110)]  # as in source/nametag.c
SS = 4  # samples per pixel edge


def png(path, w, h, shade):
    """shade(x, y) -> (r, g, b, a) in 0..255 at a point in pixel units."""
    rows = bytearray()
    for y in range(h):
        rows.append(0)
        for x in range(w):
            acc = [0.0] * 4
            for sy in range(SS):
                for sx in range(SS):
                    r, g, b, a = shade(x + (sx + .5) / SS, y + (sy + .5) / SS)
                    acc[0] += r * a
                    acc[1] += g * a
                    acc[2] += b * a
                    acc[3] += a
            a = acc[3]
            rows += bytes(round(c / a) if a else 0 for c in acc[:3]) + bytes((round(a / SS / SS),))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + chunk(b"IEND", b""))


def mix(a, b, t):
    return tuple(p + (q - p) * t for p, q in zip(a, b))


def ball(x, y, cx, cy, r, colour):
    """A shaded ball with a dark rim, or None outside it."""
    d = math.hypot(x - cx, y - cy) / r
    if d > 1:
        return None
    if d > .88:
        return (60, 40, 80)
    light = math.hypot(x - cx + r * .35, y - cy + r * .4) / r
    if light < .18:
        return (255, 255, 255)
    return mix(mix(colour, (255, 255, 255), .35), mix(colour, (60, 40, 80), .25), min(1, light / 1.3))


def mirror(x, y, cx, cy, rx, ry, rim):
    """An oval mirror: gold rim, sky-blue glass with two streaks. None outside."""
    e = math.hypot((x - cx) / rx, (y - cy) / ry)
    if e > 1:
        return None
    if e > 1 - rim:
        return mix((255, 225, 130), (190, 130, 50), (y - cy + ry) / (2 * ry))
    glass = mix((225, 245, 255), (110, 160, 235), (y - cy + ry) / (2 * ry))
    s = (x - cx) + (y - cy)
    return mix(glass, (255, 255, 255), .55) if -.45 * rx < s < -.2 * rx or -.1 * rx < s < 0 else glass


def icon(x, y):
    for i, (cx, cy) in enumerate(((11, 36.5), (37, 36.5), (19.7, 40), (28.4, 40))):
        c = ball(x, y, cx, cy, 6.6, COLOURS[i])
        if c:
            return (*c, 255)
    c = mirror(x, y, 24, 20, 15, 17, .17)
    return (*(c or mix((95, 70, 170), (45, 35, 100), y / 48)), 255)


def banner(x, y):  # see-through background: the HOME Menu shows through
    for i, cx in enumerate((44, 212, 90, 166)):
        c = ball(x, y, cx, 88 if i < 2 else 100, 22, COLOURS[i])
        if c:
            return (*c, 255)
    c = mirror(x, y, 128, 56, 44, 50, .13)
    return (*c, 255) if c else (0, 0, 0, 0)


def sound(path):
    rate, seconds = 32000, 1.6
    notes = [(0.00, 587.33), (0.13, 739.99), (0.26, 880.00), (0.42, 1174.66)]  # rising D major chord
    n = int(rate * seconds)
    data = bytearray()
    for i in range(n):
        t, v = i / rate, 0.0
        for start, hz in notes:
            u = t - start
            if u > 0:
                env = min(1, u / .004) * math.exp(-u * 4.5)
                v += env * (math.sin(2 * math.pi * hz * u) + .3 * math.sin(4 * math.pi * hz * u))
        v *= min(1, (seconds - t) / .15) * .22
        data += struct.pack("<hh", *(round(max(-1, min(1, v)) * 32767),) * 2)
    with wave.open(str(path), "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(bytes(data))


OUT.mkdir(parents=True, exist_ok=True)
png(OUT / "icon.png", 48, 48, icon)
png(OUT / "banner.png", 256, 128, banner)
sound(OUT / "banner.wav")
