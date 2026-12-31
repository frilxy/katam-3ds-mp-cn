#!/usr/bin/env python3
"""Runs the diagnostics tests several at a time: run.py [-j N] [-n TIMES] [--shared] [TEXT]

TEXT picks the tests whose name contains it; -n repeats them. Each test is a process of its own, apart
from classes with a shared set-up. --shared is for a computer that others use too:
it leaves out the tests that play in real time. If a source file changes during the run, the result does not count.
"""
import argparse
import concurrent.futures as futures
import os
import pathlib
import shutil
import subprocess
import sys
import time
import unittest

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[1]
OUT = ROOT / "build" / "diag"
TMP = ROOT / "tmp" / "diag" / ("run%d" % os.getpid())
C_TESTS = ["test_asan unit", "test_tsan threads", "test_tsan session 1500", "test_asan overflow", "test_asan rotate",
           "test_asan stopping", "test_tsan stopping"]
C_TESTS += ["test_card " + x for x in ("small", "reserve", "squeezed", "filled", "blind", "wrong", "faulty", "order", "asleep")]

REAL_TIME = ("test_asan stopping", "test_tsan stopping")      # those in Python: util.real_time


def python_tests():
    def walk(x):
        for t in x:
            if isinstance(t, unittest.TestSuite):
                yield from walk(t)
            else:
                yield t
    for t in walk(unittest.defaultTestLoader.discover(str(HERE), "test_*.py")):
        shared = "setUpClass" in type(t).__dict__
        yield t.id().rsplit(".", 1)[0] if shared else t.id()


def sources():
    found = [ROOT / "net/rollback.c", ROOT / "net/rollback.h", ROOT / "tools/diag.py", ROOT / "tools/app_version.py", ROOT / "tools/devlink.py"]
    found += [p for d in (ROOT / "port/diag", HERE) for p in d.rglob("*") if p.suffix in (".c", ".h", ".js", ".py")]
    found += [*OUT.glob("test_?san"), OUT / "test_card"]
    return {str(p): p.stat().st_mtime_ns for p in found}


def run(job):
    number, name = job
    if name.startswith("test_") and " " in name:
        program, what, *args = name.split()
        cmd = [str(OUT / program), what, str(TMP / str(number)), *args]
    else:
        cmd = [sys.executable, "-W", "ignore::ResourceWarning", "-m", "unittest", name]
    begun = time.monotonic()
    p = subprocess.run(cmd, cwd=HERE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    skipped = p.returncode == 0 and "skipped=" in p.stdout or p.returncode == 5
    return name, p.returncode and not skipped, skipped, time.monotonic() - begun, p.stdout


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-j", type=int, default=6)
    ap.add_argument("-n", type=int, default=1)
    ap.add_argument("--shared", action="store_true")
    ap.add_argument("text", nargs="?", default="")
    a = ap.parse_args()
    subprocess.run(["make", "-s", "-C", str(ROOT / "port/diag"), "programs"], check=True)
    os.environ.update(DIAG_TESTS_BUILT="1", PYTHONDONTWRITEBYTECODE="1", TMPDIR=str(TMP), ASAN_OPTIONS="abort_on_error=0",
                      UBSAN_OPTIONS="abort_on_error=0", TSAN_OPTIONS="abort_on_error=0:halt_on_error=1")
    TMP.mkdir(parents=True)
    try:
        names = [n for n in dict.fromkeys(C_TESTS + list(python_tests())) if a.text in n]
        if a.shared:
            os.environ["DIAG_TESTS_SHARED"] = "1"
            names = [n for n in names if n not in REAL_TIME]
        slow = ("little_by_little", "rotate", "test_card", "WithProgram", "Start")       # these first, so that nothing waits for them
        names.sort(key=lambda n: next((i for i, x in enumerate(slow) if x in n), len(slow)))
        before, begun, bad, skip = sources(), time.monotonic(), 0, 0
        with futures.ThreadPoolExecutor(a.j) as pool:
            for name, failed, skipped, seconds, text in pool.map(run, enumerate(names * a.n)):
                bad, skip = bad + bool(failed), skip + skipped
                if failed or skipped or a.n == 1:
                    print("%-7s %5.1f s  %s" % ("FAILED" if failed else "skipped" if skipped else "ok", seconds, name), flush=True)
                if failed:
                    print(text)
        print("%d of %d passed, %d skipped, %.0f s" % (len(names) * a.n - bad - skip, len(names) * a.n, skip, time.monotonic() - begun))
        if sources() != before:
            print("Sources or programs changed during the run: this result does not count. Run it again.")
            return 2
        return 1 if bad or not names else 0
    finally:
        shutil.rmtree(TMP, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
