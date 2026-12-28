"""Players in different homes: the real server program behind simulated routers.

    python3 -m unittest discover -s server/tests -p test_internet.py
    python3 server/tests/test_internet.py <scenario>        one scenario, with details

Each scenario runs in its own process, several at a time.
"""
import json
import os
import random
import re
import select
import signal
import socket
import subprocess
import sys
import time
import traceback
import unittest
from concurrent.futures import ThreadPoolExecutor

from helpers import *
from helpers import SERVER_DIR, Server, udp_socket
from igdsim import FakeRouter
from natsim import KINDS, Internet, Router

CHECK = os.path.join(SERVER_DIR, "katam_check.py")
PROJECT = os.path.dirname(SERVER_DIR)
BOT = os.path.join(PROJECT, "build", "net", "bot")
AT_ONCE = 9
LONGEST = ("c-leaving", "check-during-a-game", "four-homes", "host-plays-too")     # start first
HOST = "203.0.113.1"            # the host's public address
PORT = 27885
SCENARIOS = {}


def scenario(title, must_work, needs_bot=False):
    def add(function):
        name = function.__name__.replace("_", "-")
        SCENARIOS[name] = (title, must_work, needs_bot, function)
        return function
    return add


class World:
    """The host's home with the server in it, and players elsewhere."""

    def __init__(self, players, seed=1, port=PORT, server_args=(), start=True, **host):
        self.net = Internet()
        self.players = players
        self.rng = random.Random(seed)
        self.save = bytes(self.rng.getrandbits(8) for _ in range(9000))
        self.server = Server(*server_args)
        self.port = port or self.server.port
        host.setdefault("forwards", {self.port: self.server.port})
        self.host = Router(self.net, HOST, **host)
        self.public = (HOST, self.port)
        self.homes = self.strays = 0
        self.clients, self.socks, self.targets, self.from_wan = [], [], [], []

    def close(self):
        self.server.stop()
        for s in self.socks:
            s.close()
        self.net.close()

    def home(self, kind="port", behind=None, **options):
        self.homes += 1
        ip = ("10.99.0.%d" if behind else "198.51.100.%d") % self.homes
        return Router(self.net, ip, kind, behind, seed=self.rng.random(), **options)

    def player(self, router=None):
        """A simulated client behind the router, or on the host's own network."""
        port = router.gateway(self.public) if router else self.server.port
        sock = udp_socket()
        target = ("127.0.0.1", port)

        def send(data):
            try:
                sock.sendto(data, target)
            except OSError:
                pass
        self.socks.append(sock)
        self.targets.append(target)
        self.from_wan.append(router is not None)
        self.clients.append(SimClient(len(self.clients), send, self.save, self.players))
        return self.clients[-1]

    def run(self, done, limit, what):
        end = time.monotonic() + limit
        frame = [time.monotonic() + 0.004 * i for i in range(len(self.clients))]
        while not done():
            now = time.monotonic()
            if now > end:
                raise AssertionError("%s took more than %d s. Server: %s Router: %s"
                                     % (what, limit, self.server.text(), dict(self.host.count)))
            for s in select.select(self.socks, [], [], 0.001)[0]:
                i = self.socks.index(s)
                try:
                    data, sender = s.recvfrom(2048)
                except OSError:
                    continue
                # The system can give a socket a port that another program still sends to.
                if sender[1] not in self.net.names and sender[1] != self.server.port:
                    self.strays += 1
                    continue
                assert sender == self.targets[i], (
                    "a packet from an address never contacted: %s, not %s; type %d, %d bytes"
                    % (sender, self.targets[i], data[5] if len(data) > 5 else -1, len(data)))
                self.clients[i].receive(data)
            for i, c in enumerate(self.clients):
                if now >= frame[i]:
                    frame[i] = max(frame[i] + 1 / 60, now - 0.1)
                    c.step(now)

    def wait(self, seconds):
        end = time.monotonic() + seconds
        self.run(lambda: time.monotonic() >= end, seconds + 5, "waiting")

    def live(self):
        return [c for c in self.clients if not c.silent]

    def begin(self, limit=25):
        self.run(lambda: all(c.start for c in self.live()), limit, "starting")

    def play(self, more=150):
        """Play on, then check that everyone has the same game."""
        live = self.live()
        assert live and not any(c.failed for c in self.clients)
        goal = max(c.frame for c in live) + more
        self.run(lambda: all(c.confirmed() >= goal for c in live), 60, "playing")
        for c in live[1:]:
            assert c.cpu == live[0].cpu, (c.cpu, live[0].cpu)
            assert c.save == live[0].save
            shared = set(c.hashes) & set(live[0].hashes)
            assert len(shared) >= 2, "no checksums to compare"
            for frame in shared:
                assert c.hashes[frame] == live[0].hashes[frame], "the games differ"
        assert "DESYNC" not in self.server.text()

    def end(self, bye=None, silent=None):
        """One player leaves, one vanishes, then the server closes."""
        for player, how in ((bye, SimClient.leave), (silent, None)):
            if player is not None:
                if how:
                    how(player)
                player.silent = True
        gone = [p for p in (bye, silent) if p is not None]
        live = self.live()
        if gone:
            self.run(lambda: all(set(c.cpu) >= {g.slot for g in gone} for c in live), 18,
                     "noticing who left")
            self.play(130)
        self.server.process.send_signal(signal.SIGINT)
        self.run(lambda: all(c.bye == 0 for c in live), 5, "hearing that the server closed")

    def seen_by_server(self):
        """Every outside player must appear at an address of the host's router."""
        real = {s.getsockname()[1] for s, wan in zip(self.socks, self.from_wan) if wan}
        ports = [int(p) for p in re.findall(r"joined from 127\.0\.0\.1:(\d+)",
                                            self.server.text())]
        faces = {s.getsockname()[1]: name for name, s in self.host.faces.items()}
        seen = [faces[p] for p in ports if p in faces]
        assert not real & set(ports), "the server saw a player's own socket"
        assert len(seen) == sum(self.from_wan), (ports, faces)
        return seen

    def stalls(self):
        return "stalls " + "/".join("%d%%" % (100 * c.stalls / max(1, c.stalls + c.frame))
                                    for c in self.clients)

    def cannot_join(self):
        """All outside players must get a clear timeout, and no part of a game."""
        outside = [c for c, wan in zip(self.clients, self.from_wan) if wan]
        begin = time.monotonic()
        self.run(lambda: all(c.failed for c in outside), 8, "giving up")
        took = time.monotonic() - begin
        for c in outside:
            assert (c.failed, c.token, c.lobby, c.start) == ("timed out", None, None, None)
        assert 4.9 < took < 6, took
        assert self.server.text().count("joined") == self.from_wan.count(False)
        return "timed out after %.1f s" % took

    # ---- the C client -----------------------------------------------------

    def bots(self, routers, *args, players=None):
        """Run the C client once per router (None: host's network). Returns outputs."""
        running = []
        for i, router in enumerate(routers):
            port = router.gateway(self.public) if router else self.server.port
            running.append(subprocess.Popen(
                [BOT, "127.0.0.1", str(port), "Bot%d" % i, "--players",
                 str(players or len(routers))] + list(args),
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True))
        out = []
        for p in running:
            try:
                out.append((p.communicate(timeout=50)[0], p.returncode))
            except subprocess.TimeoutExpired:
                p.kill()
                out.append((p.communicate()[0], "stuck"))
        return out


def bots_agree(outputs):
    hashes = set()
    for text, code in outputs:
        assert code == 0, text
        hashes.add(re.search(r"RESULT ok .*hash=(\w+)", text).group(1))
    assert len(hashes) == 1, outputs
    rolled = [re.search(r"stalls (\d+), ([\d.]+) fps", t).groups() for t, _ in outputs]
    return "same hash, stalls %s, fps %s" % ("/".join(r[0] for r in rolled),
                                             "/".join(r[1] for r in rolled))


# ---- what must work -------------------------------------------------------

def host_and_friend(kind, one_way):
    """The host plays at home, one friend is outside. All the delay is on the friend's line."""
    w = World(2)
    w.player()
    w.player(w.home(kind, delay=one_way, jitter=one_way / 8, loss=0.02, duplicate=0.02))
    w.begin()
    w.play(240)
    assert w.seen_by_server()
    w.end()
    return w, w.stalls()


@scenario("friend behind full-cone NAT, 5 ms one way", True)
def full_cone_5ms():
    return host_and_friend("full", 0.005)


@scenario("friend behind address-restricted NAT, 75 ms", True)
def address_restricted_75ms():
    return host_and_friend("address", 0.075)


@scenario("friend behind port-restricted NAT, 150 ms", True)
def port_restricted_150ms():
    return host_and_friend("port", 0.150)


@scenario("friend behind symmetric NAT, 200 ms", True)
def symmetric_200ms():
    return host_and_friend("symmetric", 0.200)


@scenario("4 players in 4 homes, one of each NAT type, 75 ms between players", True)
def four_homes():
    w = World(4)
    for kind in KINDS:
        w.player(w.home(kind, delay=0.0375, jitter=0.01, loss=0.02, duplicate=0.02))
    w.begin()
    w.play()
    assert len(set(w.seen_by_server())) == 4
    w.end(bye=w.clients[1], silent=w.clients[2])
    return w, "BYE, timeout and server close seen; " + w.stalls()


@scenario("host plays at home, 3 friends outside, 75 ms", True)
def host_plays_too():
    w = World(4)
    w.player()
    for kind in KINDS[1:]:
        w.player(w.home(kind, delay=0.075, jitter=0.01, loss=0.02))
    w.begin()
    w.play()
    w.end(bye=w.clients[3], silent=w.clients[1])
    return w, "BYE, timeout and server close seen; " + w.stalls()


@scenario("two players behind the same router", True)
def same_router():
    w = World(3)
    shared = w.home("port", delay=0.04, jitter=0.01, loss=0.02)
    w.player(shared)
    w.player(shared)
    w.player(w.home("symmetric", delay=0.04))
    w.begin()
    w.play()
    ips = [ip for ip, _ in w.seen_by_server()]
    assert len(set(ips)) == 2 and len(ips) == 3, ips
    w.end(bye=w.clients[0])
    return w, "one leaves, the other stays; " + w.stalls()


@scenario("router forgets its mapping, then gets a new public address, mid-game", True)
def mapping_changes():
    w = World(3)
    homes = [w.home(kind, delay=0.04, loss=0.02) for kind in ("port", "symmetric", "full")]
    for home in homes:
        w.player(home)
    w.run(lambda: any(c.chunks for c in w.clients), 20, "the save transfer")
    homes[1].remap()                                # while the save is being sent
    w.begin()
    w.play()
    w.seen_by_server()
    homes[0].remap()
    w.play()
    homes[1].remap("198.51.100.77")
    homes[2].remap("198.51.100.78")
    w.play()
    assert all(c.cpu == {} for c in w.clients), "somebody was dropped"
    assert len(w.host.faces) >= 6, "the server never saw a new address"
    return w, "%d addresses seen for 3 players, nobody dropped" % len(w.host.faces)


@scenario("NAT mappings that expire after 1.5 s without traffic, idle lobby", True)
def short_mappings():
    w = World(3)                    # the third player comes late, so the lobby is idle
    homes = [w.home(kind, timeout=1.5, delay=0.03) for kind in ("port", "symmetric")]
    for home in homes:
        w.player(home)
    w.wait(6)
    assert [len(h.mappings) for h in homes] == [1, 1]
    assert [len(h.outsides) for h in homes] == [1, 1], "a mapping expired in the lobby"
    w.player(w.home("address"))
    w.begin()
    w.play()
    return w, "PINGs kept the mappings open for 6 s"


@scenario("friend behind double NAT, and two friends behind one carrier-grade NAT", True)
def client_behind_two_nats():
    w = World(3)
    outer = w.home("symmetric", delay=0.03, loss=0.01)
    w.player(w.home("port", behind=outer))
    carrier = w.home("symmetric", delay=0.03, loss=0.01)
    w.player(w.home("full", behind=carrier))
    w.player(w.home("symmetric", behind=carrier))
    w.begin()
    w.play()
    assert len({ip for ip, _ in w.seen_by_server()}) == 2
    w.end()
    return w, w.stalls()


@scenario("host behind double NAT with the port forwarded on both routers", True)
def host_double_nat_forwarded():
    w = World(2)
    inner = Router(w.net, "192.168.0.2", behind=w.host, forwards={PORT: w.server.port})
    w.host.forwards[PORT] = inner.outside(PORT).getsockname()[1]
    w.player(w.home("port", delay=0.03))
    w.player(w.home("symmetric", delay=0.03))
    w.begin()
    w.play()
    w.end()
    return w, w.stalls()


@scenario("lines with an MTU of 1280 and 1400 bytes", True)
def small_mtu():
    w = World(2)
    homes = [w.home("port", mtu=1280), w.home("port", mtu=1400)]
    for home in homes:
        w.player(home)
    w.begin()
    w.play()
    assert all(h.count["too large"] == 0 for h in homes)
    largest = max(h.largest for h in homes)
    assert largest == 1054 + 28, largest            # a full SAVE_CHUNK with IP and UDP headers
    assert len(input_body(0, 0, [0] * 64)) + 16 + 28 == 198
    return w, "largest packet %d bytes with headers; largest possible INPUT 198" % largest


@scenario("host uses the public address at home, router supports it (hairpin)", True)
def hairpin():
    w = World(2, hairpin=True)
    w.player(w.host)
    w.player(w.home("port", delay=0.03))
    w.begin()
    w.play()
    w.end()
    return w, w.stalls()


def open_port(way):
    """No rule by hand: the server asks its own router."""
    forwards = {}
    with FakeRouter((way,), forwards=forwards) as router:
        w = World(2, port=None, forwards=forwards,
                  server_args=("--open-port", "--test-router", router.argument()))
        end = time.monotonic() + 15
        while not forwards:
            assert time.monotonic() < end, w.server.text()
            time.sleep(0.02)
        w.player(w.home("port", delay=0.03))
        w.player(w.home("symmetric", delay=0.03))
        w.begin()
        w.play()
        w.end()
        end = time.monotonic() + 8
        while forwards:
            assert time.monotonic() < end, "the port stayed open"
            time.sleep(0.02)
        assert "opened UDP port %d" % w.port in w.server.text()
        return w, "opened, played, closed again"


@scenario("--open-port with PCP", True)
def open_port_pcp():
    return open_port("pcp")


@scenario("--open-port with NAT-PMP", True)
def open_port_nat_pmp():
    return open_port("pmp")


@scenario("--open-port with UPnP", True)
def open_port_upnp():
    return open_port("upnp")


@scenario("katam_check.py from a third home while a game runs", True)
def check_during_a_game():
    w = World(2)
    w.player(w.home("port", delay=0.03))
    w.player(w.home("symmetric", delay=0.03))
    w.begin()
    visitor = w.home("port", delay=0.040, jitter=0.01, loss=0.01)
    check = subprocess.Popen([sys.executable, "-B", CHECK, "127.0.0.1:%d"
                              % visitor.gateway(w.public)],
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             universal_newlines=True)
    w.run(lambda: check.poll() is not None, 25, "the check")
    text = check.communicate()[0]
    assert check.returncode == 0, text
    trip = int(re.search(r"Round trip +(\d+) ms", text).group(1))
    assert 78 <= trip <= 115, text
    assert re.search(r"Large packets +arrive", text), text
    assert "GOOD" in text, text
    w.play()
    assert all(c.cpu == {} and c.lobby.present == 3 for c in w.clients)
    assert w.server.text().count("joined") == 2
    assert w.server.text().count("Connection check") == 1
    w.end()
    return w, "reports %d ms for a real 80 to 100; the game went on" % trip


# ---- what must fail -------------------------------------------------------

@scenario("no port forwarding (then the rule is added, and it works)", False)
def no_forwarding():
    w = World(2, forwards={})
    home = w.home("full")
    w.player(home)
    second = w.home("symmetric")
    w.player(second)
    check = subprocess.Popen([sys.executable, "-B", CHECK, "127.0.0.1:%d"
                              % w.home().gateway(w.public)],
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             universal_newlines=True)
    result = w.cannot_join()
    text = check.communicate(timeout=10)[0]
    assert check.returncode == 1 and "no answer" in text and "doesn't forward" in text, text
    # The packets did reach the host's router, and stopped there.
    assert w.host.count["unsolicited"] > 40 and w.host.count["forwarded"] == 0
    assert w.host.faces == {}, "the router passed something on"
    assert "joined" not in w.server.text() and "check" not in w.server.text()
    # The same homes and the same server, with nothing changed but the rule.
    w.host.forwards[PORT] = w.server.port
    w.clients, w.socks, w.targets, w.from_wan = [], [], [], []
    w.player(home)
    w.player(second)
    w.begin()
    w.play()
    return w, result + "; with the rule added, the same players played"


@scenario("port forwarded to the wrong port of the host", False)
def wrong_inside_port():
    w = World(1)
    with udp_socket() as other_program:
        w.host.forwards[PORT] = other_program.getsockname()[1]
        w.player(w.home("full"))
        result = w.cannot_join()
        other_program.setblocking(False)
        assert len(other_program.recv(2048)) == 128     # that is where they went
    return w, result


@scenario("a different public port forwarded", False)
def wrong_public_port():
    w = World(1)
    w.host.forwards = {PORT + 1: w.server.port}
    w.player(w.home("full"))
    return w, w.cannot_join()


@scenario("host behind carrier-grade NAT, own router forwards", False)
def host_behind_carrier_nat():
    w = World(2, forwards={})       # the carrier's router; nobody can set a rule there
    own = Router(w.net, "100.64.0.9", behind=w.host, forwards={PORT: w.server.port})
    w.player()                      # the host at home is fine
    w.player(w.home("full"))
    result = w.cannot_join()
    assert own.count["forwarded"] == 0 and w.host.count["unsolicited"] > 10
    assert w.clients[0].lobby.present == 1
    return w, result


@scenario("--open-port behind carrier-grade NAT: opens, warns, friend cannot join", False)
def open_port_behind_carrier_nat():
    forwards = {}
    with FakeRouter(("upnp",), public="100.64.0.9", forwards=forwards) as router:
        w = World(1, port=None, forwards={},
                  server_args=("--open-port", "--test-router", router.argument()))
        Router(w.net, "100.64.0.9", behind=w.host, forwards=forwards)
        end = time.monotonic() + 15
        while "CAN'T connect" not in w.server.text():
            assert time.monotonic() < end, w.server.text()
            time.sleep(0.02)
        assert forwards and "shares one public address" in w.server.text()
        w.player(w.home("full"))
        return w, "host was warned; friend " + w.cannot_join()


@scenario("firewall that drops everything, at the host or at the friend", False)
def firewall():
    w = World(2)
    w.player(w.home("full", blocked=True))
    first = w.cannot_join()
    w.clients, w.socks, w.targets, w.from_wan = [], [], [], []
    w.host.blocked = True
    w.player(w.home("full"))
    w.cannot_join()
    assert w.host.count["firewall"] > 10 and w.host.count["forwarded"] == 0
    return w, first + " (both)"


@scenario("host uses the public address at home, router does not support it", False)
def no_hairpin():
    w = World(1)
    w.player(w.host)
    result = w.cannot_join()
    assert w.host.count["no hairpin"] > 10
    return w, result


@scenario("port forwarded, but the server is not running", False)
def server_not_running():
    w = World(1)
    w.server.stop()
    w.player(w.home("full"))
    return w, w.cannot_join()


@scenario("server is killed during the game", False)
def server_killed():
    w = World(2)
    w.player(w.home("port"))
    w.player(w.home("symmetric"))
    w.begin()
    w.play()
    w.server.process.kill()
    w.run(lambda: all(c.failed for c in w.clients), 18, "noticing")
    assert {c.failed for c in w.clients} == {"timed out"}
    return w, "both players timed out"


@scenario("a line that loses packets above 1000 bytes", False)
def tiny_mtu():
    w = World(2)
    w.player(w.home("full"))
    w.player(w.home("full", mtu=1000))
    w.run(lambda: all(c.lobby and c.lobby.state == 1 for c in w.clients), 10, "sending the save")
    w.wait(5)
    assert not any(c.start for c in w.clients), "the game started without the save"
    check = subprocess.run([sys.executable, "-B", CHECK, "127.0.0.1:%d"
                            % w.home(mtu=1000).gateway(w.public), "--seconds", "3"],
                           stdout=subprocess.PIPE, universal_newlines=True, timeout=30)
    assert check.returncode == 1 and "DO NOT ARRIVE" in check.stdout, check.stdout
    return w, "joins, but the save never arrives and the game never starts; check says so"


# ---- the C client ---------------------------------------------------------

@scenario("C client: 4 players, one of each NAT type, 100 ms between players", True, True)
def c_four_homes():
    w = World(4)
    homes = [w.home(k, delay=0.05, jitter=0.01, loss=0.01, duplicate=0.01) for k in KINDS]
    return w, bots_agree(w.bots(homes, "--frames", "400"))


@scenario("C client: host at home, friend behind symmetric NAT at 150 ms", True, True)
def c_host_and_friend():
    w = World(2)
    home = w.home("symmetric", delay=0.15, jitter=0.02, loss=0.02)
    return w, bots_agree(w.bots([None, home], "--frames", "400"))


@scenario("C client: mapping changes twice during the game", True, True)
def c_mapping_changes():
    w = World(2)
    homes = [w.home("port", delay=0.03), w.home("symmetric", delay=0.03)]
    with ThreadPoolExecutor(1) as pool:
        result = pool.submit(w.bots, homes, "--frames", "500")
        end = time.monotonic() + 20
        while "Game started" not in w.server.text():
            assert time.monotonic() < end, w.server.text()
            time.sleep(0.05)
        time.sleep(1.5)
        homes[0].remap()
        time.sleep(1.5)
        homes[1].remap("198.51.100.77")
        text = bots_agree(result.result())
    assert len(w.host.faces) >= 4 and "nothing heard" not in w.server.text()
    return w, text


@scenario("C client: one leaves, one vanishes", True, True)
def c_leaving():
    w = World(4)
    homes = [w.home(k, delay=0.03, loss=0.01) for k in KINDS]
    with ThreadPoolExecutor(3) as pool:
        stay = pool.submit(w.bots, homes[:2], "--frames", "800", players=4)
        quits = pool.submit(w.bots, homes[2:3], "--quit-at", "150", players=4)
        dies = pool.submit(w.bots, homes[3:], "--die-at", "250", players=4)
        text = bots_agree(stay.result())
        assert quits.result()[0][1] == 0 and dies.result()[0][1] == 0
    for output, _ in stay.result():
        assert output.count("is CPU from frame") >= 2, output
    assert "nothing heard" in w.server.text()
    return w, text


@scenario("C client: no port forwarding, and host behind carrier-grade NAT", False, True)
def c_cannot_join():
    w = World(1, forwards={})
    Router(w.net, "100.64.0.9", behind=w.host, forwards={PORT: w.server.port})
    begin = time.monotonic()
    (text, code), = w.bots([w.home("full")])
    took = time.monotonic() - begin
    assert code == 3 and "stopped:" in text, text
    assert "start:" not in text and "lobby:" not in text, text
    assert "joined" not in w.server.text()
    return w, "exit 3 after %.1f s: %s" % (took, re.search(r"stopped: (.*)", text).group(1))


# ---- running them ---------------------------------------------------------

def run_here(name):
    """Run one scenario in this process. Returns (passed, seconds, text)."""
    begin = time.monotonic()
    made = []
    original = World.__init__

    def remember(self, *args, **kw):
        made.append(self)
        original(self, *args, **kw)
    World.__init__ = remember
    try:
        w, text = SCENARIOS[name][3]()
        assert "Traceback" not in w.server.text() and "Internal error" not in w.server.text()
        passed = True
    except Exception:
        passed, text = False, traceback.format_exc()
    for w in made:
        w.close()
    return passed, time.monotonic() - begin, text


def run_in_process(name):
    r = subprocess.run([sys.executable, "-B", os.path.abspath(__file__), name, "--json"],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True,
                       timeout=180)
    try:
        return json.loads(r.stdout.splitlines()[-1])
    except (IndexError, ValueError):
        return False, 0, r.stdout + r.stderr


def bot_is_available():
    """The C client, built by its own Makefile."""
    if not os.path.exists(BOT) and os.path.exists(os.path.join(PROJECT, "net", "Makefile")):
        subprocess.run(["make", "-C", os.path.join(PROJECT, "net"), "bot"],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return os.path.exists(BOT)


class NatModel(unittest.TestCase):
    """The simulated routers themselves, checked against the textbook rules."""

    def setUp(self):
        self.net = Internet()
        self.addCleanup(self.net.close)
        self.a = self.net.host("192.0.2.1", 1000)
        self.a2 = self.net.host("192.0.2.1", 2000)      # same address, other port
        self.b = self.net.host("192.0.2.2", 1000)       # other address

    def receive(self, sock, wait=0.15):
        if not select.select([sock], [], [], wait)[0]:
            return None, None
        data, sender = sock.recvfrom(2048)
        return data, self.net.names.get(sender[1])

    def test_mapping_and_filtering(self):
        # Who may answer: the contacted host, its other port, a stranger.
        expected = {"full": (True, True, True), "address": (True, True, False),
                    "port": (True, False, False), "symmetric": (True, False, False)}
        for i, kind in enumerate(KINDS):
            with self.subTest(kind), udp_socket() as inside:
                router = Router(self.net, "198.51.100.%d" % i, kind)
                inside.sendto(b"out", ("127.0.0.1", router.gateway(("192.0.2.1", 1000))))
                data, seen = self.receive(self.a)
                self.assertEqual((data, seen[0]), (b"out", router.ip))
                got = []
                for host in (self.a, self.a2, self.b):
                    host.sendto(b"in", ("127.0.0.1", self.net.route(seen)))
                    data, sender = self.receive(inside)
                    got.append(data == b"in")
                    if data:
                        self.assertEqual(sender, self.net.names[host.getsockname()[1]])
                self.assertEqual(tuple(got), expected[kind])
                # A second destination: the same public port, except for symmetric NAT.
                inside.sendto(b"out", ("127.0.0.1", router.gateway(("192.0.2.2", 1000))))
                again = self.receive(self.b)[1]
                self.assertEqual(again == seen, kind != "symmetric")

    def test_mappings_expire(self):
        router = Router(self.net, "198.51.100.9", "full", timeout=0.3)
        with udp_socket() as inside:
            target = ("127.0.0.1", router.gateway(("192.0.2.1", 1000)))
            inside.sendto(b"1", target)
            first = self.receive(self.a)[1]
            time.sleep(0.4)
            self.a.sendto(b"late", ("127.0.0.1", self.net.route(first)))
            self.assertIsNone(self.receive(inside)[0])
            inside.sendto(b"2", target)
            self.assertNotEqual(self.receive(self.a)[1], first)

    def test_nothing_enters_uninvited(self):
        router = Router(self.net, "198.51.100.9", "full")
        for port in (1, PORT, 65535):
            self.a.sendto(b"knock", ("127.0.0.1", self.net.route((router.ip, port))))
        time.sleep(0.15)
        self.assertEqual((router.count["unsolicited"], router.faces), (3, {}))

    def test_mtu(self):
        router = Router(self.net, "198.51.100.9", mtu=1280)
        with udp_socket() as inside:
            target = ("127.0.0.1", router.gateway(("192.0.2.1", 1000)))
            inside.sendto(bytes(1253), target)
            inside.sendto(bytes(1252), target)
            self.assertEqual(len(self.receive(self.a)[0]), 1252)
            self.assertIsNone(self.receive(self.a)[0])


class DifferentNetworks(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.bot = bot_is_available()
        names = [n for n, s in SCENARIOS.items() if cls.bot or not s[2]]
        cls.pool = ThreadPoolExecutor(AT_ONCE)
        names.sort(key=lambda n: n not in LONGEST)
        cls.results = {n: cls.pool.submit(run_in_process, n) for n in names}

    @classmethod
    def tearDownClass(cls):
        cls.pool.shutdown()
        lines = ["", "Different networks:"]
        for name, (title, must_work, _, _) in SCENARIOS.items():
            if name in cls.results:
                passed, seconds, text = cls.results[name].result()
                lines.append("  %-4s %-9s %s\n                 %s (%.0f s)" % (
                    "ok" if passed else "FAIL", "works" if must_work else "must fail", title,
                    text if passed else "see above", seconds))
        print("\n".join(lines), flush=True)


def add_test(name):
    title, _, needs_bot, _ = SCENARIOS[name]

    def test(self):
        if needs_bot and not self.bot:
            self.skipTest("the C client is not built")
        passed, _, text = self.results[name].result()
        self.assertTrue(passed, "%s\n%s" % (title, text))
    test.__doc__ = title
    setattr(DifferentNetworks, "test_" + name.replace("-", "_"), test)


for scenario_name in SCENARIOS:
    add_test(scenario_name)


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] in SCENARIOS:
        outcome = run_here(sys.argv[1])
        print(json.dumps(outcome) if "--json" in sys.argv else "%s, %.1f s\n%s" % outcome)
        sys.exit(not outcome[0])
    unittest.main()
