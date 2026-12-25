#!/usr/bin/env python3
"""Keep the versions of releases rising.

usage: release.py check | add <file.cia> <build id>
meta/version.txt holds the version of the next release and is raised by hand.
meta/releases.txt lists every release made: version, build id, SHA-1 of the .cia.
Both fail unless the version is higher than all of those; add writes a new line.
"""
import hashlib, pathlib, sys

if sys.argv[1:] != ["check"] and not (len(sys.argv) == 4 and sys.argv[1] == "add"):
    sys.exit(__doc__)
meta = pathlib.Path(__file__).resolve().parent.parent / "meta"
text = (meta / "version.txt").read_text().strip()
if not text.isdecimal() or not 0 < int(text) < 65536:
    sys.exit("meta/version.txt must hold a number from 1 to 65535, not %r" % text)
version = int(text)
log = meta / "releases.txt"
last = max([int(line.split()[0]) for line in log.read_text().splitlines() if line.strip()], default=0)
if version <= last:
    sys.exit("Version %d is not higher than the last release, %d: no release. Raise meta/version.txt." % (version, last))
if sys.argv[1] == "add":
    sha1 = hashlib.sha1(pathlib.Path(sys.argv[2]).read_bytes()).hexdigest()
    with log.open("a") as f:
        f.write("%d %s %s\n" % (version, sys.argv[3], sha1))
    print("release: version %d, build %s, SHA-1 %s" % (version, sys.argv[3], sha1))
