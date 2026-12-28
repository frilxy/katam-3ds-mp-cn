#!/usr/bin/env python3
"""Write the title version into a .cia.

usage: set_version.py <file.cia> <version, like 0.12.0>
makerom loses the middle part of a version: 0.12.0 (192) becomes 0 with -ver and with -minor, and a console would then
take the file for an older one. The number stands in the ticket and in the title metadata. Both are under a signature
of a test key, which no retail console accepts anyway: custom firmware does not look at it.
"""
import pathlib, struct, sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / "tools"))
import app_version  # noqa: E402


def places(data):
    """Where the version is: in the ticket and in the metadata. Each part starts at a multiple of 64."""
    header, _, _, certs, ticket = struct.unpack_from("<IHHII", data)
    up = lambda n: (n + 63) & ~63
    at = up(header) + up(certs)
    tmd = at + up(ticket)
    for part in at, tmd:
        if data[part:part + 4] != b"\0\1\0\4":  # RSA-2048 with SHA-256: 0x140 bytes before the content
            raise ValueError("not the kind of .cia that makerom makes")
    return at + 0x140 + 0xA6, tmd + 0x140 + 0x9C


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    try:
        number = app_version.number(sys.argv[2])
        with open(sys.argv[1], "r+b") as f:
            for at in places(f.read()):
                f.seek(at)
                f.write(struct.pack(">H", number))
    except ValueError as e:
        sys.exit("set_version.py: %s" % e)
