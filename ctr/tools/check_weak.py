#!/usr/bin/env python3
"""Refuse a program in which something is missing that the app declares only weakly.

usage: check_weak.py <program.elf> [<the game library>]
Such a function may be absent: the app then does without it and nothing fails, so an old game
library would go unnoticed. This looks for every weak declaration in source/ in the linked program;
what only the library has is not used by this build, and all right.
"""
import os, pathlib, re, subprocess, sys

if len(sys.argv) not in (2, 3):
    sys.exit(__doc__)
source = pathlib.Path(__file__).resolve().parent.parent / "source"
wanted, bad = {}, []
for path in sorted(source.rglob("*.[ch]")):
    text = re.sub(r"//[^\n]*|/\*.*?\*/", " ", path.read_text(), flags=re.S)
    names = re.findall(r"^[ \t]*#[ \t]*pragma[ \t]+weak[ \t]+(\w+)", text, re.M)
    text = re.sub(r"^[ \t]*#[^\n]*", " ", text, flags=re.M)
    for part in re.split(r"[;{}]", text):
        if not re.search(r"\b(__weak__|weak)\b", part):
            continue
        found = re.match(r"\s*(?:extern\b)?[\w\s*]*?\b(\w+)\s*(?:\(|\[|__attribute__)", part)
        if found:
            names.append(found[1])
        else:
            bad.append("%s: cannot read this weak declaration: %s" % (path.name, " ".join(part.split())))
    for name in names:
        wanted.setdefault(name, path.name)
nm = os.path.join(os.environ.get("DEVKITARM", "/opt/devkitpro/devkitARM"), "bin", "arm-none-eabi-nm")
there = set()
for line in subprocess.run([nm, *sys.argv[1:]], check=True, capture_output=True, text=True).stdout.splitlines():
    found = line.split()[-2:]
    if len(found) == 2 and len(found[0]) == 1 and found[0] not in "wvU":
        there.add(found[1])
bad += ["missing: %s (declared in %s)" % (n, f) for n, f in sorted(wanted.items()) if n not in there]
if bad or not wanted:
    sys.exit("\n".join(bad) or "no weak declarations found in source/")
print("weak declarations: all %d are there" % len(wanted))
