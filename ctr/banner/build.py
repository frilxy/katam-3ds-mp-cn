#!/usr/bin/env python3
"""Build the HOME Menu banner and the icons, and check them.

usage: build.py OUT_DIR --logo L --song S --icon I --art make_art.py --bannertool B [--ffmpeg F] [--flat]

Writes banner.bnr, icon48.png and icon24.png. What they are made of is left in OUT_DIR/parts. The
logo, the song and the icon (48x48) are not in the repository; without the first two the art of
make_art.py takes their place, without the icon one is made from the logo.
"""
import argparse
import os
import pathlib
import shutil
import subprocess
import sys

import extrude
import images
import jingle
import picture

HERE = pathlib.Path(__file__).resolve()


def make_parts(args, out):
    out.mkdir()
    subprocess.run([sys.executable, args.art, out], check=True)  # icon.png, banner.png, banner.wav
    if args.logo:
        raw = picture.read(args.logo, args.ffmpeg)
        logo = picture.enlarged(picture.without_specks(raw))
        if not args.flat:
            (out / "model.cgfx").write_bytes(extrude.make(logo))
        picture.png(out / "banner.png", images.flat(logo))
        for size in (48, 24):
            picture.png(out / f"icon{size}.png", images.icon(raw, size))
    else:
        (out / "icon.png").rename(out / "icon48.png")
        drawn = picture.read_plain(out / "icon48.png")
        picture.png(out / "icon24.png", picture.fitted(drawn, 24, 24, (0, 0, 24, 24)))
    if args.icon:
        drawn = picture.read(args.icon, args.ffmpeg)
        if len(drawn) != 48 or len(drawn[0]) != 48 or any(p[3] != 255 for row in drawn for p in row):
            raise SystemExit(f"{args.icon}: 48x48 pixels without transparency expected")
        picture.png(out / "icon48.png", drawn)
        picture.png(out / "icon24.png", picture.fitted(drawn, 24, 24, (0, 0, 24, 24)))
    if args.song:
        jingle.make(args.song, out / "banner.wav", args.ffmpeg)


def pack(args, parts, target):
    model = parts / "model.cgfx"
    face = ["-ci", model] if model.exists() else ["-i", parts / "banner.png"]
    done = subprocess.run([args.bannertool, "makebanner", *face, "-a", parts / "banner.wav", "-o", target],
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if done.returncode or not target.exists():
        sys.exit(f"bannertool failed:\n{done.stdout}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("out", type=pathlib.Path)
    for name in ("--logo", "--song", "--icon", "--art", "--bannertool"):
        parser.add_argument(name, required=True)
    parser.add_argument("--ffmpeg", default="ffmpeg")
    parser.add_argument("--flat", action="store_true", help="a picture instead of a model")
    parser.add_argument("--parts", action="store_true", help="only make the parts, into OUT_DIR")
    args = parser.parse_args()

    def say(what):
        if not args.parts:
            print("banner:", what, flush=True)

    args.ffmpeg = shutil.which(args.ffmpeg)
    if not args.ffmpeg:
        say("no ffmpeg to read the logo, the song and the icon with")
    for name, instead in (("logo", "the generated picture, flat"), ("song", "the generated sound"),
                          ("icon", "one made from the logo or the generated one")):
        path = getattr(args, name)
        if not args.ffmpeg or not os.path.exists(path):
            say(f"{path} cannot be used; {instead} takes its place")
            setattr(args, name, None)
    if args.parts:
        return make_parts(args, args.out)

    # Twice, by two processes: the same input has to give the same bytes.
    args.out.mkdir(parents=True, exist_ok=True)
    first, second = args.out / "parts", args.out / "again"
    banner, again = args.out / "new.bnr", args.out / "again.bnr"
    for parts, target in ((first, banner), (second, again)):
        shutil.rmtree(parts, ignore_errors=True)
        target.unlink(missing_ok=True)
        if subprocess.run([sys.executable, HERE, parts, *sys.argv[2:], "--parts"]).returncode:
            sys.exit("the parts of the banner cannot be made")
        pack(args, parts, target)
    model = first / "model.cgfx"
    for one, other in [(banner, again), *((p, second / p.name) for p in first.iterdir())]:
        if one.read_bytes() != other.read_bytes():
            sys.exit(f"{one}: building it again gives other bytes")
    shutil.rmtree(second)
    again.unlink()

    check = [sys.executable, HERE.with_name("check.py"), banner, first / "banner.wav"]
    if subprocess.run([*check, *([model] if model.exists() else [])]).returncode:
        sys.exit(1)
    for size in (48, 24):
        shutil.copyfile(first / f"icon{size}.png", args.out / f"icon{size}.png")
    banner.replace(args.out / "banner.bnr")


if __name__ == "__main__":
    main()
