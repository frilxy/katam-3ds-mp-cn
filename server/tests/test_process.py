"""The real program in its own process, over real loopback sockets."""
import os
import pty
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
from igdsim import FakeRouter
from helpers import SCRIPT, Server, ks, scratch_folder, udp_socket


def join(sock, port, nonce=1, **kw):
    """HELLO, WELCOME, and the first packet that makes us a player. Returns the WELCOME."""
    sock.settimeout(2)
    sock.sendto(hello(nonce, **kw), ("127.0.0.1", port))
    welcome = None
    while True:
        p = Packet(sock.recv(2048))
        if p.type == WELCOME and p.nonce == nonce:
            welcome = p
            sock.sendto(pack(PING, p.assigned, p.token, b"join"), ("127.0.0.1", port))
        elif welcome and p.token == welcome.token and p.type == LOBBY:
            return welcome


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
            self.assertIn("forward\nUDP port %d to" % server.port, server.text())
            self.assertEqual(server.stop(how), 0)
            self.assertIn("Server stopped.", server.text())
            self.assertNotIn("Traceback", server.text())

    def test_port_already_in_use(self):
        server = Server()
        try:
            r = self.run_script("--port", str(server.port), "--bind", "127.0.0.1")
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


class Stopping(unittest.TestCase):
    def test_only_the_first_signal_interrupts(self):
        handler = ks.interrupt_once()
        with self.assertRaises(KeyboardInterrupt):
            handler(signal.SIGINT, None)
        for how in (signal.SIGINT, signal.SIGTERM):
            handler(how, None)

    def test_players_are_told_and_exit_is_quick(self):
        for how in (signal.SIGINT, signal.SIGTERM):
            server = Server()
            socks = [udp_socket() for _ in range(4)]
            try:
                for i, s in enumerate(socks):
                    join(s, server.port, i)
                server.process.send_signal(how)
                server.process.send_signal(how)     # an impatient second Ctrl-C
                for s in socks:
                    times = []
                    while len(times) < 3:
                        data = s.recv(2048)
                        if data[5] == BYE:
                            self.assertEqual(Packet(data).reason, 0)
                            times.append(time.monotonic())
                self.assertEqual(server.stop(), 0)
                self.assertNotIn("Traceback", server.text())
            finally:
                for s in socks:
                    s.close()
                server.stop()


    def test_closed_terminal(self):
        server = Server()
        with udp_socket() as s:
            join(s, server.port)
            code = server.stop(signal.SIGHUP)
            self.assertEqual(code, 0)
            while s.recv(2048)[5] != BYE:
                pass

    def test_nohup(self):
        old = signal.signal(signal.SIGHUP, signal.SIG_IGN)          # inherited by the server
        try:
            server = Server()
        finally:
            signal.signal(signal.SIGHUP, old)
        server.process.send_signal(signal.SIGHUP)
        with udp_socket() as s:
            join(s, server.port)
        self.assertEqual(server.stop(), 0)


class Output(unittest.TestCase):
    def test_paused_terminal_does_not_stop_the_game(self):
        """Ctrl-S holds back everything the server prints."""
        master, slave = pty.openpty()
        process = subprocess.Popen(
            [sys.executable, "-B", SCRIPT, "--port", "0", "--bind", "127.0.0.1"],
            stdin=slave, stdout=slave, stderr=slave, start_new_session=True)
        os.close(slave)
        text = bytearray()

        def read():
            try:
                while True:
                    data = os.read(master, 4096)
                    if not data:
                        return
                    text.extend(data)
            except OSError:
                pass
        reader = threading.Thread(target=read, daemon=True)
        reader.start()
        try:
            end = time.monotonic() + 10
            while b"Ctrl-C" not in text and time.monotonic() < end:
                time.sleep(0.02)
            port = int(re.search(rb"UDP port (\d+)", bytes(text)).group(1))
            with udp_socket() as player, udp_socket() as other:
                token = join(player, port).token
                os.write(master, b"\x13")
                time.sleep(0.1)
                for i in range(40):
                    p = join(other, port, 10 + i)
                    other.sendto(pack(BYE, p.assigned, p.token, b"\0"), ("127.0.0.1", port))
                    player.sendto(pack(PING, 0, token, b"%04d" % i), ("127.0.0.1", port))
                    while True:
                        data = player.recv(2048)        # raises after 2 s
                        if data[5] == PONG and data[16:] == b"%04d" % i:
                            break
                begin = time.monotonic()
                process.send_signal(signal.SIGINT)
                process.wait(10)
                self.assertLess(time.monotonic() - begin, 5)
        finally:
            if process.poll() is None:
                process.kill()
            process.wait()
            os.close(master)

    def test_writer(self):
        go, written = threading.Event(), []

        def slow(text, when):
            go.wait(5)
            written.append(text)
        writer = ks.Writer(slow, limit=5)
        begin = time.monotonic()
        for i in range(100):
            writer("line %d" % i)
        self.assertLess(time.monotonic() - begin, 0.5)
        writer.close(patience=0.1)                      # gives up, does not hang
        self.assertEqual(written, [])
        go.set()
        writer.close()
        self.assertEqual(written[0], "line 0")
        self.assertIn(len(written), (6, 7))
        self.assertTrue(any("messages not shown" in x for x in written))

    def test_everything_waiting_is_written_at_the_end(self):
        written = []
        writer = ks.Writer(lambda text, when: written.append(text) or time.sleep(0.001))
        for i in range(300):
            writer("line %d" % i)
        writer.close()
        self.assertEqual(len(written), 300)

    def test_broken_output_is_harmless(self):
        def broken(text, when):
            raise OSError
        writer = ks.Writer(broken)
        writer("a")
        writer("b")
        writer.close()
        self.assertFalse(writer.thread.is_alive())


class PacketInfo(unittest.TestCase):
    """Answering from the address a packet came to."""

    def setUp(self):
        self.sock = udp_socket()
        self.addCleanup(self.sock.close)
        if not ks.ask_for_packet_info(self.sock):
            self.skipTest("not available on this system")
        self.peer = udp_socket()
        self.addCleanup(self.peer.close)
        self.peer.settimeout(2)

    def test_round_trip(self):
        self.peer.sendto(b"hi", self.sock.getsockname())
        data, addr = ks.make_receiver(self.sock, True)()
        self.assertEqual((data, addr), (b"hi", self.peer.getsockname() + (b"\x7f\0\0\1",)))
        ks.make_sender(self.sock)(b"answer", addr)
        self.assertEqual(self.peer.recvfrom(99), (b"answer", self.sock.getsockname()))

    def test_address_that_is_gone(self):
        ks.make_sender(self.sock)(b"x", self.peer.getsockname() + (bytes((192, 0, 2, 1)),))
        self.assertEqual(self.peer.recv(99), b"x")

    def test_answer_comes_from_the_address_that_was_called(self):
        """Linux only: there all of 127.0.0.0/8 is this computer."""
        if not sys.platform.startswith("linux"):
            self.skipTest("this system has only one loopback address")
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server:
            server.bind(("0.0.0.0", 0))
            self.assertTrue(ks.ask_for_packet_info(server))
            self.peer.sendto(b"hi", ("127.0.0.2", server.getsockname()[1]))
            _, addr = ks.make_receiver(server, True)()
            ks.make_sender(server)(b"x", addr)
            self.assertEqual(self.peer.recvfrom(9)[1][0], "127.0.0.2")

    def test_whole_server(self):
        lines, stop = [], []
        relay = ks.Relay(ks.make_sender(self.sock), log=lines.append)
        thread = threading.Thread(target=ks.serve, args=(self.sock, relay), kwargs={
            "stopped": lambda: bool(stop), "packet_info": True})
        thread.start()
        try:
            join(self.peer, self.sock.getsockname()[1])
            self.peer.sendto(hello(9, version=0), self.sock.getsockname())
            while self.peer.recv(2048)[5] != REFUSE:
                pass
        finally:
            stop.append(1)
            thread.join()
        text = "\n".join(map(ks.for_console, lines))
        self.assertIn("joined from 127.0.0.1:%d" % self.peer.getsockname()[1], text)
        self.assertNotIn("error", text)


class Logs(unittest.TestCase):
    def test_log_option(self):
        with scratch_folder() as folder:
            path = os.path.join(folder, "server.log")
            for _ in range(2):                      # the second run appends
                server = Server("--log", path)
                with udp_socket() as s:
                    join(s, server.port, tag=b"Secret")
                server.stop()
                self.assertIn("(Secret) joined from 127.0.0.1:", server.text())
            with open(path) as f:
                lines = f.read().splitlines()
            self.assertEqual([re.sub(r"^\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3} [+-]\d{4}  ", "", x)
                              for x in lines if "started" not in x],
                             ["Player 1 (slot 0) joined", "Server stopped"] * 2)
            self.assertEqual(sum("Server started on UDP port" in x for x in lines), 2)

    def test_size_limit_keeps_the_newest_lines(self):
        with scratch_folder() as folder:
            path = os.path.join(folder, "server.log")
            log = ks.LogFile(path, limit=20000)
            for i in range(3000):
                log.write("line %d" % i)
                self.assertLessEqual(os.path.getsize(path), 20000)
                self.assertEqual(os.path.getsize(path), log.size)
            log.write("x" * 100000)                 # shortened, and still a whole line
            self.assertLess(os.path.getsize(path), 20000)
            log.close()
            log = ks.LogFile(path, limit=20000)     # still accepted as our own file
            log.write("two\nlines")
            log.close()
            with open(path) as f:
                text = f.read()
            self.assertIn("line 2999", text)
            self.assertNotIn("line 1000\n", text)
            self.assertTrue(text.splitlines()[-1].endswith("  lines"))
        self.assertEqual(ks.LOG_FILE_LIMIT, 5000000)

    def test_unusable_files_are_refused_and_left_alone(self):
        with scratch_folder() as folder:
            other = os.path.join(folder, "letter.txt")
            with open(other, "w") as f:
                f.write("Dear friend")
            for path in (other, folder, os.path.join(folder, "missing", "x.log")):
                r = subprocess.run([sys.executable, "-B", SCRIPT, "--port", "0", "--log", path],
                                   timeout=20, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                   universal_newlines=True)
                self.assertEqual(r.returncode, 1)
                self.assertIn("Can't start: the log file", r.stderr)
                self.assertNotIn("Traceback", r.stderr)
            with open(other) as f:
                self.assertEqual(f.read(), "Dear friend")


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
        server = Server()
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
            server.process.send_signal(signal.SIGINT)
            run_until(lambda: all(c.bye == 0 for c in rest), 5)
        finally:
            for s in socks:
                s.close()
            server.stop()
        text = server.text()
        for expected in ("(Sim3) joined", "Game started with 4 players", "nothing heard"):
            self.assertIn(expected, text)
        self.assertNotIn("DESYNC", text)
        self.assertNotIn("error", text)


class Latency(unittest.TestCase):
    SAMPLES = 3000

    def test_forwarding_latency(self):
        """With every option on, and a router that keeps the port helper busy."""
        with scratch_folder() as folder, FakeRouter(("upnp",), twist="http drip") as router:
            self.measure(Server("--log", os.path.join(folder, "x.log"), "--open-port",
                                "--test-router", router.argument()))

    def measure(self, server):
        socks = [udp_socket() for _ in range(4)]
        for s in socks:
            s.settimeout(2)
        target = ("127.0.0.1", server.port)
        try:
            tokens = []
            for i, s in enumerate(socks):
                w = join(s, server.port, i)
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
                    if (data[5] == INPUT and data[6] == 0 and data[41] == frame - first + 1
                            and int.from_bytes(data[20:24], "little") == first):
                        break
                took[reader].append(time.perf_counter() - begin)
                for s in socks:         # keep the other queues empty
                    self.drain(s)
                if frame % 8 == 7:      # the others follow, or the server stops player 1
                    for i in (1, 2, 3):
                        send(i, INPUT, input_body(game_id, frame - 7, [0] * 8))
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
