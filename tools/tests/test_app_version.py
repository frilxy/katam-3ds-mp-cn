import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import app_version as v  # noqa: E402


class Version(unittest.TestCase):
    def test_numbers(self):
        for text, n in {"0": 0, "2": 2, "11": 11, "0.12.0": 192, "0.12.1": 193, "0.13.0": 208, "1.0.0": 1024, "63.63.15": 65535}.items():
            self.assertEqual((v.number(text), v.text(n)), (n, text))
        for n in range(12, 65536):
            self.assertEqual(v.number(v.text(n)), n)

    def test_refused(self):
        for text in ("", "12", "0.12", "0.12.0.1", "0.64.0", "0.12.16", "64.0.0", "0.0.11", "00.12.0", "0.012.0", "0.12.0 ", "v0.12.0", "-1", "0.12.x", "0.12.0\n"):
            with self.subTest(text=text), self.assertRaises(ValueError):
                v.number(text)

    def test_order(self):
        rising = ["2", "10", "11", "0.11.1", "0.12.0", "0.12.1", "0.12.15", "0.13.0", "0.63.15", "1.0.0"]
        for i, a in enumerate(rising):
            for k, b in enumerate(rising):
                self.assertEqual(v.newer(v.number(a), v.number(b)), i > k, (a, b))
        self.assertFalse(v.newer(v.number("0.11.0"), 11))
        self.assertFalse(v.newer(v.number("0.2.0"), 11))  # 32 is above 11, but it reads as older

    def test_written(self):
        """set_version.py changes the number in the ticket and in the metadata, and no other byte."""
        def cia(kind=b"\0\1\0\4"):  # header, certificates, ticket, metadata; each part starts at a multiple of 64
            head = struct.pack("<IHHIIIIQ", 0x2020, 0, 0, 0xA00, 0x350, 0xB34, 0, 0).ljust(0x2040, b"h")
            return head + b"c" * 0xA00 + (kind + b"t" * 0x34C).ljust(0x380, b"-") + (kind + b"m" * 0xB30).ljust(0xB40, b"-") + b"content"

        ticket, tmd = 0x2040 + 0xA00 + 0x140 + 0xA6, 0x2040 + 0xA00 + 0x380 + 0x140 + 0x9C
        with tempfile.TemporaryDirectory(dir=ROOT / "tmp") as d:
            f = pathlib.Path(d) / "app.cia"

            def run(data, text):
                f.write_bytes(data)
                r = subprocess.run([sys.executable, ROOT / "ctr/tools/set_version.py", f, text], capture_output=True, text=True)
                return r.returncode, f.read_bytes()

            for text, n in {"0": 0, "11": 11, "0.12.0": 192, "1.0.0": 1024}.items():
                right = bytearray(cia())
                right[ticket:ticket + 2] = right[tmd:tmd + 2] = struct.pack(">H", n)
                self.assertEqual(run(cia(), text), (0, bytes(right)), text)
            self.assertEqual(run(cia(), "12"), (1, cia()))
            self.assertEqual(run(cia(b"\0\1\0\3"), "0.12.0"), (1, cia(b"\0\1\0\3")))

    def test_release(self):
        """release.py with its own copies of the two lists."""
        with tempfile.TemporaryDirectory(dir=ROOT / "tmp") as d:
            d = pathlib.Path(d)
            for p in ("ctr/tools/release.py", "tools/app_version.py"):
                (d / p).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(ROOT / p, d / p)
            (d / "ctr/meta").mkdir()
            (d / "app.cia").write_bytes(b"x")
            log, version = d / "ctr/meta/releases.txt", d / "ctr/meta/version.txt"
            log.write_text("10 aaaaaaaa 00\n11 bbbbbbbb 00\n")

            def run(text, *args):
                version.write_text(text + "\n")
                return subprocess.run([sys.executable, d / "ctr/tools/release.py", *args], capture_output=True, text=True)

            for text in ("11", "0.11.0", "0.2.0", "12", "0.12", "0.64.0", "0.12.16", ""):
                r = run(text, "check")
                self.assertTrue(r.returncode and "version" in r.stderr.lower(), (text, r))
            self.assertEqual(run("0.12.0", "check").returncode, 0)
            self.assertEqual(run("0.12.0", "add", d / "app.cia", "cccccccc").returncode, 0)
            self.assertTrue(log.read_text().splitlines()[-1].startswith("0.12.0 cccccccc "))
            self.assertIn("not higher than the last release, 0.12.0", run("0.12.0", "check").stderr)
            self.assertEqual(run("0.12.1", "check").returncode, 0)


if __name__ == "__main__":
    unittest.main()
