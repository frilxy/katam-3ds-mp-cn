#!/usr/bin/env python3
"""The version of the app: 0.12.0 for people, one number for the console.

usage: app_version.py 0.12.0   prints the number

major * 1024 + minor * 16 + patch is the version in the .cia (16 bits) and in the logs. Minor goes up to 63, patch to 15.
Releases 2 to 11 had plain numbers, which are the version in their .cia. For the order, 11 counts as 0.11.0.
0 is a test build.
"""
import re
import sys

LAST_PLAIN = 11


def number(text):
    """The number of "0.12.0", or of a plain "11" or "0". ValueError with a reason if there is no such version."""
    if re.fullmatch(r"\d{1,2}", text) and int(text) <= LAST_PLAIN:
        return int(text)
    if not re.fullmatch(r"(0|[1-9]\d{0,3})(\.(0|[1-9]\d{0,3})){2}", text):
        raise ValueError("%r is not a version like 0.12.0" % text)
    major, minor, patch = map(int, text.split("."))
    if major > 63 or minor > 63 or patch > 15:
        raise ValueError("%s is out of range: major and minor go up to 63, patch up to 15" % text)
    n = major << 10 | minor << 4 | patch
    if n <= LAST_PLAIN:
        raise ValueError("%s has the number of an old release" % text)
    return n


def text(n):
    """What people read for a number out of a .cia or a log."""
    return str(n) if n <= LAST_PLAIN else "%d.%d.%d" % (n >> 10, n >> 4 & 63, n & 15)


def order(n):
    return n << 4 if n <= LAST_PLAIN else n


def newer(a, b):
    """Whether a console takes a over b, and people see it as the higher one."""
    return a > b and order(a) > order(b)


if __name__ == "__main__":
    try:
        print(number(*sys.argv[1:]))
    except TypeError:
        sys.exit(__doc__)
    except ValueError as e:
        sys.exit("app_version.py: %s" % e)
