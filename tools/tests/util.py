"""Shared by the tests: paths inside the project, the C test program, a writer for hand-made logs."""
import atexit
import functools
import itertools
import os
import pathlib
import shutil
import struct
import subprocess
import sys
import unittest
import zlib

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import diag  # noqa: E402

TMP = ROOT / "tmp" / "diag" / ("py%d" % os.getpid())
PROGRAM = ROOT / "build" / "diag" / "test_diag"
TOY = ROOT / "port" / "diag" / "test" / "toy.js"
os.environ["TMPDIR"] = str(ROOT / "tmp" / "diag")
_count = itertools.count()
shutil.rmtree(TMP, ignore_errors=True)  # left by a killed run whose process number was the same
atexit.register(lambda: shutil.rmtree(TMP, ignore_errors=True))


def folder():
    p = TMP / str(next(_count))
    p.mkdir(parents=True)
    return p


@functools.lru_cache(None)      # once per process: a program that changes under a test proves nothing
def build():
    if os.environ.get("DIAG_TESTS_BUILT"):
        return
    subprocess.run(["make", "-s", "-C", str(ROOT / "port" / "diag"), "programs"], check=True, stdout=subprocess.DEVNULL)


# The made-up console plays at 60 frames a second. On a computer that others use too, such as GitHub's, it stutters, and
# its log rightly says so. run.py --shared leaves these tests out.
SHARED = "DIAG_TESTS_SHARED" in os.environ
real_time = unittest.skipIf(SHARED, "plays in real time")


def console(*args, status=0, program=PROGRAM):
    """Runs the C program and returns the folder it wrote."""
    if SHARED:
        raise unittest.SkipTest("plays in real time")
    build()
    d = folder()
    p = subprocess.run([str(program), args[0], str(d), *map(str, args[1:])], capture_output=True, text=True)
    assert p.returncode == status, (p.returncode, p.stderr)
    return d


def files(d):
    return sorted(pathlib.Path(d).glob("*.kdg"))


def varint(v):
    out = bytearray()
    while v > 127:
        out.append(v & 127 | 128)
        v >>= 7
    return bytes(out) + bytes([v])


def zigzag(v):
    return varint(v << 1 if v >= 0 else (-v << 1) - 1)


def chunk(typ, body, seq=0, thread=0, flags=0):
    head = diag.SYNC + struct.pack("<BBHII", typ, thread, flags, seq, len(body))
    return head + struct.pack("<I", zlib.crc32(body, zlib.crc32(head))) + body


FILE_HEADER = diag.FILE_MAGIC + struct.pack("<HHI", 1, 16, 7)


def frame_records(rows, t0=0):
    """rows: (frame, period, timers dict, counters dict). One frame each 16.7 ms."""
    b, last = bytearray(varint(t0)), 0
    for f, period, timers, counters in rows:
        b += bytes([diag.R_FRAME]) + zigzag(16743) + zigzag(f - last - 1) + varint(period)
        last = f
        b += varint(sum(1 << diag.TIMERS.index(k) for k in timers))
        b += b"".join(varint(timers[k]) for k in diag.TIMERS if k in timers)
        b += varint(sum(1 << diag.COUNTERS.index(k) for k in counters))
        b += b"".join(zigzag(counters[k]) for k in diag.COUNTERS if k in counters)
    return bytes(b)


def input_records(inputs, first=0):
    """inputs: (keys, cpu) per frame."""
    b = bytearray(varint(0))
    for i, (keys, cpu) in enumerate(inputs):
        b += bytes([diag.R_INPUT]) + zigzag(first + i - 1 if i == 0 else 0) + b"\x1f"
        b += b"".join(varint(k) for k in keys) + bytes([cpu])
    return bytes(b)


def note_record(a, b, text):
    return (varint(0) + bytes([diag.R_EVENT]) + zigzag(0) + bytes([diag.EVENTS.index("NOTE")]) + zigzag(a) + zigzag(b) + varint(1)
            + varint(len(text)) + text.encode())


def hash_record(frame, total, regions):
    return (varint(0) + bytes([diag.R_HASH]) + zigzag(0) + varint(frame) + struct.pack("<Q", total)
            + bytes([len(regions)]) + struct.pack("<%dI" % len(regions), *regions))
