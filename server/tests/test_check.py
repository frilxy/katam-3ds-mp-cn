"""katam_check.py on its own. test_internet.py runs it through simulated routers too."""
import contextlib
import io
import re
import subprocess
import sys
import threading
import time
import unittest
from concurrent.futures import ThreadPoolExecutor

from helpers import *
from helpers import SERVER_DIR, Server, udp_socket

import katam_check as kc

CHECK = os.path.join(SERVER_DIR, "katam_check.py")


def run_check(*args):
    r = subprocess.run([sys.executable, "-B", CHECK] + list(args), timeout=60,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True)
    assert "Traceback" not in r.stdout, r.stdout
    return r.returncode, r.stdout


class Check(unittest.TestCase):
    SLOW = ("reachable_server", "no_server", "rate_limit_and_wrong_server", "rate_while_measuring")

    @classmethod
    def setUpClass(cls):
        """The slow parts wait for the network most of the time, so they run together."""
        cls.pool = ThreadPoolExecutor(len(cls.SLOW))
        cls.running = {n: cls.pool.submit(getattr(cls(), n)) for n in cls.SLOW}

    @classmethod
    def tearDownClass(cls):
        cls.pool.shutdown()

    def test_reachable_server(self):
        self.running["reachable_server"].result()

    def test_no_server(self):
        self.running["no_server"].result()

    def test_rate_limit_and_wrong_server(self):
        self.running["rate_limit_and_wrong_server"].result()

    def test_rate_while_measuring(self):
        self.running["rate_while_measuring"].result()

    def reachable_server(self):
        server = Server()
        try:
            code, text = run_check("127.0.0.1:%d" % server.port, "--seconds", "3")
        finally:
            server.stop()
        self.assertEqual(code, 0)
        for part in ("the server answers", "Loss           0%", "Large packets  arrive", "VERY GOOD"):
            self.assertIn(part, text)
        self.assertEqual(server.text().count("Connection check from"), 1)
        self.assertNotIn("joined", server.text())
        self.assertNotIn("Refused", server.text())

    def no_server(self):
        with udp_socket() as s:
            port = s.getsockname()[1]
        begin = time.monotonic()
        code, text = run_check("127.0.0.1:%d" % port)
        self.assertLess(time.monotonic() - begin, kc.CONTACT_WAIT)
        self.assertEqual(code, 1)
        self.assertIn("no server on this port", text)

    def test_bad_arguments(self):
        for args in ((), ("example.com",), ("1.2.3",), ("1.2.3.4:0",), ("1.2.3.4:x",),
                     ("1.2.3.4:70000",), ("1.2.3.4", "--seconds", "1"),
                     ("1.2.3.4", "--seconds", "3600")):
            self.assertEqual(run_check(*args)[0], 2)

    def test_causes_are_listed_in_order(self):
        keys = ("isn't running", "Wrong address", "doesn't forward", "firewall",
                "shares one address", "same home")
        text = "\n".join(kc.causes("203.0.113.7"))
        places = [text.index(k) for k in keys]
        self.assertEqual(places, sorted(places))
        self.assertIn("only works in the host's home", "".join(kc.causes("192.168.1.20")))
        self.assertIn("one of those", "".join(kc.causes("100.70.0.1")))
        self.assertNotIn("one of those", "".join(kc.causes("203.0.113.7")))

    def rate_limit_and_wrong_server(self):
        """At most 10 packets a second, and answers that make no sense do not count."""
        arrivals = []
        with udp_socket() as s:
            s.settimeout(0.1)
            done = threading.Event()

            def other_program():
                while not done.is_set():
                    try:
                        data, sender = s.recvfrom(2048)
                    except OSError:
                        continue
                    arrivals.append((time.monotonic(), len(data), data[4]))
                    s.sendto(b"hello?", sender)
                    s.sendto(pack(REFUSE, 0xFF, 0, bytes(70)), sender)     # wrong nonce
            t = threading.Thread(target=other_program)
            t.start()
            code, text = run_check("127.0.0.1:%d" % s.getsockname()[1])
            done.set()
            t.join()
        self.assertEqual(code, 1)
        self.assertIn("Something else answered", text)
        self.assertLessEqual(len(arrivals), 11)
        self.assertEqual({(size, version) for _, size, version in arrivals}, {(128, 0)})

    def rate_while_measuring(self):
        with udp_socket() as s:
            line = kc.Line("127.0.0.1", s.getsockname()[1])
            begin = time.monotonic()
            kc.measure(line, 1)
            self.assertGreater(time.monotonic() - begin, 1.5)
            line.sock.close()
            s.setblocking(False)
            sizes = []
            with contextlib.suppress(BlockingIOError):
                while True:
                    sizes.append(len(s.recv(2048)))
        self.assertEqual((sizes.count(128), sizes.count(1054)), (9, 1))

    def report(self, small, large, lost=0):
        class Fake(kc.Line):
            def __init__(self):
                self.answers = [(kc.SMALL, ms) for ms in small] + [(kc.LARGE, m) for m in large]
                self.sent = {kc.SMALL: len(small) + lost, kc.LARGE: 10}
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = kc.report(Fake())
        return code, out.getvalue()

    def test_verdicts(self):
        for one_way, lost, word in ((10, 0, "VERY GOOD"), (100, 0, "GOOD"), (10, 4, "GOOD"),
                                    (180, 0, "PLAYABLE"), (100, 10, "PLAYABLE"),
                                    (300, 0, "POOR"), (10, 40, "POOR")):
            code, text = self.report([2 * one_way] * 90, [2 * one_way] * 10, lost)
            self.assertEqual(code, 0)
            self.assertEqual(re.search(r"home: ([A-Z ]+)\n", text).group(1), word)
        code, text = self.report([20] * 90, [])
        self.assertEqual(code, 1)
        self.assertIn("DO NOT ARRIVE", text)
        self.assertEqual(self.report([], [], 90)[0], 1)

    def test_largest_packet_is_the_one_the_server_really_sends(self):
        self.assertEqual(kc.LARGE, 16 + len(chunk_body(bytes(1024), 0)))


if __name__ == "__main__":
    unittest.main()
