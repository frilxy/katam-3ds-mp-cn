#!/usr/bin/env python3
"""Check a finished banner before it goes near a console.

usage: check.py BANNER.bnr SOUND.wav [MODEL.cgfx]    what the banner was made of; exits with 1 on a fault

Without MODEL the banner must be bannertool's flat one.
"""
import pathlib
import struct
import sys
import wave

import bannerfile
import view
from bannerfile import Broken, need

# Free pixels at every angle. A logo with 16 at the sides was seen cut off on a console, one with
# 58 was not. The top line belongs to the clock and the battery.
SIDES, ABOVE, BELOW = 50, 24, 20
NOISE = 0.02  # of full scale: a jump this small at either end of the sound is no click


def surface(model):
    """Closed, facing outwards: every edge of a triangle is another one's, the other way round."""
    edges = {}
    for n in range(0, len(model.corners), 3):
        three = model.corners[n:n + 3]
        a, b, c = (model.positions[k] for k in three)
        face = [(b[(k + 1) % 3] - a[(k + 1) % 3]) * (c[(k + 2) % 3] - a[(k + 2) % 3])
                - (b[(k + 2) % 3] - a[(k + 2) % 3]) * (c[(k + 1) % 3] - a[(k + 1) % 3]) for k in range(3)]
        need(any(face), "a triangle without area")
        for k in three:
            need(sum(p * q for p, q in zip(face, model.normals[k])) > 0, "a triangle faces the wrong way")
        for p, q in ((a, b), (b, c), (c, a)):
            edges[p, q] = edges.get((p, q), 0) + 1
    need(all(edges.get((q, p), 0) == n for (p, q), n in edges.items()), "the model has a gap")


def framed(model):
    sides, above, below, nearest = view.framing(model)
    need(nearest > view.NEAR + 1, f"the model comes too near the camera ({nearest:.1f})")
    need(sides >= SIDES and above >= ABOVE and below >= BELOW,
         f"the model gets too near the screen's edges: {sides:.0f} at the sides, {above:.0f} above, {below:.0f} below")


def quiet_ends(sound):
    for samples in sound.channels:
        need(max(map(abs, samples)) < 32767, "the sound is clipped")
        need(max(abs(samples[0]), abs(samples[-1])) <= NOISE * 32768, "the sound starts or ends with a click")


def check(banner, sound, model=None):
    """Raise Broken if anything is wrong. banner and model are bytes, sound is an open wave file."""
    cgfx, heard = bannerfile.read_banner(banner)
    found = bannerfile.read_cgfx(cgfx)
    if model is None:
        need(not found.turns and len(found.corners) == 6, "the flat banner expected")
    else:
        need(cgfx == model, "the model in the banner is not the one that went in")
        need(found.turns and found.normals, "a solid model expected")
        surface(found)
        framed(found)
    need((sound.getnchannels(), sound.getsampwidth(), sound.getframerate(), sound.getnframes())
         == (2, 2, heard.rate, heard.frames), "the sound in the banner has another format or length")
    both = [v for pair in zip(*heard.channels) for v in pair]
    need(b"".join(v.to_bytes(2, "little", signed=True) for v in both) == sound.readframes(heard.frames),
         "the sound in the banner is not the one that went in")
    quiet_ends(heard)
    return found, heard, cgfx


def main():
    banner, sound, *model = sys.argv[1:]
    data = pathlib.Path(banner).read_bytes()
    try:
        with wave.open(sound) as wav:
            found, heard, cgfx = check(data, wav, *(pathlib.Path(m).read_bytes() for m in model))
    except (Broken, wave.Error, struct.error) as fault:
        sys.exit(f"{banner}: {fault}")
    texture = next(start for start, _, what in found.blobs if what == "texture")
    print(f"{banner}: good. {len(data)} bytes; model {len(cgfx)} of {bannerfile.CGFX_LIMIT}, {len(found.positions)} vertices, "
          f"texture {found.texture.width}x{found.texture.height} at {texture:#x}; "
          f"sound {heard.frames / heard.rate:.2f} s, {heard.rate} Hz, {len(heard.channels)} channels")
    if found.turns:
        print("free pixels over a whole turn: %.0f at the sides, %.0f above, %.0f below" % view.framing(found)[:3])


if __name__ == "__main__":
    main()
