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

    def __init__(self, link):
        self.peer = devlink.Peer(link)
        link.peers.append(self.peer)
        self.seq, self.rseq, self.got = 0, 0, []

    def take(self):
        out = bytes(self.peer.out)
        self.peer.out.clear()
        return out

    def start(self, reveal=None):
        """Pairing up to the number. reveal: what to show instead of the promised key."""
        self.secret, nonce = os.urandom(32), os.urandom(32)
        self.reveal = devlink.x25519(self.secret, devlink.BASE) + nonce
        self.first = devlink.MAGIC + b"\1\0\0\0" + bytes(16) + devlink.commitment(self.reveal)
        self.peer.feed(self.first)
        ch = self.take()
        if len(ch) == 8:
            return ch[4]
        assert len(ch) == 72
        key = devlink.pair_key(devlink.x25519(self.secret, ch[40:]), self.first, ch, self.reveal)
        self.peer.feed(reveal or self.reveal)
        self.key, self.number = key, devlink.number_of(key)
        return 0

    def confirm(self):
        self.peer.feed(devlink.mac(self.key, b"same"))
        out = self.take()
        assert out[:32] == devlink.mac(self.key, b"stored")
        self.long_term = devlink.mac(self.key, b"long term")
        self.cid = devlink.console_id(self.long_term)
        self.tx, self.rx = devlink.mac(self.key, b"to computer"), devlink.mac(self.key, b"to console")
        self.read(out[32:])

    def hello(self, key):
        nonce = os.urandom(32)
        self.first = devlink.MAGIC + b"\2\0\0\0" + devlink.mac(key, b"who", nonce)[:16] + nonce
        self.peer.feed(self.first)
        return self.take()

    def join(self, key):
        ch = self.hello(key)
        if len(ch) == 8:
            return ch[4]
        self.known = hmac.compare_digest(ch[40:], devlink.derive(key, b"computer", self.first, ch))
        self.tx = devlink.derive(key, b"to computer", self.first, ch)
        self.rx = devlink.derive(key, b"to console", self.first, ch)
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

    def read(self, data=None):
        data, new = self.take() if data is None else data, []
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
    link.pairing = devlink.Pairing(link.clock)
    c = Console(link)
    assert c.start() == 0
    c.confirm()
    return link, c


def search(kind, key=None, nonce=None):
    head = devlink.FIND + bytes([kind, 0, 0, 0]) + (nonce or os.urandom(16))
    return head + (devlink.mac(key, b"find", head)[:16] if key else bytes(16))


class KeyExchange(unittest.TestCase):
    """RFC 7748, 5.2 and 6.1. The same vectors are in test_diag.c."""

    def x(self, k, u):
        return devlink.x25519(bytes.fromhex(k), bytes.fromhex(u)).hex()

    def test_vectors(self):
        self.assertEqual(self.x("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4",
                                "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c"),
                         "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552")
        self.assertEqual(self.x("4b66e9d4d1b4673c5ad22691957d6af5c11b6421e0ea01d42ca4169e7918ba0d",
                                "e5210f12786811d3f4b7959d0538ae2c31dbe7106fc03c3efc4cd549c715a493"),
                         "95cbde9476e8907d7aade45cb4b873f88b595a68799fa152e6f8f7647aac7957")
        k = u = devlink.BASE
        for i in range(1000):
            k, u = devlink.x25519(k, u), k
            if not i:
                self.assertEqual(k.hex(), "422c8e7a6227d7bca1350b3e2bb7279f7897b87bb6854b783c60e80311ae3079")
        self.assertEqual(k.hex(), "684cf59ba83309552800ef566f2f4d3c1c3887c49360e3875f2eb94d99532c51")
        a = "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a"
        b = "5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb"
        self.assertEqual(self.x(a, devlink.BASE.hex()), "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a")
        self.assertEqual(self.x(b, devlink.BASE.hex()), "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f")
        self.assertEqual(self.x(a, self.x(b, devlink.BASE.hex())), "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742")

    def test_console_and_computer_agree(self):
        """Random and awkward points: near 0, near the prime, and the ones of small order."""
        util.build()
        r, p = random.Random(1), devlink.PRIME
        low = [0, 1, p - 1, p, p + 1, 325606250916557431795983626356110631294008115727848805560023387167927233504,
               39382357235489614581723060781553021112529911719440698176882885853963445705823]
        points = [v % 2 ** 255 for v in low] + [2, 9, 18, 19, 20, p - 2, p - 19, 2 ** 255 - 1, 2 ** 256 - 1, 2 ** 256 - 38, 2 ** 224 - 1]
        points += [r.getrandbits(256) for _ in range(300)]
        rows = [(r.getrandbits(256).to_bytes(32, "little"), v.to_bytes(32, "little")) for v in points]
        out = subprocess.run([str(util.PROGRAM.with_name("test_asan")), "x25519", "-"], capture_output=True, text=True, check=True,
                             input="".join("%s %s\n" % (k.hex(), u.hex()) for k, u in rows)).stdout.split("\n")
        refused = 0
        for (k, u), line in zip(rows, out):
            want = devlink.x25519(k, u)
            refused += want is None
            self.assertEqual(line, "%s %d" % ((want or bytes(32)).hex(), 0 if want else -1))
        self.assertEqual(refused, len(low))


class Security(unittest.TestCase):
    def test_pairing_then_connecting(self):
        link, c = paired()
        self.assertEqual(c.got, [(devlink.WELCOME, b"")])
        self.assertTrue(any(c.number[:3] + " " + c.number[3:] in s for s in link.said))
        self.assertIsNotNone(link.pairing)
        c.send(devlink.INFO, b"build_hash=1\n")
        self.assertIsNone(link.pairing)             # over when the console has shown that it kept the key
        self.assertEqual((link.keys.path.stat().st_mode & 0o777), 0o600)
        again = devlink.Link(link.logs, link.said.append)
        d = Console(again)
        self.assertEqual(d.join(c.long_term), 0)
        self.assertTrue(d.known)
        self.assertEqual(d.got, [(devlink.WELCOME, b"")])

    def test_nothing_is_kept_without_the_answer(self):
        link = new_link()
        link.pairing = devlink.Pairing()
        c = Console(link)
        self.assertEqual(c.start(), 0)
        self.assertEqual(link.keys.keys, {})
        with self.assertRaises(devlink.Refused):
            c.peer.feed(os.urandom(32))
        c.peer.close()
        self.assertEqual(link.keys.keys, {})
        self.assertIsNone(link.pairing.peer)
        self.assertIn("not confirmed", link.said[-1])
        self.assertEqual(Console(link).start(), 0)          # another try is possible

    def test_a_key_that_was_not_promised(self):
        for change in ("other key", "other nonce"):
            link = new_link()
            link.pairing = devlink.Pairing()
            c, k = Console(link), devlink.x25519(os.urandom(32), devlink.BASE)
            with self.assertRaises(devlink.Refused, msg=change):
                c.start(k + os.urandom(32) if change == "other key" else k + bytes(32))
            self.assertFalse(any("Press A" in s for s in link.said))

    def test_useless_keys(self):
        for point in (bytes(32), b"\1" + bytes(31), devlink.PRIME.to_bytes(32, "little")):
            link = new_link()
            link.pairing = devlink.Pairing()
            p, reveal = devlink.Peer(link), point + bytes(32)
            p.feed(devlink.MAGIC + b"\1\0\0\0" + bytes(16) + devlink.commitment(reveal))
            with self.assertRaises(devlink.Refused):
                p.feed(reveal)

    def test_somebody_in_between(self):
        """He pairs with both sides himself. Each side is bound before it sees the other's part, so the numbers
        are independent of each other: equal only by chance."""
        same = 0
        for _ in range(40):
            link, false_link = new_link(), new_link()
            link.pairing, false_link.pairing = devlink.Pairing(), devlink.Pairing()
            owner, attacker = Console(false_link), Console(link)
            self.assertEqual((owner.start(), attacker.start()), (0, 0))
            self.assertEqual(owner.number, owner.peer.number)
            same += owner.number == attacker.peer.number
        self.assertEqual(same, 0)

    def test_only_while_pairing_and_one_at_a_time(self):
        clock = Clock()
        link = new_link(clock=clock)
        self.assertEqual(Console(link).start(), devlink.NO_PAIRING)
        link.pairing = devlink.Pairing(clock)
        first = Console(link)
        self.assertEqual(first.start(), 0)
        self.assertEqual(Console(link).start(), devlink.BUSY)
        first.peer.close()
        clock.now = devlink.PAIR_SECONDS + 1
        self.assertEqual(Console(link).start(), devlink.NO_PAIRING)
        link.pairing = devlink.Pairing(clock)
        for _ in range(devlink.PAIR_TRIES):
            c = Console(link)
            self.assertEqual(c.start(), 0)
            c.peer.close()
        self.assertEqual(Console(link).start(), devlink.NO_PAIRING)

    def test_changed_or_forgotten_key(self):
        link, c = paired()
        self.assertEqual(Console(link).join(b"x" * 32), devlink.UNKNOWN)
        d = Console(link)
        ch = d.hello(c.long_term)
        with self.assertRaises(devlink.Refused):
            d.peer.feed(devlink.derive(b"x" * 32, b"console", d.first, ch))
        other = devlink.Keys(link.logs)         # "forget" in another process
        other.keys = {}
        other.save()
        self.assertEqual(Console(link).join(c.long_term), devlink.UNKNOWN)

    def test_damaged_key_file(self):
        link, c = paired()
        for text in ("", "[]", "{", '{"a": 1}', '{"%s": "zz"}' % ("0" * 32)):
            link.keys.path.write_text(text)
            self.assertEqual(Console(link).join(c.long_term), devlink.UNKNOWN)

    def test_recorded_handshake_is_useless(self):
        link, c = paired()
        first = Console(link)
        ch = first.hello(c.long_term)
        proof = devlink.derive(c.long_term, b"console", first.first, ch)
        first.peer.feed(proof)
        self.assertTrue(first.peer.ready())
        replayed = devlink.Peer(link)
        replayed.feed(first.first)
        with self.assertRaises(devlink.Refused):
            replayed.feed(proof)

    def test_nothing_recognisable_on_the_air(self):
        """Two connections of one console have nothing in common that others could follow."""
        link, c = paired()
        a, b = Console(link), Console(link)
        a.join(c.long_term), b.join(c.long_term)
        self.assertNotEqual(a.first[8:24], b.first[8:24])
        self.assertNotIn(bytes.fromhex(c.cid), a.first + b.first)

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

    def test_searches(self):
        clock = Clock()
        link = new_link(clock=clock)
        f = devlink.Finder(link)
        self.assertIsNone(f.answer(search(1), 5))
        link.pairing = devlink.Pairing(clock)
        ask = search(1)
        self.assertEqual(f.answer(ask, 5), devlink.HERE + b"\1\0\5\0" + ask[8:24] + bytes(16))
        link, c = paired(clock=clock)
        f = devlink.Finder(link)
        ask = search(2, c.long_term)
        reply = f.answer(ask, 5)
        self.assertEqual(reply[4:8], b"\2\0\5\0")
        self.assertEqual(reply[24:], devlink.mac(c.long_term, b"here", reply[:24])[:16])
        self.assertEqual(f.answer(search(2, b"x" * 32), 5)[4], devlink.STRANGER)
        for bad in (b"", ask[:-1], ask + b"\0", b"KDL2" + ask[4:], ask[:4] + b"\3" + ask[5:], ask[:5] + b"\1" + ask[6:]):
            self.assertIsNone(f.answer(bad, 5))
        clock.now = 7
        self.assertEqual(sum(f.answer(ask, 5) is not None for _ in range(100)), devlink.ANSWERS_PER_SECOND)

    def test_never_listens_everywhere(self):
        for bad in ("0.0.0.0", "8.8.8.8"):
            with self.assertRaises(SystemExit):
                devlink.main(["run", "--bind", bad])

    def test_networks_of_both_systems(self):
        mac = ("lo0: flags=1\n\tinet 127.0.0.1 netmask 0xff000000\nen0: flags=1\n\tinet6 fe80::1\n"
               "\tinet 192.168.7.5 netmask 0xffffff00 broadcast 192.168.7.255\nutun3: flags=1\n\tinet 10.0.0.1 --> 10.0.0.2 netmask 0xff000000\n")
        linux = ("1: lo    inet 127.0.0.1/8 scope host lo\\  valid\n2: wlan0    inet 192.168.7.5/24 brd 192.168.7.255 scope global wlan0\n"
                 "3: docker0    inet 172.17.0.1/16 brd 172.17.255.255 scope global docker0\n")
        for text, name in ((mac, "en0"), (linux, "wlan0")):
            self.assertEqual([(n, str(i)) for n, i in devlink.parse_networks(text)], [(name, "192.168.7.5/24")])


class Files(unittest.TestCase):
    def outside(self, link, c):
        """Everything that exists, apart from the console's folder and the key file."""
        top = link.logs.parent
        ok = (link.logs / ("console-" + c.cid[:8]), link.logs / ".devlink")
        return [p for p in top.rglob("*") if p != link.logs and p not in ok and not any(o in p.parents for o in ok)]

    def test_hostile_names(self):
        for name in ("../../evil.kdg", "/tmp/x.kdg", "00007-game-0badcafe.kdg/..", "00007-game-0badcafe.kdg\0", "",
                     "00007-game-0BADCAFE.kdg", "00007-evil-0badcafe.kdg", "00007-game-0badcafe.kdg\n", ".devlink"):
            link, c = paired()
            with self.assertRaises(devlink.Refused, msg=name):
                c.offer(100, name, 7)
            self.assertEqual(self.outside(link, c), [])

    def test_sizes(self):
        for size in (0, devlink.MAX_FILE + 1, 0xFFFFFFFF):
            link, c = paired()
            self.assertEqual(c.offer(size), [(devlink.RESULT, struct.pack("<IB", 7, 2))])
            self.assertEqual(self.outside(link, c), [])
            c.send(devlink.DATA, struct.pack("<II", 7, 0) + b"x")       # changes nothing
            self.assertEqual(list(link.logs.glob("console-*/*")), [])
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
        d.join(c.long_term)
        self.assertEqual(d.offer(len(content)), [(devlink.WANT, struct.pack("<II", 7, 16384))])
        d.send(devlink.DATA, struct.pack("<II", 7, 16384) + content[16384:32768])
        d.send(devlink.DATA, struct.pack("<II", 7, 32768) + content[32768:])
        self.assertEqual(d.finish(content), [(devlink.RESULT, struct.pack("<IB", 7, 1))])
        path = link.logs / ("console-" + c.cid[:8]) / NAME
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
            self.assertEqual(self.outside(link, c), [])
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
        live = next((link.logs / ("console-" + c.cid[:8])).glob("live-*.kdg"))
        self.assertEqual(len(diag.load(live).events), 1)

    def test_speed_test_text(self):
        link, c = paired()
        for _ in range(2):
            c.send(devlink.TEXT, b"8 frames: 12.5 ms\n\x1b[2Jdone\xff\n")
        found = list((link.logs / ("console-" + c.cid[:8])).glob("speedtest-*.txt"))
        self.assertEqual(len(found), 1)
        self.assertTrue(found[0].read_bytes().startswith(b"8 frames: 12.5 ms\n"))
        self.assertNotIn(b"\x1b", found[0].read_bytes())
        for bad in (b"", bytes(devlink.MAX_TEXT + 1)):
            _, c = paired()
            with self.assertRaises(devlink.Refused):
                c.send(devlink.TEXT, bad)


class Proxy:
    """A bad connection. cuts: bytes until each connection breaks. change(data, to_console, count) may alter,
    repeat or swallow what passes."""

    def __init__(self, target, cuts=(), change=None):
        self.target, self.cuts, self.broken, self.change = target, list(cuts), 0, change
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
            alive, count = True, 0
            while alive:
                for x, y in ((a, b), (b, a)):
                    try:
                        data = x.recv(4096)
                        if not data:
                            alive = False
                            break
                        if self.change:
                            data = self.change(data, x is b, count)
                            count += 1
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


class Udp:
    """A stranger who answers searches: reply(ask) returns the datagrams to send."""

    def __init__(self, reply):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("127.0.0.1", 0))
        self.port, self.reply, self.asked = self.sock.getsockname()[1], reply, 0
        threading.Thread(target=self.loop, daemon=True).start()

    def loop(self):
        while True:
            try:
                ask, who = self.sock.recvfrom(100)
                self.asked += 1
                for d in self.reply(ask):
                    self.sock.sendto(d, who)
            except OSError:
                return

    def close(self):
        self.sock.close()


class Computer:
    """The real server on loopback, in a thread."""

    def __init__(self, clock=time.monotonic):
        self.link = new_link(clock=clock)
        self.server = devlink.Server(self.link, "127.0.0.1", 0, LOOPBACK)
        self.udp_port, self.stop = self.server.port, False
        self.thread = threading.Thread(target=self.loop)
        self.thread.start()

    def loop(self):
        while not self.stop:
            self.server.step(0.02)

    def close(self):
        if not self.stop:
            self.stop = True
            self.thread.join()
            self.server.close()

    def numbers(self):
        return ["".join(s.split()[:2]) for s in self.link.said if "Press A" in s]


@util.real_time
class WithProgram(unittest.TestCase):
    """The C library against the real server, over loopback."""

    def setUp(self):
        util.build()
        self.computer = Computer()
        self.addCleanup(self.computer.close)
        self.link, self.server = self.computer.link, self.computer.server
        self.dir = util.folder() / "diag"
        self.dir.mkdir()

    def console(self, seconds, answer="yes", mode="normal", ports=None):
        env = dict(os.environ, DIAG_TEST_PORTS=",".join(map(str, ports or [self.computer.udp_port])))
        p = subprocess.run([str(util.PROGRAM.with_name("test_asan")), "link", str(self.dir), str(seconds), answer, mode],
                           capture_output=True, text=True, timeout=90, env=env)
        self.assertEqual(p.returncode, 0, p.stderr[-2000:])
        self.assertLess(int(p.stdout.split("stopped in ")[1].split()[0]), 500)
        return p.stdout

    def through(self, *args):
        proxy = Proxy(self.computer.udp_port, *args)
        self.addCleanup(proxy.close)
        self.server.port = proxy.port       # searches are answered with this one
        return proxy

    def stranger(self, reply):
        u = Udp(reply)
        self.addCleanup(u.close)
        return u

    def pair(self):
        self.link.pairing = devlink.Pairing()
        out = self.console(3, mode="no-report")
        self.assertIn("link 4", out)
        self.link.said.clear()
        return out

    def numbers(self, out):
        return [x.split()[1] for x in out.split("\n") if x.startswith("number")]

    def test_pairing_once(self):
        (self.dir.parent / "speedtest.txt").write_text("8 frames fit\n")
        self.link.pairing = devlink.Pairing()
        out = self.console(3, mode="no-report")
        self.assertIn("link 4", out)
        self.assertEqual(len(self.numbers(out)), 1)
        self.assertEqual(self.numbers(out), self.computer.numbers())
        self.assertIsNone(self.link.pairing)
        self.assertEqual((self.dir / "link.key").stat().st_mode & 0o777, 0o600)
        out = self.console(3, answer="silent")
        self.assertIn("link 4", out)
        self.assertEqual(self.numbers(out), [])
        self.assertEqual(len(self.link.keys.keys), 1)
        self.assertEqual([p.read_text() for p in self.link.logs.glob("console-*/speedtest-*.txt")], ["8 frames fit\n"])
        self.assertEqual(len(self.link.files), 1)

    def test_every_speed_test_result(self):
        names = {"speedtest.txt": "New\n", "speedtest-old.txt": "as an Old one\n", "speedtest-old3ds.txt": "on an Old one\n", "speedtest-x.txt": "none\n"}
        for name, text in names.items():
            (self.dir.parent / name).write_text(text)
        kept = lambda: sorted(p.read_text() for p in self.link.logs.glob("console-*/speedtest-*.txt"))
        self.pair()
        self.assertEqual(kept(), ["New\n", "as an Old one\n", "on an Old one\n"])
        (self.dir.parent / "speedtest-old.txt").write_text("as an Old one, again\n") # one new, the others the same
        self.console(3, answer="silent")
        self.assertEqual(kept(), ["New\n", "as an Old one\n", "as an Old one, again\n", "on an Old one\n"])

    def test_not_the_same_number(self):
        self.link.pairing = devlink.Pairing()
        out = self.console(4, answer="no")
        self.assertNotIn("link 4", out)
        self.assertIn("Not paired", out)
        self.assertEqual((len(self.numbers(out)), self.link.keys.keys), (1, {}))
        self.assertFalse((self.dir / "link.key").exists())
        self.assertTrue(any("not confirmed" in s for s in self.link.said))

    def test_nobody_answers_the_question(self):
        self.link.pairing = devlink.Pairing()
        old, devlink.NUMBER_SECONDS = devlink.NUMBER_SECONDS, 1
        try:
            out = self.console(4, answer="silent")
        finally:
            devlink.NUMBER_SECONDS = old
        self.assertIn("Pairing failed", out)
        self.assertEqual(self.link.keys.keys, {})
        self.assertFalse((self.dir / "link.key").exists())

    def test_key_changed_in_between(self):
        """Another public key in either direction: different numbers, and not even a yes helps."""
        for to_console in (True, False):
            def change(data, down, count):
                if down == to_console and len(data) == (72 if down else 64):
                    at = 40 if down else 0
                    return data[:at] + devlink.x25519(os.urandom(32), devlink.BASE) + data[at + 32:]
                return data
            self.link.pairing, self.link.said[:] = devlink.Pairing(), []
            self.through((), change)
            out = self.console(3)
            self.assertNotIn("link 4", out)
            self.assertEqual(self.link.keys.keys, {})
            self.assertFalse((self.dir / "link.key").exists())
            self.assertNotEqual(self.numbers(out), self.computer.numbers())

    def test_closed_pairing(self):
        out = self.console(3)
        self.assertNotIn("number", out)
        self.assertNotIn("link 3", out)

    def test_two_computers(self):
        other = Computer()
        self.addCleanup(other.close)
        ports = [self.computer.udp_port, other.udp_port]
        self.link.pairing, other.link.pairing = devlink.Pairing(), devlink.Pairing()
        out = self.console(4, answer="no", ports=ports)
        self.assertEqual(sorted(self.numbers(out)), sorted(self.computer.numbers() + other.numbers()))
        self.assertEqual(len(self.numbers(out)), 2)
        self.link.pairing = other.link.pairing = None
        self.pair()
        out = self.console(2, answer="silent", ports=ports[::-1])
        self.assertIn("link 4", out)
        self.assertNotIn("link 5", out)
        self.assertEqual(other.link.keys.keys, {})

    def test_changed_and_forgotten_keys(self):
        self.pair()
        keys = dict(self.link.keys.keys)
        for new in ({c: b"x" * 32 for c in keys}, {}):
            self.link.keys.keys = new
            self.link.keys.save()
            out = self.console(2)
            self.assertIn("link 5 The computer doesn't know this console. Forget it here and pair again.", out)
            self.assertNotIn("link 4", out)
        self.assertTrue((self.dir / "link.key").exists())       # a stranger's answer deletes nothing
        self.link.pairing = devlink.Pairing()
        out = self.console(6, mode="forget")
        self.assertIn("link 4", out)
        self.assertEqual(len(self.numbers(out)), 1)

    def test_forgotten_on_the_console(self):
        self.pair()
        for text in (None, "", "link=2\nkey=zz\n", "address=127.0.0.1\nid=00\nkey=" + "0" * 64 + "\n", "x" * 5000):
            (self.dir / "link.key").unlink()
            if text is not None:
                (self.dir / "link.key").write_text(text)
            self.link.pairing = devlink.Pairing()
            self.assertEqual(len(self.numbers(self.console(2, mode="no-report"))), 1)

    def test_changed_address(self):
        self.pair()
        before = (self.dir / "link.key").read_text()
        moved = Computer()
        self.addCleanup(moved.close)
        moved.link.keys = self.link.keys
        self.computer.close()
        self.assertIn("link 4", self.console(2, answer="silent", ports=[moved.udp_port]))
        self.assertNotEqual((self.dir / "link.key").read_text(), before)

    def test_bad_answers_to_a_search(self):
        """Lost, repeated, damaged, late, false and foreign answers before the right one."""
        finder = devlink.Finder(self.link)
        asked = []

        def reply(ask):
            asked.append(ask)
            if len(asked) % 3:
                return []                                       # lost
            good = finder.answer(ask, self.server.port)
            if not good:
                return []
            flood = [good[:i] + bytes([good[i] ^ 1]) + good[i + 1:] for i in (0, 4, 8, 23)]
            flood += [b"", good[:-1], good + b"\0", os.urandom(40), good[:6] + b"\0\0" + good[8:], ask, asked[-3]]
            if ask[4] == 2:
                flood.append(good[:24] + os.urandom(16))
            return flood + [good, good, good]
        u = self.stranger(reply)
        self.link.pairing = devlink.Pairing()
        out = self.console(4, ports=[u.port])
        self.assertIn("link 4", out)
        self.assertEqual(len(self.numbers(out)), 1)
        self.assertIn("link 4", self.console(3, answer="silent", ports=[u.port]))

    def test_flood_of_answers(self):
        u = self.stranger(lambda ask: [devlink.HERE + b"\1\0" + os.urandom(2) + ask[8:24] + bytes(16) for _ in range(300)])
        self.link.pairing = devlink.Pairing()
        self.console(5, ports=[u.port])

    def test_silent_slow_and_false_computers(self):
        """They answer the search, but then say nothing, too little, too slowly or nonsense."""
        for what in ("nothing", "drip", "noise", "refuse", "zero key", "close"):
            s = socket.create_server(("127.0.0.1", 0))

            def serve(sock=s, kind=what):
                while True:
                    try:
                        c, _ = sock.accept()
                        if kind == "drip":
                            for b in devlink.MAGIC + bytes(68):
                                c.sendall(bytes([b]))
                                time.sleep(0.2)
                        elif kind != "nothing":
                            c.sendall({"noise": os.urandom(500), "refuse": devlink.MAGIC + b"\3\0\0\0", "close": b"",
                                       "zero key": devlink.MAGIC + bytes(68)}[kind])
                        if kind == "close":
                            c.close()
                        else:
                            c.settimeout(20)
                            while c.recv(100):
                                pass
                    except OSError:
                        if sock.fileno() < 0:
                            return
            threading.Thread(target=serve, daemon=True).start()
            port = s.getsockname()[1]
            u = self.stranger(lambda ask, p=port: [devlink.HERE + b"\1\0" + struct.pack("<H", p) + ask[8:24] + bytes(16)])
            out = self.console(3, ports=[u.port])
            s.close()
            self.assertIn("link 3", out, what)
            self.assertNotIn("number", out, what)
            self.assertNotIn("link 4", out, what)

    def test_transfer_over_a_breaking_connection(self):
        self.pair()
        proxy = self.through([60000, 70000, 50000, 65000])
        self.console(12)
        self.assertGreaterEqual(proxy.broken, 3)
        self.check_report()

    def test_empty_file_does_not_block_the_others(self):
        """A power cut right after a file was made leaves it without a byte."""
        self.pair()
        for ext in (".kdg", ".run"):
            (self.dir / ("00001-game-0badcafe" + ext)).touch()
        self.console(12)
        self.check_report()
        self.assertTrue((self.dir / "00001-game-0badcafe.snt").exists())

    def check_report(self):
        got = {p.name: p for p in self.link.files}
        path = next(p for p in got.values() if diag.load(p).reports)
        there = (self.dir / path.name).read_bytes()
        here = path.read_bytes()
        self.assertEqual(here, there[:len(here)])
        log = diag.load(path)
        self.assertEqual(log.problems, [])
        self.assertEqual(log.reports[0]["reason"], "over the air")
        self.assertIsNotNone(log.find_blob(diag.BLOB_BOTTOM))
        self.assertTrue(any("live check" in s for s in self.link.said))

    def test_damaged_and_repeated_data(self):
        self.pair()
        connections = []

        def change(data, down, count):
            if not count:
                connections.append(0)
            if len(connections) > 3 or count < 12:
                return data
            return (data[:-1] + bytes([data[-1] ^ 1]), data + data, data[1:])[len(connections) - 1]
        self.through((), change)
        self.console(20)
        self.assertGreater(len(connections), 3)
        self.assertGreater(sum("connection closed" in s for s in self.link.said), 1)
        self.check_report()

    def test_vanished_computer(self):
        """It neither answers nor closes: given up after 20 s, and found again when it is back."""
        self.pair()
        gone = []

        def change(data, down, count):
            if count > 6 and not gone:
                gone.append(time.monotonic())
            return b"" if gone and time.monotonic() - gone[0] < 15 else data
        self.through((), change)
        out = self.console(32, answer="silent", mode="no-report")
        self.assertEqual(out.count("link 4"), 2)

    def test_vanished_console(self):
        clock = Clock()
        link = new_link(clock=clock)
        server = devlink.Server(link, "127.0.0.1", 0, LOOPBACK)
        self.addCleanup(server.close)
        for data, seconds in ((b"", devlink.HANDSHAKE_SECONDS), (b"KDL2", devlink.HANDSHAKE_SECONDS)):
            with socket.create_connection(("127.0.0.1", server.port)) as s:
                s.sendall(data)
                for _ in range(5):
                    server.step(0.02)
                self.assertEqual(len(server.conns), 1)
                clock.now += seconds + 1
                server.step(0.02)
                self.assertEqual(len(server.conns), 0)

    def test_online_game_comes_first(self):
        self.pair()
        count = []
        real, self.server.finder.answer = self.server.finder.answer, lambda *a: count.append(1) or real(*a)
        out = self.console(5, mode="online")
        self.assertIn("link 7", out)
        self.assertNotIn("link 4", out)         # during the game; afterwards everything is sent
        path = self.link.files[-1]
        self.assertEqual(diag.load(path).end["reason"], "done")
        self.assertEqual(path.read_bytes(), (self.dir / path.name).read_bytes())
        self.assertTrue((self.dir / path.name).with_suffix(".snt").exists())
        self.assertFalse(any("live check" in s for s in self.link.said))

        self.link.said.clear()
        out = self.console(5, mode="online-too")
        self.assertIn("link 4", out)
        self.assertTrue(any("live check" in s for s in self.link.said))
        self.assertEqual(diag.load(self.link.files[-1]).end["reason"], "done")

    def test_online_game_without_a_report(self):
        """Every online game is sent as a whole, a game of one player only with a report."""
        self.pair()
        self.assertEqual(self.link.files, [])
        self.console(3, mode="online-quiet")
        self.assertEqual(len(self.link.files), 1)
        path = self.link.files[0]
        self.assertEqual({s.free_kb for s in diag.load(path).sys}, {12345})     # as the app said it
        self.assertEqual((diag.load(path).reports, diag.load(path).end["reason"]), ([], "done"))
        self.assertEqual(path.read_bytes(), (self.dir / path.name).read_bytes())

    def test_hostile_computer(self):
        """One that knows the key but sends nonsense must not disturb the console program (ASan)."""
        self.pair()
        before = {p.name for p in self.dir.parent.rglob("*")}
        r = random.Random(4)
        original = devlink.Peer.message
        sent = []

        def message(peer, typ, b):
            original(peer, typ, b)
            for _ in range(5):
                t = r.choice((0, 16, 17, 17, 18, 18, 19, 20, 21, 40))
                body = bytes(r.randrange(256) for _ in range(r.choice((0, 1, 4, 5, 8, 54, 60, 101, 3000))))
                if t in (17, 18) and r.random() < 0.7:
                    body = struct.pack("<I", r.randrange(1, 5)) + struct.pack("<I", r.getrandbits(32))[:4 if t == 17 else 1]
                sent.append(t)
                peer.send(t, body)
        devlink.Peer.message = message
        try:
            self.console(8)
        finally:
            devlink.Peer.message = original
        self.assertGreater(len(sent), 20)
        new = {p.name for p in self.dir.parent.rglob("*")} - before
        self.assertTrue(all(n.endswith((".kdg", ".rep", ".snt", ".run")) for n in new), new)

    def test_absent_computer_changes_nothing(self):
        self.pair()
        self.computer.close()
        out = self.console(2)
        self.assertNotIn("link 4", out)
        self.assertNotIn("link 5", out)
        self.assertEqual(len(list(self.dir.glob("*.rep"))), 1)


if __name__ == "__main__":
    unittest.main()
