"""katam_direct.py: two homes behind strict routers, a real server and a real client."""
import os
import socket
import struct
import subprocess
import sys
import threading
import time
import unittest

from helpers import SERVER_DIR, Server

import katam_direct as kd


def udp():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 0))
    s.setblocking(False)
    return s


class Router:
    """The outside socket of a home. Lets a packet in only from an address that was sent to before.
    new_ports: another outside port for every destination."""

    def __init__(self, new_ports=False):
        self.new_ports, self.main, self.ways, self.inner = new_ports, udp(), {}, udp()
        self.blocked, self.running = 0, True
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def fileno(self):
        return self.inner.fileno()

    def sendto(self, data, addr):
        if addr not in self.ways:
            self.ways[addr] = udp() if self.new_ports else self.main
        self.ways[addr].sendto(data, addr)

    def recvfrom(self, size):
        data = self.inner.recvfrom(size + 6)[0]
        return data[6:], (socket.inet_ntoa(data[:4]), struct.unpack("!H", data[4:6])[0])

    def run(self):
        import select
        door = udp()
        while self.running:
            ways = dict(self.ways)
            for sock in select.select(list(set(ways.values()) | {self.main}), [], [], 0.02)[0]:
                try:
                    data, addr = sock.recvfrom(2048)
                except OSError:
                    continue
                if ways.get(addr) is not sock:
                    self.blocked += 1
                    continue
                door.sendto(socket.inet_aton(addr[0]) + struct.pack("!H", addr[1]) + data, self.inner.getsockname())
        for s in {door, self.main, self.inner, *self.ways.values()}:
            s.close()


class Stun(threading.Thread):
    def __init__(self):
        super().__init__(daemon=True)
        self.sock, self.running = udp(), True
        self.address = self.sock.getsockname()
        self.sock.settimeout(0.1)
        self.start()

    def run(self):
        while self.running:
            try:
                data, (ip, port) = self.sock.recvfrom(100)
            except OSError:
                continue
            number = struct.unpack("!I", socket.inet_aton(ip))[0] ^ kd.COOKIE
            body = struct.pack("!HHBBHI", 0x20, 8, 0, 1, port ^ (kd.COOKIE >> 16), number)
            self.sock.sendto(struct.pack("!HHI", 0x101, len(body), kd.COOKIE) + data[8:20] + body, (ip, port))


class Home:
    """One side of the connection, running in a thread."""

    def __init__(self, server, stun, new_ports=False):
        self.router, self.game, self.said = Router(new_ports), udp(), []
        self.link = kd.Direct(self.router, self.game, server, [s.address for s in stun], self.said.append)
        self.paste, self.running = [], True
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def run(self):
        while self.running:
            self.link.step(0.01)
            while self.paste:
                self.link.set_peer(self.paste.pop())

    def code(self):
        return kd.make_code(*self.link.address, self.link.token)

    def stop(self):
        self.running = False
        self.thread.join()
        self.router.running = False
        self.router.thread.join()
        self.game.close()


def wait(condition, seconds=5.0):
    end = time.monotonic() + seconds
    while not condition() and time.monotonic() < end:
        time.sleep(0.01)
    return condition()


class Codes(unittest.TestCase):
    def test_round_trip_and_typos(self):
        code = kd.make_code("203.0.113.7", 26059, b"abc")
        self.assertEqual(len(code), 16)
        self.assertEqual(kd.read_code(" %s\n" % code.lower()), (("203.0.113.7", 26059), b"abc"))
        for bad in ("", "hello", code[:-1], code + "A", code[1] + code[0] + code[2:], "203.0.113.7", "\u00e4" * 16):
            self.assertIsNone(kd.read_code(bad), bad)


class TwoHomes(unittest.TestCase):
    def setUp(self):
        self.server = Server()
        self.stun = [Stun(), Stun()]
        self.homes = []

    def tearDown(self):
        for home in self.homes:
            home.stop()
        for s in self.stun:
            s.running = False
            s.join()
            s.sock.close()
        self.server.stop()

    def pair(self, host_new=False, join_new=False):
        self.homes = [Home(("127.0.0.1", self.server.port), self.stun, host_new), Home(None, self.stun, join_new)]
        for home in self.homes:
            self.assertTrue(wait(lambda: home.link.address), "no outside address")
        return self.homes

    def connect(self, *kinds, late=0.0):
        host, join = self.pair(*kinds)
        host.paste.append(join.code())
        time.sleep(late)
        join.paste.append(host.code())
        return host, join, wait(lambda: host.link.connected and join.link.connected)

    def check(self, join):
        r = subprocess.run([sys.executable, "-B", os.path.join(SERVER_DIR, "katam_check.py"),
                            "127.0.0.1:%d" % join.game.getsockname()[1], "--seconds", "3"],
                           timeout=60, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True)
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertIn("Loss           0%", r.stdout)
        self.assertIn("Large packets  arrive", r.stdout)

    def test_two_strict_routers(self):
        host, join, ok = self.connect(late=1.0)
        self.assertTrue(ok, host.said + join.said)
        self.assertGreater(host.router.blocked + join.router.blocked, 0)     # it was needed
        self.check(join)

    def test_without_the_other_code_nothing_gets_in(self):
        host, join = self.pair()
        join.paste.append(host.code())
        self.assertFalse(wait(lambda: host.link.connected or join.link.connected, 1.5))

    def test_strangers_are_ignored(self):
        host, join, ok = self.connect()
        self.assertTrue(ok)
        peer, stranger = host.link.peer, ("127.0.0.1", 9)
        for data in (b"", b"KDIR", b"KDIR\x01abc", b"KDIR\x02\0\0\0", b"\x01\x01" + bytes(30), os.urandom(200), b"KAMP" + bytes(200)):
            host.link.from_outside(data, stranger)
        self.assertEqual(host.link.peer, peer)
        self.assertTrue(host.link.connected)

    def test_wrong_codes_are_explained(self):
        host, join = self.pair()
        host.link.set_peer("nonsense")
        host.link.set_peer(host.code())
        self.assertIn("not a complete code", host.said[-2])
        self.assertIn("your own code", host.said[-1])
        self.assertIsNone(host.link.peer)

    def test_new_ports_on_both_sides_is_noticed(self):
        host, join, ok = self.connect(True, True)
        self.assertFalse(ok)
        self.assertTrue(any("new port for every destination" in s for s in host.said))


if __name__ == "__main__":
    unittest.main()
