import collections
import os
import pathlib
import sys
import re
import subprocess
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import util  # noqa: E402
from util import diag  # noqa: E402


class Replay(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.good = diag.load(util.files(util.console("session", 3000))[-1])
        cls.bad = diag.load(util.files(util.console("session", 3000, 1234))[-1])

    def test_reproduces_a_session(self):
        for rollbacks in (False, True):
            r = diag.replay(self.good, util.TOY, rollbacks)
            self.assertIsNone(r.mismatch)
            self.assertGreaterEqual(r.checked, 49)
        self.assertGreater(sum(s.kind == "rollback" for s in self.good.steps), 100)
        self.assertGreater(sum(s.kind == "stall" for s in self.good.steps), 0)

    def test_rollbacks_on_one_waiting_frame_stay_separate(self):
        """The session must hold such a case, and the replay must do each of them."""
        seen = collections.Counter(s.local for s in self.good.steps if s.kind == "rollback")
        twice = [f for f, n in seen.items() if n > 1]
        self.assertTrue(twice)
        ops, _, _ = diag.plan(self.good, rollbacks=True)
        self.assertEqual(sum(o[0] == "load" for o in ops), sum(seen.values()))
        kinds = [type(x).__name__ if isinstance(x, diag.Remote) else x.kind
                 for x in self.good.trace if x.local == twice[0]]
        a = kinds.index("rollback")
        between = kinds[a + 1:kinds.index("rollback", a + 1)]
        self.assertTrue({"stall", "hold"} & set(between))
        self.assertIn("Remote", between)

    def test_mismatch_at_the_right_frame(self):
        for rollbacks in (False, True):
            r = diag.replay(self.bad, util.TOY, rollbacks)
            self.assertEqual((r.mismatch, r.last_good, r.regions), (1260, 1200, ["enemies"]))

    def test_wrong_start_is_said(self):
        log = diag.load(self.good.path)
        log.header["seed"] = "43"
        r = diag.replay(log, util.TOY)
        self.assertEqual((r.mismatch, r.last_good), (0, None))
        text = []
        diag.print_replay(r, log, text.append)
        self.assertIn("very first check", "\n".join(text))

    def test_stops_at_the_reported_frame_with_picture_and_state(self):
        out = util.folder()
        r = diag.replay(self.good, util.TOY, until=1000, outdir=out)
        self.assertEqual((r.frame, r.why), (1000, "requested frame"))
        self.assertEqual((out / "state.bin").stat().st_size, 72)
        self.assertEqual(int.from_bytes((out / "state.bin").read_bytes()[-4:], "little"), 1000)
        self.assertEqual((out / "picture.ppm").read_bytes(), b"P6\n2 1\n255\n\xff\0\0\0\0\xff")

    def test_ends_with_the_state_that_the_report_holds(self):
        """It is copied some frames after the report's own frame. Replayed as it happened, it is the same byte for byte."""
        r, state = self.good.reports[-1], self.good.find_blob(diag.BLOB_STATE)
        end = diag.reported_end(self.good)
        self.assertGreater(end, int(r["frame"]))
        self.assertEqual(end, max(int(r["frame"]) + 1, state.frame))
        out = util.folder()
        self.assertEqual(diag.replay(self.good, util.TOY, True, state.frame, outdir=out).frame, state.frame)
        self.assertEqual((out / "state.bin").read_bytes(), state.data)
        text = []
        diag.report(self.good, out=text.append)
        self.assertIn("  its state is the one before frame %d" % state.frame, text)
        log = diag.load(self.good.path)     # half written: not a state to aim at
        log.blobs = [b._replace(unsafe=True, frame=b.frame + 9) for b in log.blobs]
        self.assertEqual(diag.reported_end(log), int(r["frame"]) + 1)

    def test_gap(self):
        log = diag.load(self.good.path)
        log.inputs = [i for i in log.inputs if i.frame != 500]
        r = diag.replay(log, util.TOY)
        self.assertEqual((r.frame, r.why), (500, "inputs of frame 500 are missing"))

    def test_compare(self):
        text = []
        self.assertEqual(diag.compare(self.good, self.bad, text.append), (1260, ["enemies"], None))
        self.assertIn("game did not behave the same", "\n".join(text))
        self.assertEqual(diag.compare(self.good, self.good, lambda s: None), (None, [], None))
        other = diag.load(self.good.path)
        i = other.inputs[700]
        other.inputs[700] = i._replace(keys=(i.keys[0] ^ 1,) + i.keys[1:])
        self.assertEqual(diag.compare(self.good, other, lambda s: None)[2], 700)

    def test_report_status(self):
        self.assertEqual(diag.main(["replay", str(self.bad.path), "--game", str(util.TOY), "--all"]), 1)


SOURCE = """
int depth;
int diag_init(void) { return 1; }
__attribute__((noinline)) int breaks(int *p) { depth++; return *p + 1; }
__attribute__((noinline)) int middle(int *p) { return breaks(p) * 3; }
int main(void) { return middle((int *)4) + diag_init(); }
"""


class Symbols(unittest.TestCase):
    """A crash made by hand from a real ARM program."""

    @classmethod
    def setUpClass(cls):
        gcc = diag.TOOLCHAIN / "arm-none-eabi-gcc"
        if not gcc.is_file():
            raise unittest.SkipTest("no ARM toolchain")
        cls.dir = util.folder()
        src = cls.dir / "prog.c"
        src.write_text(SOURCE)
        cls.elf = cls.dir / "prog.elf"
        subprocess.run([str(gcc), "-g", "-O1", "-marm", "-march=armv6k", "-nostartfiles", "-Wl,-emain",
                        "-Wl,-Ttext=0x100000", str(src), "-o", str(cls.elf)], check=True)
        listing = subprocess.run([str(diag.TOOLCHAIN / "arm-none-eabi-objdump"), "-d", str(cls.elf)],
                                 capture_output=True, text=True, check=True).stdout
        find = lambda pat: int(re.search(pat, listing, re.M).group(1), 16)
        cls.pc = find(r"<breaks>:(?:\n.*?)*?^\s+([0-9a-f]+):.*ldr\s+r0, \[r0\]")
        cls.lr = find(r"^\s+([0-9a-f]+):.*bl\s+[0-9a-f]+ <breaks>") + 4
        cls.back = find(r"^\s+([0-9a-f]+):.*bl\s+[0-9a-f]+ <middle>") + 4
        cls.anchor = find(r"^([0-9a-f]+) <diag_init>:")

    def log(self, slide):
        import struct
        regs = [0] * 13 + [0x08001000, self.lr + slide, self.pc + slide, 0x10]
        stack = struct.pack("<4I", 1234, self.back + slide, self.anchor + slide, 0)
        body = struct.pack("<12IQ", 1, 0, 1, 5, 4, 0, 0, 0, 321, 2, 17, len(stack), 0x08001000)
        body += struct.pack("<17Q", *regs) + stack
        head = "kind=game\nbuild_hash=%s\nanchor_diag_init=0x%x\n" % ("ab" * 16, self.anchor + slide)
        return diag.Log(util.FILE_HEADER + util.chunk(diag.CH_HEADER, head.encode()) + util.chunk(diag.CH_CRASH, body))

    def test_function_and_line(self):
        folder = util.folder()
        diag.keep_symbols(self.elf, "ab" * 16, folder)
        for slide in (0, 0x40000):
            log = self.log(slide)
            lines = diag.symbolize_crash(log, log.crashes[0], folder)
            self.assertRegex(lines[0], r"^in breaks \(.*prog\.c:4\)")
            self.assertRegex(lines[1], r"^called from middle \(.*prog\.c:5\)")
            self.assertRegex(lines[2], r"^maybe from main \(.*prog\.c:6\)")
            self.assertEqual(len(lines), 4)     # the address of a function is not a return address
            text = []
            diag.report(log, folder, out=text.append)
            self.assertIn("reading 0x00000004 (a null pointer)", "\n".join(text))
            self.assertIn("breaks", "\n".join(text))

    def test_five_are_kept_compressed(self):
        folder = util.folder()
        for i in range(7):
            p = diag.keep_symbols(self.elf, "%032x" % i, folder)
            os.utime(p, (i, i))
        self.assertEqual(sorted(p.name for p in folder.iterdir()), ["%032x.elf.gz" % i for i in range(2, 7)])
        self.assertLess(p.stat().st_size, self.elf.stat().st_size)
        self.assertEqual(diag.read_elf(p), self.elf.read_bytes())
        p.write_bytes(p.read_bytes()[:200])
        log = self.log(0)
        self.assertIn("cannot read symbols", "\n".join(diag.symbolize_crash(log, log.crashes[0], p)))

    def test_foreign_elf_is_said(self):
        src, elf = self.dir / "other.c", self.dir / "other.elf"
        src.write_text("int main(void) { return 0; }")
        subprocess.run([str(diag.TOOLCHAIN / "arm-none-eabi-gcc"), "-nostartfiles", "-Wl,-emain", str(src), "-o", str(elf)],
                       check=True)
        log = self.log(0)
        lines = diag.symbolize_crash(log, log.crashes[0], elf)
        self.assertIn("not from this build", lines[-1])
        self.assertFalse([l for l in lines if l.startswith("in ")])

    def test_missing_symbols_are_said(self):
        log = self.log(0)
        self.assertIn("no ELF for this build", "\n".join(diag.symbolize_crash(log, log.crashes[0], util.folder())))


if __name__ == "__main__":
    unittest.main()
