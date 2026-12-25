import hashlib
import sys
import hmac
import ipaddress
import os
import pathlib
import random
import socket
import struct
import subprocess
import threading
import time
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import util  # noqa: E402
from util import diag  # noqa: E402
import devlink  # noqa: E402  (util sets the path)

LOOPBACK = ipaddress.ip_network("127.0.0.0/8")
NAME = "00007-game-0badcafe.kdg"


class Clock:
    now = 0.0

    def __call__(self):
        return self.now


def new_link(**kw):
    said = []
    link = devlink.Link(util.folder() / "logs", said.append, **kw)
    link.said = said
    return link


class Console:
    """The console's side of the protocol, talking to a Peer without sockets."""

    def __init__(self, link, cid=b"C" * 16):
        self.peer = devlink.Peer(link)
        link.peers.append(self.peer)
        self.cid, self.seq, self.rseq, self.got = cid, 0, 0, []

    def hello(self, mode):
        self.first = b"KDL1" + bytes([mode, 0, 0, 0]) + self.cid + os.urandom(32)
        self.peer.feed(self.first)
        return self.take()

    def take(self):
        out = bytes(self.peer.out)
        self.peer.out.clear()
        return out

    def join(self, code=None, key=None):
        ch = self.hello(1 if code else 2)
        if len(ch) == 8:
            return ch[4]
        key = devlink.code_key(code, self.first, ch[8:40]) if code else key
        self.mac_ok = hmac.compare_digest(ch[40:], devlink.derive(key, b"mac", self.first, ch))
        self.tx = devlink.derive(key, b"to mac", self.first, ch)
        self.rx = devlink.derive(key, b"to console", self.first, ch)
        self.long_term = devlink.derive(key, b"long term", self.first, ch)
        self.peer.feed(devlink.derive(key, b"console", self.first, ch))
        self.read()
        return 0

    def pack(self, typ, body=b""):
        m = struct.pack("<II", len(body), typ) + body
        m += hmac.new(self.tx, struct.pack("<Q", self.seq) + m, hashlib.sha256).digest()[:16]
        self.seq += 1
        return m

    def send(self, typ, body=b""):
        self.peer.feed(self.pack(typ, body))
        return self.read()

    def read(self):
        data, new = self.take(), []
        while data:
            n, typ = struct.unpack_from("<II", data)
            m, tag = data[:8 + n], data[8 + n:24 + n]
            assert tag == hmac.new(self.rx, struct.pack("<Q", self.rseq) + m, hashlib.sha256).digest()[:16]
            self.rseq += 1
            new.append((typ, m[8:]))
            data = data[24 + n:]
        self.got += new
        return new

    def offer(self, size, name=NAME, number=None):
        number = int(name[:5]) if number is None else number
        return self.send(devlink.OFFER, struct.pack("<IIBB", number, size, 0, len(name)) + name.encode())

    def finish(self, content, number=7):
        return self.send(devlink.DONE, struct.pack("<II", number, len(content)) + hashlib.sha256(content).digest())


def paired(**kw):
    link = new_link(**kw)
    link.pairing = devlink.Pairing(clock=link.clock)
    c = Console(link)
    assert c.join(link.pairing.code) == 0
    return link, c


class Security(unittest.TestCase):
    def test_pairing_then_connecting(self):
        link, c = paired()
        self.assertTrue(c.mac_ok)
        self.assertEqual(c.got, [(devlink.WELCOME, b"")])
        self.assertIsNone(link.pairing)
        self.assertEqual((link.keys.path.stat().st_mode & 0o777), 0o600)
        again = devlink.Link(link.logs, link.said.append)
        d = Console(again)
        self.assertEqual(d.join(key=c.long_term), 0)
        self.assertEqual(d.got, [(devlink.WELCOME, b"")])

    def test_wrong_code(self):
        link = new_link()
        link.pairing = devlink.Pairing("0123456789AB")
        for i in range(devlink.CODE_TRIES):
            c = Console(link)
            with self.assertRaises(devlink.Refused):
                c.join("0123456789AC")
            self.assertFalse(c.mac_ok)
        self.assertEqual(link.keys.keys, {})
        self.assertEqual(Console(link).join("0123456789AB"), devlink.NO_PAIRING)     # used up

    def test_code_expires_and_works_once(self):
        clock = Clock()
        link = new_link(clock=clock)
        link.pairing = devlink.Pairing(clock=clock)
        clock.now = devlink.CODE_SECONDS + 1
        self.assertEqual(Console(link).join(link.pairing.code), devlink.NO_PAIRING)
        link, c = paired()
        self.assertEqual(Console(link).join("0123456789AB"), devlink.NO_PAIRING)

    def test_wrong_or_missing_key(self):
        link, _ = paired()
        with self.assertRaises(devlink.Refused):
            Console(link).join(key=b"x" * 32)
        self.assertEqual(Console(link, b"D" * 16).join(key=b"x" * 32), devlink.UNKNOWN)

    def test_recorded_handshake_is_useless(self):
        link, c = paired()
        first = Console(link)
        ch = first.hello(2)
        proof = devlink.derive(c.long_term, b"console", first.first, ch)
        first.peer.feed(proof)
        self.assertTrue(first.peer.ready())
        replayed = devlink.Peer(link)
        replayed.feed(first.first)
        with self.assertRaises(devlink.Refused):
            replayed.feed(proof)

    def test_changed_repeated_or_reordered_messages(self):
        for change in ("flip", "repeat", "swap", "reflect"):
            link, c = paired()
            a, b = c.pack(devlink.PING), c.pack(devlink.INFO, b"build_hash=1\n")
            with self.assertRaises(devlink.Refused, msg=change):
                if change == "flip":
                    c.peer.feed(a[:-1] + bytes([a[-1] ^ 1]))
                elif change == "repeat":
                    c.peer.feed(a + a)
                elif change == "swap":
                    c.peer.feed(b + a)
                else:
                    c.peer.feed(a)
                    c.peer.feed(bytes(c.peer.out) + b"\0" * 32)

    def test_codes_are_random(self):
        self.assertEqual(len({devlink.new_code() for _ in range(200)}), 200)
        self.assertGreaterEqual(len(devlink.CODE_LETTERS) ** 12, 1 << 60)

    def test_never_listens_everywhere(self):
        for bad in ("0.0.0.0", "8.8.8.8"):
            with self.assertRaises(SystemExit):
                devlink.main(["run", "--bind", bad])


class Files(unittest.TestCase):
    def outside(self, link):
        """Everything that exists, apart from the console's folder and the key file."""
        top = link.logs.parent
        ok = (link.logs / "console-43434343", link.logs / ".devlink")
        return [p for p in top.rglob("*") if p != link.logs and p not in ok and not any(o in p.parents for o in ok)]

    def test_hostile_names(self):
        for name in ("../../evil.kdg", "/tmp/x.kdg", "00007-game-0badcafe.kdg/..", "00007-game-0badcafe.kdg\0", "",
                     "00007-game-0BADCAFE.kdg", "00007-evil-0badcafe.kdg", "00007-game-0badcafe.kdg\n", ".devlink"):
            link, c = paired()
            with self.assertRaises(devlink.Refused, msg=name):
                c.offer(100, name, 7)
            self.assertEqual(self.outside(link), [])

    def test_sizes(self):
        for size in (0, devlink.MAX_FILE + 1, 0xFFFFFFFF):
            _, c = paired()
            with self.assertRaises(devlink.Refused):
                c.offer(size)
        link, c = paired(total=1000)
        self.assertEqual(c.offer(2000), [])
        self.assertIn("no room", link.said[-1])
        link, c = paired()
        c.offer(100)
        with self.assertRaises(devlink.Refused):
            c.send(devlink.DATA, struct.pack("<II", 7, 0) + bytes(101))
        link, c = paired()
        c.offer(100)
        with self.assertRaises(devlink.Refused):
            c.send(devlink.DATA, struct.pack("<II", 7, 50) + bytes(10))      # would leave a hole
        _, c = paired()
        with self.assertRaises(devlink.Refused):
            c.peer.feed(struct.pack("<II", devlink.MAX_BODY + 1, 2))

    def test_resume_checksum_and_growth(self):
        content = os.urandom(50000)
        link, c = paired()
        self.assertEqual(c.offer(len(content)), [(devlink.WANT, struct.pack("<II", 7, 0))])
        c.send(devlink.DATA, struct.pack("<II", 7, 0) + content[:16384])
        c.peer.close()

        d = Console(link)
        d.join(key=c.long_term)
        self.assertEqual(d.offer(len(content)), [(devlink.WANT, struct.pack("<II", 7, 16384))])
        d.send(devlink.DATA, struct.pack("<II", 7, 16384) + content[16384:32768])
        d.send(devlink.DATA, struct.pack("<II", 7, 32768) + content[32768:])
        self.assertEqual(d.finish(content), [(devlink.RESULT, struct.pack("<IB", 7, 1))])
        path = link.logs / "console-43434343" / NAME
        self.assertEqual(path.read_bytes(), content)

        more = content + b"later"
        self.assertEqual(d.offer(len(more)), [(devlink.WANT, struct.pack("<II", 7, len(content)))])
        d.send(devlink.DATA, struct.pack("<II", 7, 49152) + more[49152:])
        d.finish(more)
        self.assertEqual(path.read_bytes(), more)

        d.offer(len(more) + 1)
        d.send(devlink.DATA, struct.pack("<II", 7, len(more)) + b"!")
        self.assertEqual(d.finish(more + b"?"), [(devlink.RESULT, struct.pack("<IB", 7, 0))])
        self.assertEqual(path.read_bytes(), more)       # the good copy stays
        self.assertEqual(sorted(p.name for p in path.parent.iterdir()), [NAME])

    def test_random_messages(self):
        """Correctly signed nonsense, and raw noise: refused or ignored, nothing written elsewhere."""
        r = random.Random(3)
        for _ in range(400):
            link, c = paired()
            try:
                if r.random() < 0.5:
                    c.offer(r.randrange(1, 5000))
                for _ in range(6):
                    body = bytes(r.randrange(256) for _ in range(r.choice((0, 1, 4, 5, 8, 9, 10, 40, 200))))
                    if r.random() < 0.3:
                        body = diag.SYNC + body
                    c.send(r.randrange(0, 24), body)
            except (devlink.Refused, diag.Bad, struct.error):
                pass
            self.assertEqual(self.outside(link), [])
            c.peer.close()
        for _ in range(400):
            link = new_link()
            link.pairing = devlink.Pairing()
            p = devlink.Peer(link)
            noise = bytes(r.randrange(256) for _ in range(r.randrange(300)))
            try:
                p.feed((devlink.MAGIC + bytes([r.randrange(4)]) if r.random() < 0.5 else b"") + noise)
            except devlink.Refused:
                pass
            self.assertNotEqual(p.state, "open")

    def test_live_text_is_harmless(self):
        link, c = paired()
        text = b"\x1b[2Jboo\x07"
        body = b"\0" + bytes([diag.R_EVENT]) + b"\0\x0f\0\0\x01" + util.varint(len(text)) + text
        c.send(devlink.INFO, b"build_hash=\x1b[31m\n")
        c.send(devlink.LIVE, util.chunk(diag.CH_RECORDS, body))
        out = "\n".join(link.said)
        self.assertIn("boo", out)
        self.assertNotIn("\x1b", out)
        c.peer.close()
        live = next((link.logs / "console-43434343").glob("live-*.kdg"))
        self.assertEqual(len(diag.load(live).events), 1)


class Proxy:
    """A bad connection: every link through it breaks after a while."""

    def __init__(self, target, cuts):
        self.target, self.cuts, self.broken = target, list(cuts), 0
        self.sock = socket.create_server(("127.0.0.1", 0))
        self.port = self.sock.getsockname()[1]
        threading.Thread(target=self.loop, daemon=True).start()

    def loop(self):
        while True:
            try:
                a, _ = self.sock.accept()
            except OSError:
                return
            b = socket.create_connection(("127.0.0.1", self.target))
            left = self.cuts.pop(0) if self.cuts else 1 << 40
            a.settimeout(0.01)
            b.settimeout(0.01)
            alive = True
            while alive:
                for x, y in ((a, b), (b, a)):
                    try:
                        data = x.recv(4096)
                        if not data:
                            alive = False
                            break
                        y.sendall(data[:left])
                        left -= len(data)
                        if left <= 0:
                            alive = False
                            self.broken += 1
                            break
                    except socket.timeout:
                        pass
                    except OSError:
                        alive = False
                        break
            a.close()
            b.close()

    def close(self):
        self.sock.close()


class WithProgram(unittest.TestCase):
    """The C library against the real server, over loopback."""

    def setUp(self):
        util.build()
        self.link = new_link()
        self.server = devlink.Server(self.link, "127.0.0.1", 0, LOOPBACK)
        self.dir, self.stop = util.folder(), False
        self.thread = threading.Thread(target=self.loop)
        self.thread.start()

    def loop(self):
        while not self.stop:
            self.server.step(0.02)

    def tearDown(self):
        self.stop = True
        self.thread.join()
        self.server.close()

    def console(self, code, seconds, mode="normal", port=None):
        p = subprocess.run([str(util.PROGRAM.with_name("test_asan")), "link", str(self.dir),
                            "127.0.0.1:%d" % (port or self.server.port), code, str(seconds), mode],
                           capture_output=True, text=True, timeout=60)
        self.assertEqual(p.returncode, 0, p.stderr[-2000:])
        return p.stdout

    def pair(self, port=None, typed=None):
        self.link.pairing = devlink.Pairing()
        c = self.link.pairing.code
        return self.console(typed or "%s-%s %s" % (c[:4], c[4:8].lower(), c[8:]), 1, port=port)

    def test_transfer_over_a_breaking_connection(self):
        proxy = Proxy(self.server.port, [1 << 40, 60000, 70000, 50000, 65000])
        self.addCleanup(proxy.close)
        self.assertIn("link 4", self.pair(proxy.port))
        self.console("-", 10, port=proxy.port)
        self.assertGreaterEqual(proxy.broken, 3)
        got = {p.name: p for p in self.link.files}
        self.assertEqual(len(got), 1)
        name, path = got.popitem()
        there = (self.dir / name).read_bytes()
        here = path.read_bytes()
        self.assertEqual(here, there[:len(here)])
        log = diag.load(path)
        self.assertEqual(log.problems, [])
        self.assertEqual(log.reports[0]["reason"], "over the air")
        self.assertIsNotNone(log.find_blob(diag.BLOB_BOTTOM))
        self.assertTrue(any("live check" in s for s in self.link.said))

    def test_wrong_code(self):
        self.assertIn("link 5", self.pair(typed="0000-0000-0000"))
        self.assertEqual(self.link.keys.keys, {})
        self.assertFalse((self.dir / "link.key").exists())

    def test_address_inside_the_code(self):
        try:
            server = devlink.Server(self.link, "127.0.0.1", devlink.PORT, LOOPBACK)
        except OSError:
            self.skipTest("the port is in use")
        old, self.server = self.server, server
        time.sleep(0.2)         # the loop has moved on to the new one
        old.close()
        self.link.pairing = devlink.Pairing()
        code = self.link.pairing.code + devlink.address_tail("127.0.0.1")
        p = subprocess.run([str(util.PROGRAM.with_name("test_asan")), "link", str(self.dir), "-", code, "1"],
                           capture_output=True, text=True, timeout=60)
        self.assertEqual(p.returncode, 0, p.stderr[-2000:])
        self.assertIn("link 4", p.stdout)

    def test_console_rejects_a_false_mac(self):
        self.pair()
        for k in self.link.keys.keys:
            self.link.keys.keys[k] = b"x" * 32
        out = self.console("-", 2)
        self.assertIn("link 5", out)
        self.assertNotIn("link 4", out)

    def test_online_game_comes_first(self):
        self.pair()
        self.console("-", 5, "online")
        path = self.link.files[0]
        self.assertEqual(diag.load(path).end["reason"], "done")      # sent only after the session ended
        self.assertEqual(path.read_bytes(), (self.dir / path.name).read_bytes())
        self.assertTrue((self.dir / path.name).with_suffix(".snt").exists())

    def test_build(self):
        self.pair()
        content = b"3DSX" + os.urandom(150000)
        f = util.folder() / "katam new.3dsx"
        f.write_bytes(content)
        self.link.set_build(f)
        out = self.console("-", 4, "no-report")
        self.assertIn("build 1 katam_new.3dsx", out)
        self.assertIn("build 2 katam_new.3dsx", out)
        self.assertIn("build 4 installed", out)
        self.assertEqual((self.dir / "installed.3dsx").read_bytes(), content)
        self.assertIsNone(self.link.build)
        (self.dir / "installed.3dsx").unlink()

        self.link.set_build(f)
        out = self.console("-", 4, "decline")
        self.assertIn("build 2", out)
        self.assertNotIn("build 3", out)
        self.assertFalse((self.dir / "installed.3dsx").exists())
        self.assertFalse((self.dir / "incoming.3dsx").exists())
        self.assertIn("devlink: declined on the console", self.link.said)

        self.link.set_build(f)
        self.link.build.sha = b"0" * 32
        out = self.console("-", 4, "no-report")
        self.assertIn("build 5 damaged", out)
        self.assertNotIn("build 2", out)
        self.assertFalse((self.dir / "installed.3dsx").exists())

    def test_build_files_are_checked(self):
        f = util.folder() / "x.cia"
        f.write_bytes(b"not a cia")
        with self.assertRaises(ValueError):
            devlink.Build(f)

    def test_hostile_mac(self):
        """A Mac that knows the key but sends nonsense must not disturb the console program (ASan)."""
        self.pair()
        r = random.Random(4)
        original = devlink.Peer.message
        sent = []

        def message(peer, typ, b):
            original(peer, typ, b)
            for _ in range(5):
                t = r.choice((0, 16, 17, 18, 19, 20, 20, 21, 21, 40))
                body = bytes(r.randrange(256) for _ in range(r.choice((0, 1, 4, 5, 8, 54, 60, 101, 3000))))
                if t == 19 and r.random() < 0.7:
                    body = struct.pack("<I", r.randrange(1, 9000)) + os.urandom(32) + b"\0" + os.urandom(16) + b"\xff" + body
                if t == 20 and r.random() < 0.7:
                    body = struct.pack("<I", r.randrange(3) * 4) + body
                if t in (17, 18) and r.random() < 0.7:
                    body = struct.pack("<I", r.randrange(1, 5)) + struct.pack("<I", r.getrandbits(32))[:4 if t == 17 else 1]
                sent.append(t)
                peer.send(t, body)
        devlink.Peer.message = message
        try:
            self.console("-", 8)
        finally:
            devlink.Peer.message = original
        self.assertGreater(len(sent), 20)

    def test_absent_mac_changes_nothing(self):
        self.pair()
        s = socket.create_server(("127.0.0.1", 0))
        port = s.getsockname()[1]
        s.close()
        key = (self.dir / "link.key")
        key.write_text(key.read_text().replace(":%d\n" % self.server.port, ":%d\n" % port))
        out = self.console("-", 2)
        self.assertNotIn("link 4", out)
        self.assertEqual(len(list(self.dir.glob("*.rep"))), 1)


if __name__ == "__main__":
    unittest.main()
