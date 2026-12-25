"""The real program in its own process, over real loopback sockets."""
import os
import random
import re
import select
import signal
import socket
import statistics
import subprocess
import sys
import threading
import time
import unittest
import zlib

from helpers import *
from helpers import SERVER_DIR, ks

SCRIPT = os.path.join(SERVER_DIR, "katam_server.py")


class Server:
    def __init__(self, *args):
        self.process = subprocess.Popen(
            [sys.executable, "-B", SCRIPT, "--port", "0"] + list(args),
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True)
        self.lines = []
        self.port = None
        for line in self.process.stdout:
            self.lines.append(line)
            found = re.search(r"Listening on UDP port (\d+)", line)
            if found:
                self.port = int(found.group(1))
            if "Ctrl-C" in line:
                break
        self.reader = threading.Thread(target=lambda: self.lines.extend(self.process.stdout))
        self.reader.start()

    def text(self):
        return "".join(self.lines)

    def stop(self, how=signal.SIGINT):
        if self.process.poll() is None:
            self.process.send_signal(how)
        try:
            code = self.process.wait(10)
        except subprocess.TimeoutExpired:
            self.process.kill()
            code = self.process.wait()
        self.reader.join(10)
        self.process.stdout.close()
        return code


def udp_socket():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 0))
    return s


class CommandLine(unittest.TestCase):
    def run_script(self, *args):
        r = subprocess.run([sys.executable, "-B", SCRIPT] + list(args), timeout=20,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           universal_newlines=True)
        self.assertNotIn("Traceback", r.stderr)
        return r

    def test_banner_and_clean_stop(self):
        for how in (signal.SIGINT, signal.SIGTERM):
            server = Server()
            self.assertGreater(server.port, 0)
            self.assertIn("forward one UDP port, %d," % server.port, server.text())
            self.assertEqual(server.stop(how), 0)
            self.assertIn("Server stopped.", server.text())
            self.assertNotIn("Traceback", server.text())

    def test_port_already_in_use(self):
        server = Server()
        try:
            r = self.run_script("--port", str(server.port))
            self.assertEqual(r.returncode, 1)
            self.assertIn("already in use", r.stderr)
        finally:
            server.stop()

    def test_bad_arguments(self):
        for args in (("--port", "70000"), ("--port", "x"), ("--port", "-1"),
                     ("--bind", "example.com"), ("--bind", "1.2.3")):
            self.assertEqual(self.run_script(*args).returncode, 2)
        r = self.run_script("--port", "0", "--bind", "192.0.2.1")
        self.assertEqual(r.returncode, 1)
        self.assertIn("not an address of this computer", r.stderr)

    def test_lan_addresses(self):
        for address in ks.lan_addresses():
            socket.inet_pton(socket.AF_INET, address)
            self.assertFalse(address.startswith("127."))


class InternalErrors(unittest.TestCase):
    def test_a_bug_does_not_stop_the_server(self):
        lines = []
        relay = ks.Relay(None, log=lines.append)

        def broken(*args):
            raise RuntimeError("boom")
        for now in range(3):
            ks.guarded(relay, broken, b"", ("1.1.1.1", 1), now)
        self.assertEqual(sum("boom" in x for x in lines), 3)


class EndToEnd(unittest.TestCase):
    def test_four_players_over_a_bad_link(self):
        """Loss, jitter, duplication and reordering in both directions on real sockets."""
        server = Server("--bind", "127.0.0.1")
        socks = [udp_socket() for _ in range(4)]
        try:
            link = Link(random.Random(11), 0.010, 0.025, 0.05)
            save = bytes(random.Random(4).getrandbits(8) for _ in range(20001))
            target = ("127.0.0.1", server.port)
            clients = [SimClient(
                i, lambda data, s=s: link.push(time.monotonic(), s.sendto, data, target),
                save, 4) for i, s in enumerate(socks)]

            def run_until(done, limit):
                end = time.monotonic() + limit
                next_frame = time.monotonic()
                while not done():
                    now = time.monotonic()
                    self.assertLess(now, end, "took too long; server said: " + server.text())
                    for s in select.select(socks, [], [], 0.001)[0]:
                        link.push(time.monotonic(), clients[socks.index(s)].receive,
                                  s.recv(2048))
                    link.pump(time.monotonic())
                    if now >= next_frame:
                        next_frame += 1 / 60
                        for c in clients:
                            c.step(now)

            run_until(lambda: all(c.start and c.confirmed() >= 240 for c in clients), 60)
            clients[1].leave()
            clients[2].silent = True
            rest = [clients[0], clients[3]]
            run_until(lambda: all(len(c.cpu) == 2 for c in rest), 20)
            goal = max(c.frame for c in rest) + 120
            run_until(lambda: all(c.confirmed() >= goal for c in rest), 30)
            self.assertEqual(rest[0].cpu, rest[1].cpu)
            shared = set(rest[0].hashes) & set(rest[1].hashes)
            self.assertGreater(len(shared), 4)
            for frame in shared:
                self.assertEqual(rest[0].hashes[frame], rest[1].hashes[frame])
            leader = next(c for c in clients if c.slot == 0)
            self.assertEqual({c.save for c in clients}, {leader.own_save})
        finally:
            for s in socks:
                s.close()
            server.stop()
        text = server.text()
        for expected in ("(Sim3) joined", "Game started with 4 players", "timed out"):
            self.assertIn(expected, text)
        self.assertNotIn("DESYNC", text)
        self.assertNotIn("error", text)


class Latency(unittest.TestCase):
    SAMPLES = 3000

    def test_forwarding_latency(self):
        server = Server("--bind", "127.0.0.1")
        socks = [udp_socket() for _ in range(4)]
        for s in socks:
            s.settimeout(2)
        target = ("127.0.0.1", server.port)
        try:
            tokens = []
            for i, s in enumerate(socks):
                s.sendto(hello(i), target)
                w = self.wait(s, WELCOME)
                self.assertEqual(w.assigned, i)
                tokens.append(w.token)

            def send(i, kind, body):
                socks[i].sendto(pack(kind, i, tokens[i], body), target)
            save = b"s" * 100
            send(0, START_REQ, start_req_body(save))
            send(0, SAVE_CHUNK, chunk_body(save, 0))
            self.wait(socks[0], SAVE_ACK)
            for i in (1, 2, 3):
                send(i, SAVE_ACK, save_ack_body(zlib.crc32(save), 1))
            game_id = self.wait(socks[0], START).game_id
            for i in range(4):
                send(i, START_ACK, struct_u32(game_id))

            rng = random.Random(1)
            took = {1: [], 3: []}       # first and last recipient in the server's loop
            for frame in range(self.SAMPLES):
                first = max(0, frame - 7)
                packet = pack(INPUT, 0, tokens[0], input_body(
                    game_id, first, [f & 0x3FF for f in range(first, frame + 1)]))
                reader = 1 if frame % 2 else 3
                begin = time.perf_counter()
                socks[0].sendto(packet, target)
                while True:
                    data = socks[reader].recv(2048)
                    if data[5] == INPUT and int.from_bytes(data[20:24], "little") == first \
                            and data[41] == frame - first + 1:
                        break
                took[reader].append(time.perf_counter() - begin)
                for s in socks:         # keep the other queues empty
                    self.drain(s)
                if frame % 200 == 0:
                    for i in (1, 2, 3):
                        send(i, PING, bytes(4))
                time.sleep(rng.random() * 0.002)    # land at any point of the server's timers

            direct = []                 # the same hop without a server, for comparison
            for _ in range(self.SAMPLES):
                begin = time.perf_counter()
                socks[0].sendto(packet, socks[1].getsockname())
                socks[1].recv(2048)
                direct.append(time.perf_counter() - begin)
                time.sleep(rng.random() * 0.0005)
        finally:
            for s in socks:
                s.close()
            server.stop()
        both = took[1] + took[3]
        print("\nForwarding latency on loopback, %d packets, 4 players: median %.3f ms, "
              "p99 %.3f ms, max %.3f ms" % ((len(both),) + summary(both)))
        print("  first recipient: median %.3f, p99 %.3f; last recipient: median %.3f, p99 %.3f"
              % (summary(took[1])[:2] + summary(took[3])[:2]))
        print("  without a server: median %.3f ms, p99 %.3f ms" % summary(direct)[:2])
        # Loose limit, so that a busy machine does not fail the test. A 10 ms tick or any
        # batching would push the median past it.
        self.assertLess(statistics.median(both), 0.002)

    def wait(self, sock, kind):
        while True:
            data = sock.recv(2048)
            if data[5] == kind:
                return Packet(data)

    def drain(self, sock):
        sock.setblocking(False)
        try:
            while True:
                sock.recv(2048)
        except BlockingIOError:
            pass
        sock.settimeout(2)


def summary(values):
    values = sorted(1000 * v for v in values)
    return statistics.median(values), values[int(len(values) * 0.99)], values[-1]


def struct_u32(value):
    return value.to_bytes(4, "little")


if __name__ == "__main__":
    unittest.main()
