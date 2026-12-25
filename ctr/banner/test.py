#!/usr/bin/env python3
"""Break a good banner in many ways and see that check.py refuses every one, for the right reason.

usage: test.py BANNERTOOL SCRATCH_DIR
"""
import io
import math
import pathlib
import shutil
import struct
import subprocess
import sys
import wave

import bannerfile
import cgfx
import check
import extrude
from bannerfile import Broken, read_banner, read_cgfx


def logo(width=120, height=60):
    """Made up: a rounded plate with a hole in it, in two colours."""
    def pixel(x, y):
        plate = math.hypot(max(abs(x - width / 2) - 40, 0), max(abs(y - height / 2) - 10, 0)) < 18
        hole = math.hypot(x - 80, y - height / 2) < 9
        return ((200, 40, 40) if x < 60 else (40, 60, 200)) + (255 if plate and not hole else 0,)
    return [[pixel(x + .5, y + .5) for x in range(width)] for y in range(height)]


def tone(seconds=1.0, rate=32000, channels=2, shape=lambda t, end: min(1, t * 50, (end - t) * 50)):
    frames = round(seconds * rate / 800) * 800
    out = io.BytesIO()
    with wave.open(out, "wb") as wav:
        wav.setnchannels(channels)
        wav.setsampwidth(2)
        wav.setframerate(rate)
        for n in range(frames):
            v = 12000 * shape(n / rate, (frames - 1) / rate) * math.sin(2 * math.pi * 440 * n / rate + 1)
            wav.writeframesraw(struct.pack("<h", round(v)) * channels)
    return out.getvalue()


def main():
    tool, scratch = sys.argv[1], pathlib.Path(sys.argv[2])
    shutil.rmtree(scratch, ignore_errors=True)
    scratch.mkdir(parents=True)

    def packed(model, sound):
        for name, data in (("m.cgfx", model), ("s.wav", sound)):
            (scratch / name).write_bytes(data)
        subprocess.run([tool, "makebanner", "-ci", scratch / "m.cgfx", "-a", scratch / "s.wav", "-o", scratch / "b.bnr"],
                       check=True, stdout=subprocess.DEVNULL)
        return (scratch / "b.bnr").read_bytes()

    *mesh, texels = extrude.build(logo())
    pixels = cgfx.texture(*extrude.TEXTURE, texels)

    def written(name="logo", mesh=mesh, lift=1.0, pixels=pixels, kind=cgfx.RGBA4):
        return cgfx.write(name, *extrude.TEXTURE, pixels, lift, *mesh, kind)

    good, sound = written(), tone()
    banner = packed(good, sound)
    refused = 0

    def refuse(what, reason, model=good, sound=sound, banner=None, went_in=None):
        nonlocal refused
        try:
            check.check(banner or packed(model, sound), wave.open(io.BytesIO(sound)), went_in or model)
        except Broken as fault:
            if reason not in str(fault):
                sys.exit(f"{what}: refused, but because of: {fault}")
            refused += 1
            print(f"  {what}: {fault}")
        else:
            sys.exit(f"{what}: accepted")

    check.check(banner, wave.open(io.BytesIO(sound)), good)
    found = read_cgfx(good)
    print(f"a good banner with a hole in its shape: accepted ({len(found.positions)} vertices)")

    def patched(data, at, value, form="<I"):
        out = bytearray(data)
        struct.pack_into(form, out, at, value)
        return bytes(out)

    # Everything 16 bytes aligned, as pycgfx has it, and names moving the texture along: a
    # console's HOME Menu froze on such a file with the texture at a remainder of 48.
    cgfx.ALIGN = 16
    for remainder in (32, 48, 96, 112):
        for n in range(1, 200):
            loose = written("x" * n)
            texture = next(start for start, _, what in read_loose(loose) if what == "texture")
            if texture % 128 == remainder:
                break
        else:
            sys.exit(f"no file with a remainder of {remainder}")
        refuse(f"texture {remainder} bytes past a multiple of 128", "past a multiple of 128", loose)
    cgfx.ALIGN = 128

    at = {what: start for start, _, what in found.blobs}
    positions, normals, uvs, corners = mesh
    refuse("RGBA8 texture", "format 0", written(pixels=pixels * 2, kind=0))
    refuse("texture shorter than its size", "bytes and size differ", written(pixels=pixels[:-256]))
    refuse("a corner past the last vertex", "past the last vertex", patched(good, at["corners"], len(positions), "<H"))
    refuse("a vertex that is no number", "not a number", patched(good, at["vertex data 0"], math.nan, "<f"))
    refuse("a triangle turned over", "wrong way", written(mesh=(positions, normals, uvs, corners[1::-1] + corners[2:])))
    refuse("a triangle missing", "gap", written(mesh=(positions, normals, uvs, corners[3:])))
    wide = [(x * 34 / extrude.WIDTH, y, z) for x, y, z in positions]
    refuse("34 wide, seen cut off on a console", "too near the screen's edges", written(mesh=(wide, normals, uvs, corners)))
    refuse("too high up", "too near the screen's edges", written(lift=6.0))
    near = [(x * 40 / extrude.WIDTH, y, z) for x, y, z in positions]
    refuse("through the camera's near plane", "near the camera", written(mesh=(near, normals, uvs, corners)))
    refuse("wrong file size", "file's size", patched(good, 0x0C, len(good) + 16))
    refuse("wrong IMAG size", "IMAG block's size", patched(good, good.find(b"IMAG") + 4, 16))
    refuse("model with another name", "COMMON", good.replace(b"COMMON\0", b"COMMEN\0", 1))
    refuse("broken search tree", "finds another entry", patched(good, good.find(b"DICT", 0x1A0) + 28, 0))
    refuse("a pointer out of the file", "leaves the file", patched(good, 0x20, 0x7FFFFFF0))
    refuse("a pointer to nothing", "null pointer", patched(good, 0x28, 0))
    refuse("cut off", "file's size", good[:-128])
    refuse("too large", "is the most", good + bytes(cgfx.LIMIT))
    refuse("another model than went in", "not the one that went in", went_in=written(lift=1.5))

    refuse("one channel", "1 channels", sound=tone(channels=1))
    refuse("too long", "3 is the most", sound=tone(3.5))
    refuse("22050 Hz", "22050 Hz", sound=tone(rate=22050))
    refuse("a click at the end", "click", sound=tone(shape=lambda t, end: min(1, t * 50)))
    refuse("a click at the start", "click", sound=tone(shape=lambda t, end: min(1, (end - t) * 50)))
    refuse("clipped", "clipped", sound=tone(shape=lambda t, end: 32767 / 12000 * min(1, t * 50, (end - t) * 50)))
    refuse("another sound than went in", "not the one that went in", banner=patched(banner, len(banner) - 40000, 99, "<h"))
    refuse("sound cut off", "sound: header", banner=banner[:-64])
    refuse("no banner", "no banner", banner=b"XXXX" + banner[4:])
    refuse("the packed model damaged", "", banner=patched(banner, 0x8C, 0xFFFFFFFF))
    refuse("sound inside the model", "", banner=patched(banner, 0x84, 0x100))

    # The reader has to answer whatever is in the file. Most of what it lets pass here are colours and
    # numbers without a meaning to it; check.py still sees that the model is not the one that went in.
    end = good.find(b"IMAG") + 8
    noticed = 0
    for n in range(end):
        try:
            read_cgfx(patched(good, n, good[n] ^ 0xFF, "<B"))
        except Broken:
            noticed += 1
    print(f"each of the {end} bytes before the pixels turned over: {noticed} noticed")
    shutil.rmtree(scratch)
    print(f"{refused} broken banners refused")


def read_loose(data):
    """The blobs of a model whose alignment is wrong."""
    keep, bannerfile.TEXTURE_ALIGN = bannerfile.TEXTURE_ALIGN, 16
    try:
        return read_cgfx(data).blobs
    finally:
        bannerfile.TEXTURE_ALIGN = keep


if __name__ == "__main__":
    main()
