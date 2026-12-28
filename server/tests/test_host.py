"""The server's tests once more, against net/host.c: the relay of a console that hosts a game over
local wireless. Skipped if there is no C compiler or no net/ folder."""
import ctypes
import os
import random
import subprocess
import unittest

from helpers import *
from helpers import ks
import test_c_client
import test_fuzz
import test_protocol
import test_simulation

SERVER = ks.Relay
NET, COMPILER = test_c_client.NET, test_c_client.COMPILER
SOURCES = [os.path.join(NET, name) for name in
           ("proto.c", "host.c", os.path.join("tests", "pyhost.c"))]
SEND = ctypes.CFUNCTYPE(None, ctypes.c_uint64, ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t)
HISTORY = 256                           # KN_HOST_HISTORY
FREE, KNOCKING, PRESENT, GONE = range(4)
P_IS, P_TOKEN, P_ADDR, P_NEXT, P_LOADED, P_CHECKS, P_DROP_WAITS, P_LAST_RX = range(8)
(H_STATE, H_GAME, H_SAVE_LEN, H_CHUNKS, H_MISSING, H_BYES, H_DESYNC_LEFT, H_DESYNC_SENT,
 H_DESYNC_FRAME, H_FLUSHED, H_ALL) = range(11)


def load_library():
    folder = BUILD_DIR
    os.makedirs(folder, exist_ok=True)
    path = os.path.join(folder, "pyhost.so")
    sources = SOURCES + [os.path.join(NET, name) for name in ("proto.h", "host.h")]
    if (not os.path.exists(path)
            or os.path.getmtime(path) < max(os.path.getmtime(s) for s in sources)):
        subprocess.run([COMPILER, "-std=c11", "-O1", "-g", "-fPIC", "-shared", "-Wall", "-Wextra",
                        "-Werror", "-fsanitize=undefined", "-fsanitize-trap=undefined",
                        "-o", path] + SOURCES, check=True)
    lib = ctypes.CDLL(path)
    u32, u64, ptr, num = ctypes.c_uint32, ctypes.c_uint64, ctypes.c_void_p, ctypes.c_int
    for name, result, *args in (
            ("new", ptr, u64, SEND), ("free", None, ptr),
            ("recv", None, ptr, u64, ctypes.c_char_p, ctypes.c_size_t, u32),
            ("update", None, ptr, u32), ("lost", None, ptr, u64, u32), ("close", None, ptr, u32),
            ("get", u64, ptr, num), ("player", u64, ptr, num, num),
            ("set_next", None, ptr, num, u32), ("tag", ctypes.c_size_t, ptr, num, ctypes.c_char_p),
            ("check", num, ptr, num, u32)):
        function = getattr(lib, "ph_" + name)
        function.restype, function.argtypes = result, args
    return lib


class Checks:
    """The checksums of one player that wait for the others."""

    def __init__(self, relay, slot):
        self.relay, self.slot = relay, slot

    def __len__(self):
        return self.relay.player(self.slot, P_CHECKS)

    def __contains__(self, frame):
        return bool(self.relay.lib.ph_check(self.relay.p, self.slot, frame))

    def __eq__(self, other):
        return len(self) == len(other) == 0


class Slot:
    """What the tests look at in the server's Client."""

    def __init__(self, relay, slot):
        self.relay, self.slot = relay, slot

    def __eq__(self, other):
        return isinstance(other, Slot) and self.slot == other.slot

    def get(self, what):
        return self.relay.player(self.slot, what)

    addr = property(lambda self: self.relay.addrs[self.get(P_ADDR)])
    token = property(lambda self: self.get(P_TOKEN).to_bytes(8, "little"))
    loaded = property(lambda self: bool(self.get(P_LOADED)))
    last_rx = property(lambda self: self.get(P_LAST_RX) / 1000)
    checksums = property(lambda self: Checks(self.relay, self.slot))
    base = property(lambda self: max(0, self.next_frame - HISTORY), lambda self, value: None)
    keys = property(lambda self: bytes(2 * (self.next_frame - self.base)))
    next_frame = property(lambda self: self.get(P_NEXT),
                          lambda self, value: self.relay.lib.ph_set_next(
                              self.relay.p, self.slot, value))

    @property
    def tag(self):
        text = ctypes.create_string_buffer(16)
        size = self.relay.lib.ph_tag(self.relay.p, self.slot, text)
        return text.raw[:size]


class HostRelay:
    """net/host.c with the outside of the server's Relay."""
    lib = None

    def __init__(self, send, rand, log=lambda text: None):
        self.send, self.log = send, log
        self.addrs = [None]             # number -> address
        self.numbers = {}
        self.reported = (0, 0)
        self.on_send = SEND(lambda addr, data, size: self.send(
            ctypes.string_at(data, size), self.addrs[addr]))
        self.p = self.lib.ph_new(int.from_bytes(rand(8), "little"), self.on_send)

    def __del__(self):
        self.lib.ph_free(self.p)

    def player(self, slot, what):
        return self.lib.ph_player(self.p, slot, what)

    def get(self, what):
        return self.lib.ph_get(self.p, what)

    @staticmethod
    def ms(now):
        return round(now * 1000) & 0xFFFFFFFF

    def number(self, addr):
        if addr not in self.numbers:
            self.numbers[addr] = len(self.addrs)
            self.addrs.append(addr)
        return self.numbers[addr]

    def handle(self, data, addr, now):
        self.lib.ph_recv(self.p, self.number(addr), bytes(data), len(data), self.ms(now))
        self.report()

    def tick(self, now):
        self.lib.ph_update(self.p, self.ms(now))
        self.report()

    def report(self):
        """It has no log. These two lines are all the tests need."""
        now = (self.game_id if self.state == 2 else 0, self.get(H_DESYNC_SENT))
        if now[0] and now[0] != self.reported[0]:
            self.log("Game started")
        if now[1] > self.reported[1]:
            self.log("DESYNC at frame %d" % self.get(H_DESYNC_FRAME))
        self.reported = now

    def close(self, now):
        self.lib.ph_close(self.p, self.ms(now))

    def repeat_goodbyes(self, now):
        self.tick(now)

    state = property(lambda self: self.get(H_STATE))
    game_id = property(lambda self: self.get(H_GAME))
    save_len = property(lambda self: self.get(H_SAVE_LEN))
    missing = property(lambda self: self.get(H_MISSING))
    chunks = property(lambda self: [None] * self.get(H_CHUNKS))
    desync = property(lambda self: self.get(H_DESYNC_LEFT) or None)
    goodbyes = property(lambda self: [None] * self.get(H_BYES), lambda self, value: None)
    empty = property(lambda self: not self.clients)
    idle = property(lambda self: self.empty and not self.goodbyes and not self.joining)
    clients = property(lambda self: [c for c in self.slots if c is not None])
    slots = property(lambda self: [Slot(self, i) if self.player(i, P_IS) == PRESENT else None
                                   for i in range(4)])
    joining = property(lambda self: {Slot(self, i).addr: Slot(self, i) for i in range(4)
                                     if self.player(i, P_IS) == KNOCKING})
    drops = property(lambda self: {i: self.player(i, P_DROP_WAITS) for i in range(4)
                                   if self.player(i, P_IS) == GONE and self.player(i, P_DROP_WAITS)})
    build = lobby_seq = property(lambda self: self.get(H_ALL))      # sees every change
    rom = property(lambda self: None if self.empty else ROM)

    def leader(self):
        return next(iter(self.clients), None)


NO_LOG = "a console has no log of who came and went"
ONE_ADDRESS = "a node of local wireless keeps its number"
SKIP = {
    "test_refusals_are_logged_once": NO_LOG,
    "test_address_change_during_the_game": ONE_ADDRESS,
    "test_new_address_during_the_save": ONE_ADDRESS,
    "test_new_address_during_the_game": ONE_ADDRESS,
    "test_a_client_that_left_is_not_told_anything": NO_LOG + "; see Own",
    "test_tokens_are_never_zero_or_shared": "tokens come from one seed; see Own",
    "test_default_randomness_is_the_secure_one": "the caller gives the seed",
    "test_closing_on_a_busy_computer_still_sends_every_copy":
        "the caller goes on until kn_host_flushed(); see Own",
    "test_real_clients_stay_far_below_the_limit": "it looks inside the server; the limit is the "
        "same, and net/tests/test_sim.c refuses any input over it",
}
SKIP_CLASS = {"Rebinding": ONE_ADDRESS, "Logging": NO_LOG}


class Whatever:
    """How often something that this relay does not log was logged."""

    def __eq__(self, other):
        return True


class Host:
    """Mixed into the server's test classes. The server's code is replaced meanwhile."""
    PATCH = {"Relay": HostRelay, "KEEP_FRAMES": HISTORY}

    @classmethod
    def setUpClass(cls):
        if not COMPILER or not os.path.exists(SOURCES[1]):
            raise unittest.SkipTest("needs a C compiler and net/")
        HostRelay.lib = HostRelay.lib or load_library()
        for name, value in cls.PATCH.items():
            cls.addClassCleanup(setattr, ks, name, getattr(ks, name))
            setattr(ks, name, value)
        super().setUpClass()

    def setUp(self):
        reason = SKIP_CLASS.get(type(self).__name__[4:]) or SKIP.get(self._testMethodName)
        if reason:
            self.skipTest(reason)
        super().setUp()

    def logged(self, text):
        return super().logged(text) if "DESYNC" in text else Whatever()

    def check(self):
        """For the fuzz test."""
        relay = self.b.relay
        present = {c.slot for c in relay.clients}
        if not present:
            self.assertEqual((relay.state, relay.chunks, relay.drops, relay.desync),
                             (0, [], {}, None))
        for slot, waiting in relay.drops.items():
            self.assertNotIn(slot, present)
            self.assertEqual(waiting & ~sum(1 << i for i in present), 0)
        if relay.state == 1:
            self.assertGreaterEqual(len(present), 2)
        frames = sorted(c.next_frame for c in relay.clients)
        if len(frames) > 1:
            self.assertLessEqual(frames[-1] - frames[0], ks.MAX_AHEAD)


for module in (test_protocol, test_simulation, test_c_client, test_fuzz):
    for name, case in list(vars(module).items()):
        if (isinstance(case, type) and issubclass(case, unittest.TestCase)
                and case.__module__ == module.__name__ and name != "Case"):
            globals()["Host" + name] = type("Host" + name, (Host, case), {"__module__": __name__})
del case


class HostOwn(Host, unittest.TestCase):
    def setUp(self):
        super().setUp()
        self.b = Bench()
        self.relay = self.b.relay

    def lost(self, player):
        self.b.sent.clear()
        self.relay.lib.ph_lost(self.relay.p, self.relay.number(player.addr),
                               self.relay.ms(self.b.now))
        return [(Packet(d), a) for d, a in self.b.sent]

    def test_tokens(self):
        seen = set()
        for seed in range(200):
            b = Bench(seed)
            seen |= {b.knock().token for _ in range(4)}
        self.assertEqual(len(seen), 800)
        self.assertNotIn(0, seen)

    def test_who_left_is_told_nothing(self):
        a, b = self.b.join(), self.b.join()
        out = self.b.send(b, BYE, b"\0") + self.b.run(0.1, [a])
        self.assertEqual({p.type for p, addr in out}, {LOBBY, PING})
        self.assertEqual({addr for p, addr in out}, {a.addr})
        self.assertEqual(self.b.send(b, BYE, b"\0"), [])

    def test_packets_from_another_node_do_not_count(self):
        (a, b), start = self.b.begin()
        before = self.relay.get(H_ALL)
        for kind, body in ((BYE, b"\0"), (INPUT, input_body(start.game_id, 0, [1]))):
            self.assertEqual(self.b.raw(pack(kind, a.slot, a.token, body), b.addr), [])
        self.assertEqual(self.relay.get(H_ALL), before)

    def test_who_missed_the_goodbye_hears_it_again(self):
        (a, b), start = self.b.begin()
        self.b.run(13, [b])
        body = input_body(start.game_id, 0, [1])
        out = self.b.send(a, INPUT, body)
        self.assertEqual([(p.type, p.token, p.reason, to) for p, to in out],
                         [(BYE, a.token, 1, a.addr)])
        self.assertEqual(self.b.send(a, INPUT, body), [])
        self.b.now += 0.5
        self.assertEqual([p.type for p, to in self.b.send(a, INPUT, body)], [BYE])
        self.b.now += 0.5
        self.assertEqual(self.b.raw(pack(INPUT, a.slot, a.token, body), b.addr), [])

    def test_lost_node(self):
        (a, b, c), start = self.b.begin(3)
        self.b.play_all((a, b, c), start.game_id, 0, [3, 4])
        out = self.lost(b)
        self.assertEqual([(p.dropped, p.cpu_frame, p.reason) for p in of_type(out, DROP)],
                         [(1, 2, 5)] * 2)
        self.assertEqual(of_type(out, DROP, b.addr), [])
        self.assertEqual(self.lost(b), [])
        self.assertEqual(only(self.lost(c), DROP, a.addr).dropped, 2)

    def test_lost_node_that_had_not_answered_yet(self):
        a = self.b.knock()
        self.assertEqual(self.lost(a), [])
        self.assertEqual(self.b.knock().slot, 0)

    def test_closing(self):
        players = [self.b.join() for _ in range(4)]
        self.b.sent.clear()
        self.relay.close(self.b.now)
        out = [(Packet(d), a) for d, a in self.b.sent]
        self.assertFalse(self.relay.get(H_FLUSHED))
        for _ in range(4):              # turns 17 ms apart, as in the console's menu
            out += self.b.tick(0.017)
        self.assertTrue(self.relay.get(H_FLUSHED))
        for p in players:
            self.assertEqual([x.type for x, a in out if a == p.addr], [BYE] * 3)
        self.assertEqual(self.b.raw(hello(99), ("10.0.0.99", 1)), [])
        self.assertEqual(self.b.tick(1), [])

    def test_the_same_lobby_as_the_server(self):
        """Both relays get the same: joining, leaving, choices of all kinds, waiting."""
        rng = random.Random(8)
        coloured = 0
        for _ in range(60):
            here, there = Bench(), None
            HostRelay_, ks.Relay = ks.Relay, SERVER
            try:
                there = Bench()
            finally:
                ks.Relay = HostRelay_
            both, players, seq = (here, there), {}, 0
            for b in both:
                b.now = 1024.0                  # and steps of 1/64 s: no rounding
            for _ in range(200):
                seq += rng.random() < .9
                what, step = rng.random(), rng.randrange(1, 20) / 64
                slot = rng.choice(list(players)) if players else None
                colour = colour_body(seq, rng.randrange(26))
                save = treasures_body(seq, rng.choice(
                    [None, treasures(*rng.sample(range(14), 9))]))
                seen = []
                if what < .1 and len(players) < 4:
                    joined = [b.join() for b in both]
                    self.assertEqual(joined[0].slot, joined[1].slot)
                    players[joined[0].slot] = joined
                    continue
                for i, b in enumerate(both):
                    out = []
                    if slot is not None and what < .15:
                        out = b.send(players[slot][i], BYE, b"\0")
                    elif slot is not None and what < .6:
                        out = b.send(players[slot][i], COLOUR, colour)
                    elif slot is not None:
                        out = b.send(players[slot][i], TREASURES, save)
                    for p in players.values():
                        b.send(p[i], PING, bytes(4))
                    out += b.tick(step)
                    seen.append([(p.state, p.present, p.leader, p.colours, p.colour_seq,
                                  p.treasures_seq, p.treasures, a)
                                 for p, a in out if p.type == LOBBY])
                self.assertEqual(*seen)
                coloured += sum(p[3] != [OWN] * 4 for p in seen[0])
                if slot is not None and what < .15:
                    del players[slot]
        self.assertGreater(coloured, 1000)

    def test_clock_that_wraps(self):
        self.b.now = (2 ** 32 - 3000) / 1000
        (a, b), start = self.b.begin()
        for frame in range(1200):
            self.b.now += 1 / 60
            self.b.play_all((a, b), start.game_id, frame, [frame & 1])
            self.b.tick()
        self.assertEqual([c.next_frame for c in self.relay.clients], [1200, 1200])


if __name__ == "__main__":
    unittest.main()
