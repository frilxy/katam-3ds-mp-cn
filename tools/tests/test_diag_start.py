"""Starting with a full folder and a slow card: nothing waits, nothing is lost, no old name is used."""
import os
import pathlib
import re
import subprocess
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import util  # noqa: E402
from util import diag  # noqa: E402


# On a busy computer a thread can lose the processor for longer; waiting for the card would take seconds.
LIMIT_US = 20000 if os.getloadavg()[0] < (os.cpu_count() or 1) else 500000


def fill(d, count, bad=0, reported=0):
    """count old logs, the newest `bad` of them left open, the oldest `reported` of them reported."""
    for i in range(1, count + 1):
        stem = "%05d-%s-%08x" % (i * 3, ("app", "game")[i % 2], i * 2654435761 & 0xFFFFFFFF)
        (d / (stem + ".kdg")).write_bytes(util.FILE_HEADER + b"old %d" % i)
        if i > count - bad:
            (d / (stem + ".run")).touch()
        elif i <= reported:
            (d / (stem + ".rep")).touch()


@util.real_time
class Start(unittest.TestCase):
    def start(self, count, how="play", frames=600, ms=0, status=0, **kw):
        util.build()
        d = util.folder()
        fill(d, count, **kw)
        old = {p.name: p.read_bytes() for p in d.glob("*.kdg")}
        p = subprocess.run([str(util.PROGRAM), "startup", str(d), how, str(frames)], capture_output=True, text=True,
                           timeout=120, env={**os.environ, "DIAG_TEST_DISK_MS": str(ms)})
        self.assertEqual(p.returncode, status, p.stderr)
        new = [diag.load(f) for f in util.files(d) if f.name not in old]
        for f in util.files(d):         # what is left of the old ones is as it was
            if f.name in old:
                self.assertEqual(f.read_bytes(), old[f.name])
        top = max([int(n[:5]) for n in old], default=0)
        for log in new:
            self.assertGreater(int(log.path.name[:5]), top)
            self.assertEqual(log.problems, [])
        self.assertEqual(len({log.path.name[:5] for log in new}), len(new))
        return d, new, dict(re.findall(r"(\w+) (\d+)", p.stdout))

    def check_play(self, new, frames):
        app = next(x for x in new if any(e.text == "before any session" for e in x.events))
        self.assertEqual(app.header["kind"], "app")
        first = next(x for x in new if x.header.get("seed") == "101")
        self.assertEqual([e.a for e in first.events], [101])
        self.assertEqual(first.end["reason"], "quickly left")
        second = next(x for x in new if x.header.get("seed") == "102")
        self.assertEqual([e.a for e in second.events], [102] * (frames // 50))
        self.assertEqual([i.frame for i in second.inputs], list(range(frames)))
        self.assertEqual(second.reports[0]["reason"], "very early")
        self.assertEqual(sum(x.minor + x.essential for x in second.drops), 0)
        for log in (first, second):
            self.assertIsNotNone(log.find_blob(diag.BLOB_SAVE))

    def test_any_number_of_files(self):
        for count in (0, 80, 1000):
            d, new, said = self.start(count, bad=1 if count else 0)
            self.check_play(new, 600)
            self.assertEqual((said["ready"], said["failed"]), ("1", "1" if count else "0"))
            self.assertLess(int(said["init_us"]), LIMIT_US, count)

    def test_slow_card(self):
        for count, ms in ((80, 30), (1000, 20)):
            d, new, said = self.start(count, ms=ms, frames=1500, bad=3)
            self.check_play(new, 1500)
            self.assertLess(int(said["init_us"]), LIMIT_US)
            self.assertLess(int(said["longest_us"]), LIMIT_US)

    def test_crash_while_the_folder_is_read(self):
        for count, ms in ((0, 0), (80, 30), (1000, 20)):
            d, new, said = self.start(count, "crash", ms=ms, status=99)
            self.assertEqual(len(new), 1)
            self.assertEqual([c.kind for c in new[0].crashes], [1])
            self.assertEqual([e.text for e in new[0].events], ["before any session"])
            self.assertTrue(new[0].path.with_suffix(".rep").exists())

    def test_unusable_folder(self):
        util.build()
        d = util.folder() / "file"
        d.write_bytes(b"")
        p = subprocess.run([str(util.PROGRAM), "startup", str(d), "play", "100"], capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("ready -1", p.stdout)

    def test_old_files_go_little_by_little(self):
        """One per 2 s in a game, none online; in the menus until 30 are left, the oldest first."""
        d, new, _ = self.start(100, frames=600, reported=5)
        self.assertGreater(len(util.files(d)), 85)
        util.build()
        p = subprocess.run([str(util.PROGRAM), "menu", str(d), "26000"], capture_output=True, text=True, timeout=120)
        self.assertEqual(p.returncode, 0, p.stderr)
        left = [f.name for f in util.files(d)]
        self.assertLessEqual(len(left), 31)
        numbers = [int(n[:5]) for n in left]
        self.assertEqual(numbers[-28:], sorted(numbers)[-28:])
        self.assertGreater(min(numbers), 150)
        self.assertGreaterEqual(sum("-game-" in n for n in left), 3)

    def test_online_game_deletes_nothing(self):
        d = util.folder()
        fill(d, 100)
        util.build()
        p = subprocess.run([str(util.PROGRAM), "menu", str(d), "4000", "online"], capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertGreaterEqual(len(util.files(d)), 98)

    def test_markers_without_a_log_go(self):
        d = util.folder()
        (d / "00004-game-0000abcd.rep").touch()
        (d / "00005-app-0000abcd.run").touch()
        util.build()
        subprocess.run([str(util.PROGRAM), "menu", str(d), "1500"], check=True)
        self.assertEqual([p.name for p in d.iterdir() if "abcd" in p.name], [])


if __name__ == "__main__":
    unittest.main()
