#!/usr/bin/env python3
"""Fail if a .cia is not what it must be.

usage: check_cia.py <ciainfo.py> <file.cia> <banner.bnr> release|test <title> <about> <author> <version>
 - It must ask the console for what the game needs. A missing permission would
   otherwise only show as a crash on a console.
 - A release must keep its title ID for ever: the console sees another ID as
   another app. A test build must not have that ID.
 - The names in the HOME Menu must be the given ones, the settings those of a
   normal game, and the banner the finished one.
"""
import pathlib, re, struct, subprocess, sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / "tools"))
import app_version  # noqa: E402
import set_version  # noqa: E402

RELEASE_ID = "000400000fb5e300"
WANTED = [
    (r"^L2 cache +True$", "L2 cache"),
    (r"^804 MHz +True$", "804 MHz"),
    (r"^New 3DS memory +124 MB$", "124 MB of memory"),
    (r"^kernel flags .*core 2 True", "the third core"),
]
tool, cia, banner, kind, *names, version = sys.argv[1:]
info = subprocess.run([sys.executable, tool, cia], capture_output=True, text=True)
if info.returncode:
    sys.exit(info.stderr or "check_cia.py: ciainfo.py failed")
wrong = ["it lacks " + name for pattern, name in WANTED if not re.search(pattern, info.stdout, re.M)]
title = re.search(r"^title id +(\w+)$", info.stdout, re.M)[1]
if (title == RELEASE_ID) != (kind == "release"):
    wrong.append("title ID %s in a %s build" % (title, kind))

data = open(cia, "rb").read()
for at in set_version.places(data):
    found = struct.unpack_from(">H", data, at)[0]
    if found != app_version.number(version):
        wrong.append("version %d, not %d (%s)" % (found, app_version.number(version), version))
at = data.find(b"SMDH")
if at < 0:
    wrong.append("no icon and names")
for language in range(12) if at >= 0 else ():
    entry = data[at + 8 + language * 0x200:][:0x200]
    texts = [entry[a:b].decode("utf-16-le").split("\0")[0] for a, b in ((0, 0x80), (0x80, 0x180), (0x180, 0x200))]
    if texts != names:
        wrong.append("names in language %d are %r, not %r" % (language, texts, names))
        break
if at >= 0 and data[at + 0x2028:at + 0x202C] != b"\x05\x01\0\0":
    wrong.append("HOME Menu flags %s, not 0x105" % data[at + 0x2028:at + 0x202C].hex())
if open(banner, "rb").read() not in data:
    wrong.append("another banner")
if wrong:
    sys.exit("%s\n%s: %s." % (info.stdout, cia, "; ".join(wrong)))
print("%s: %s, title ID %s, version %s, permissions, names, flags and banner ok" % (cia, kind, title, version))
