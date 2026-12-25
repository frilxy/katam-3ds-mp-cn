import os
import socket
import struct
import subprocess
import sys
import tempfile
import unittest
import urllib.error
import urllib.request

TOOL = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "fbi_send.py")


class FbiSend(unittest.TestCase):
    def offer(self, download):
        """Play FBI's part; returns (exit code, output, what was downloaded)."""
        data = os.urandom(300000)
        with tempfile.TemporaryDirectory() as d, socket.create_server(("127.0.0.1", 0)) as srv:
            path = os.path.join(d, "a file.cia")
            with open(path, "wb") as f:
                f.write(data)
            srv.settimeout(10)
            p = subprocess.Popen([sys.executable, TOOL, "127.0.0.1", path, "--fbi-port",
                                  str(srv.getsockname()[1])], stdout=subprocess.PIPE,
                                 stderr=subprocess.STDOUT, text=True)
            c, _ = srv.accept()
            with c:
                c.settimeout(10)
                r = c.makefile("rb")
                n, = struct.unpack("!L", r.read(4))
                url = "http://" + r.read(n).decode()
                got = None
                if download:
                    with self.assertRaises(urllib.error.HTTPError):
                        urllib.request.urlopen(url.rsplit("/", 1)[0] + "/other", timeout=10)
                    with urllib.request.urlopen(url, timeout=10) as u:
                        got = u.read()
                    c.sendall(b"\0")
                r.close()
            out, _ = p.communicate(timeout=20)
        return p.returncode, out, got == data

    def test_send(self):
        code, out, same = self.offer(True)
        self.assertEqual((code, same), (0, True), out)

    def test_cancelled(self):
        code, out, _ = self.offer(False)
        self.assertNotEqual(code, 0)
        self.assertIn("without downloading", out)

    def test_public_address_refused(self):
        r = subprocess.run([sys.executable, TOOL, "8.8.8.8", TOOL], capture_output=True, text=True)
        self.assertEqual(r.returncode, 2)


if __name__ == "__main__":
    unittest.main()
