#!/usr/bin/env python3
"""Print the title version of a release build, one higher for every new build.

usage: next_version.py <version.txt> <build_id.h>
version.txt holds the last version and the build it belongs to. The same build
gets the same version again, so building twice changes nothing.
"""
import pathlib, re, sys

state = pathlib.Path(sys.argv[1])
build = re.search(r'BUILD_ID_TEXT "(\w+)"', pathlib.Path(sys.argv[2]).read_text())[1]
version, last = (state.read_text().split() + [""])[:2]
if last != build:
    version = str(int(version) + 1)
    if int(version) > 65535:
        sys.exit("next_version.py: no higher version is possible")
    state.write_text("%s %s\n" % (version, build))
print(version)
