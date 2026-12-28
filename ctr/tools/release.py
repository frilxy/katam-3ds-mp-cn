#!/usr/bin/env python3
"""Keep the versions of releases rising.

usage: release.py check | add <file.cia> <build id>
meta/version.txt holds the version of the next release, like 0.12.0, and is raised by hand.
meta/releases.txt lists every release made: version, build id, SHA-1 of the .cia.
Both fail unless the version is higher than all of those; add writes a new line.
"""
import hashlib, pathlib, sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / "tools"))
import app_version  # noqa: E402

if sys.argv[1:] != ["check"] and not (len(sys.argv) == 4 and sys.argv[1] == "add"):
    sys.exit(__doc__)
meta = pathlib.Path(__file__).resolve().parent.parent / "meta"
text = (meta / "version.txt").read_text().strip()
try:
    version = app_version.number(text)
except ValueError as e:
    sys.exit("meta/version.txt: %s" % e)
log = meta / "releases.txt"
done = [app_version.number(line.split()[0]) for line in log.read_text().splitlines() if line.strip()]
last = max(done, key=app_version.order, default=0)
if not app_version.newer(version, last):
    sys.exit("Version %s is not higher than the last release, %s: no release. Raise meta/version.txt." % (text, app_version.text(last)))
if sys.argv[1] == "add":
    sha1 = hashlib.sha1(pathlib.Path(sys.argv[2]).read_bytes()).hexdigest()
    with log.open("a") as f:
        f.write("%s %s %s\n" % (text, sys.argv[3], sha1))
    print("release: version %s, build %s, SHA-1 %s" % (text, sys.argv[3], sha1))
