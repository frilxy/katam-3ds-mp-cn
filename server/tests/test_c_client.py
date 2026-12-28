"""The real C client (net/) against the real server code, without sockets and in virtual time.
Skipped if there is no C compiler or no net/ folder."""
import ctypes
import os
import random
import shutil
import subprocess
import unittest

from helpers import *

ROOT = os.path.dirname(SERVER_DIR)
NET = os.path.join(ROOT, "net")
SOURCES = [os.path.join(NET, name) for name in
           ("proto.c", "rollback.c", "client.c", "session.c", os.path.join("tests", "pyclient.c"))]
COMPILER = os.environ.get("CC") or shutil.which("clang") or shutil.which("cc")

(IDLE, JOINING, IN_LOBBY, REQUESTING, UPLOADING, DOWNLOADING, PLAYING,
 REFUSED, TIMED_OUT, LEFT, SERVER_ENDED, FAILED) = range(12)
STARTING = (REQUESTING, UPLOADING, DOWNLOADING)
SEND = ctypes.CFUNCTYPE(None, ctypes.c_int, ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t)
CLOCK_START = 0xFFFFF000                # the clients' u32 clock wraps after 4 s
SAVE = bytes(range(256)) * 32           # 8 KB, 8 chunks


def load_library():
    folder = BUILD_DIR
    os.makedirs(folder, exist_ok=True)
    path = os.path.join(folder, "pyclient.so")
    newest = max(os.path.getmtime(os.path.join(at, name)) for at in (NET, os.path.join(NET, "tests"))
                 for name in os.listdir(at) if name.endswith((".c", ".h")))
    if not os.path.exists(path) or os.path.getmtime(path) < newest:
        # Undefined behaviour stops the process at once.
        subprocess.run([COMPILER, "-std=c11", "-O1", "-g", "-fPIC", "-shared",
                        "-fsanitize=undefined", "-fsanitize-trap=undefined", "-o", path] + SOURCES,
                       check=True)
    lib = ctypes.CDLL(path)
    u32, ptr = ctypes.c_uint32, ctypes.c_void_p
    for name, result, *args in (
            ("new", ptr, ctypes.c_int, SEND, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_char_p),
            ("free", None, ptr), ("join", ctypes.c_int, ptr, u32, u32),
            ("start", ctypes.c_int, ptr, ctypes.c_char_p, u32, u32),
            ("can_start", ctypes.c_int, ptr), ("leave", None, ptr, u32),
            ("flushed", ctypes.c_int, ptr),
            ("recv", None, ptr, ctypes.c_char_p, ctypes.c_size_t, u32),
            ("frame", ctypes.c_int, ptr, u32, ctypes.c_uint16), ("state", ctypes.c_int, ptr),
            ("slot", ctypes.c_int, ptr), ("game", u32, ptr), ("frames", u32, ptr),
            ("bad_inputs", u32, ptr), ("desync", ctypes.c_int, ptr), ("hashes", u32, ptr),
            ("hash", ctypes.c_uint64, ptr, u32),
            ("set_treasures", None, ptr, ctypes.c_char_p, u32),
            ("set_colour", None, ptr, ctypes.c_int, u32), ("colour", ctypes.c_int, ptr, ctypes.c_int),
            ("picks", ctypes.c_int, ptr, ctypes.c_int), ("treasures", ctypes.c_int, ptr, ctypes.c_char_p)):
        function = getattr(lib, "pc_" + name)
        function.restype, function.argtypes = result, args
    return lib


class Console:
    """One 3DS: a client, its address and what the network does to its packets."""

    def __init__(self, world, name):
        self.world, self.name = world, name
        self.id = len(world.consoles)
        self.addr = ("10.0.0.%d" % (self.id + 1), 5000)
        self.rng = random.Random(world.rng.random())
        self.up = Link(self.rng, 0.02, 0, 0, 0)
        self.down = Link(self.rng, 0.02, 0, 0, 0)
        self.filter = None              # filter(to_server, data) -> data, or None to drop it
        self.on = True
        self.p = world.lib.pc_new(self.id, world.on_send, ROM, BUILD, name.encode())
        assert self.p

    def __getattr__(self, name):        # state, slot, frames ... straight from the library
        return getattr(self.world.lib, "pc_" + name)(self.p)

    def join(self):
        self.world.nonce += 1
        assert self.world.lib.pc_join(self.p, self.world.nonce, self.world.ms) == 0

    def start(self, save=SAVE):
        return self.world.lib.pc_start(self.p, save, len(save), self.world.ms) == 0

    def choose(self, colour=None, treasures=None):
        if colour is not None:
            self.world.lib.pc_set_colour(self.p, colour, self.world.ms)
        if treasures is not None:
            self.world.lib.pc_set_treasures(self.p, treasures or None, self.world.ms)   # b"" = no save

    @property
    def sees(self):
        """The colours of all players and the treasures, or None."""
        out = ctypes.create_string_buffer(36)
        has = self.world.lib.pc_treasures(self.p, out)
        return ([self.world.lib.pc_colour(self.p, i) for i in range(4)],
                out.raw[:36] if has else None)

    def picks_of(self, slot):
        return self.world.lib.pc_picks(self.p, slot)

    def leave(self):
        self.world.lib.pc_leave(self.p, self.world.ms)

    def rebind(self):
        """The router gives this console another outside port. The old one is closed."""
        self.addr = (self.addr[0], self.addr[1] + 1)


class World:
    def __init__(self, lib, seed=1, start_at=1000.0):
        self.lib, self.rng, self.now = lib, random.Random(seed), start_at
        self.consoles, self.nonce, self.lines = [], 100, []
        self.begun, self.frame_no = start_at, 0
        self.on_send = SEND(self.from_console)
        self.restart_server()

    @property
    def ms(self):
        return (CLOCK_START + int((self.now - self.begun) * 1000)) & 0xFFFFFFFF

    def restart_server(self):
        """A new process: it knows nothing."""
        self.relay = ks.Relay(self.from_server, seeded_bytes(random.Random(self.rng.random())),
                              lambda text: self.lines.append(ks.for_console(text)))

    def console(self, name="Kirby"):
        c = Console(self, name)
        self.consoles.append(c)
        return c

    def from_console(self, index, data, size):
        c, data = self.consoles[index], ctypes.string_at(data, size)
        if c.on and c.filter:
            data = c.filter(True, data)
        if c.on and data:
            c.up.push(self.now, lambda d, a: self.relay.handle(d, a, self.now), data, c.addr)

    def from_server(self, data, addr):
        for c in self.consoles:
            if c.addr == addr and c.on:
                if c.filter:
                    data = c.filter(False, data)
                if data:
                    c.down.push(self.now, lambda d, c=c, a=addr: self.deliver(c, a, d), data)

    def deliver(self, c, addr, data):
        if c.on and c.addr == addr:
            self.lib.pc_recv(c.p, data, len(data), self.ms)

    def run(self, seconds, until=None):
        """Until `until()` is true, at most `seconds`. Returns whether it became true."""
        end = self.now + seconds
        while self.now < end:
            if until and until():
                return True
            self.now += 1 / 60
            self.relay.tick(self.now)
            for c in self.consoles:
                c.up.pump(self.now)
            for c in self.consoles:
                c.down.pump(self.now)
                if c.on:
                    self.lib.pc_frame(c.p, self.ms, c.rng.getrandbits(10))
        return bool(until and until())

    def close(self):
        for c in self.consoles:
            self.lib.pc_free(c.p)


@unittest.skipUnless(COMPILER and os.path.exists(SOURCES[-1]), "needs a C compiler and net/")
class CClient(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.lib = load_library()

    def world(self, *names, **kw):
        w = World(self.lib, **kw)
        self.addCleanup(w.close)
        consoles = []
        for name in names:
            consoles.append(w.console(name))
            consoles[-1].join()
            self.assertTrue(w.run(5, lambda: consoles[-1].state == IN_LOBBY))
        w.run(0.5)
        return [w] + consoles

    def assert_same_game(self, players, frames=300):
        w = players[0].world
        before = [c.frames for c in players]
        w.run(frames / 60 + 2)
        self.assertEqual([c.state for c in players], [PLAYING] * len(players), w.lines)
        self.assertEqual({c.game for c in players}, {players[0].game})
        for c, frame in zip(players, before):
            self.assertGreater(c.frames, frame + frames * 0.9)
            self.assertEqual((c.desync, c.bad_inputs), (0, 0))
        common = min(c.hashes for c in players)
        self.assertGreater(common, 0)
        for i in range(common):
            self.assertEqual(len({self.lib.pc_hash(c.p, i) for c in players}), 1, "frame %d" % i)

    # ---- pressing Start ---------------------------------------------------

    def test_normal_start(self):
        w, a, b, c = self.world("A", "B", "C")
        self.assertTrue(a.start())
        self.assertTrue(w.run(5, lambda: {x.state for x in (a, b, c)} == {PLAYING}))
        self.assert_same_game([a, b, c])

    def test_new_leader_while_start_is_requested(self):
        """Slot 0 is refilled just before the request of the leader in slot 1 arrives."""
        w, a, b, c = self.world("A", "B", "C")
        a.leave()
        self.assertTrue(w.run(1, lambda: b.can_start))
        d = w.console("D")
        d.join()                        # stop when the server has D and B does not know it yet
        self.assertTrue(w.run(1, lambda: w.relay.leader().tag == b"D"))
        self.assertTrue(b.start())
        w.run(2)
        self.assertEqual(b.state, IN_LOBBY, "B still waits for a start it may not make")
        self.assertTrue(d.start())
        self.assertTrue(w.run(5, lambda: {x.state for x in (b, c, d)} == {PLAYING}), w.lines)

    def test_new_leader_starts_before_the_old_one_gives_up(self):
        """As above, but the new leader presses Start first. B has to receive, not send."""
        w, a, b, c = self.world("A", "B", "C")
        a.leave()
        self.assertTrue(w.run(1, lambda: b.can_start))
        b.filter = lambda to_server, data: data if to_server else None      # B's LOBBYs are late
        d = w.console("D")
        d.join()
        self.assertTrue(w.run(1, lambda: d.can_start))
        self.assertTrue(b.start())
        self.assertTrue(d.start())
        w.run(0.1)
        b.filter = None
        w.run(5)
        self.assertEqual([x.state for x in (b, c, d)], [PLAYING] * 3, w.lines)

    def test_late_start_request_after_an_abandoned_start(self):
        """A copy of START_REQ arrives after the start was given up and someone joined."""
        w, a, b = self.world("A", "B")
        copies = []

        def copy(to_server, data):
            if to_server and data[5] == START_REQ:
                copies.append(data)
            return data
        a.filter = copy
        self.assertTrue(a.start())
        self.assertTrue(w.run(1, lambda: a.state == UPLOADING))
        b.leave()
        self.assertTrue(w.run(1, lambda: a.state == IN_LOBBY))
        c = w.console("C")
        c.join()
        self.assertTrue(w.run(1, lambda: a.can_start))
        w.relay.handle(copies[-1], a.addr, w.now)
        w.run(3)
        self.assertNotEqual(a.state, DOWNLOADING, "A waits for its own save")

    # ---- the save ---------------------------------------------------------

    def test_damaged_chunk(self):
        """One byte changes on the way without the UDP checksum noticing."""
        w, a, b = self.world("A", "B")
        damaged = []

        def damage(to_server, data):
            if not to_server and data[5] == SAVE_CHUNK and not damaged:
                damaged.append(data)
                return data[:100] + bytes((data[100] ^ 1,)) + data[101:]
            return data
        b.filter = damage
        self.assertTrue(a.start())
        self.assertTrue(w.run(10, lambda: a.state == b.state == PLAYING), w.lines)
        self.assertTrue(damaged)
        self.assert_same_game([a, b])

    def test_late_chunk_of_an_abandoned_transfer(self):
        """It arrives when the new save is complete, while a slower console still loads."""
        w, a, b = self.world("A", "B")
        old = []

        def copy(to_server, data):
            if not to_server and data[5] == SAVE_CHUNK:
                old.append(data)
            return data if to_server or data[5] != SAVE_CHUNK or len(old) < 3 else None
        b.filter = copy
        self.assertTrue(a.start(b"old" * 2000))
        self.assertTrue(w.run(2, lambda: len(old) >= 3))
        a.leave()
        self.assertTrue(w.run(2, lambda: b.state == IN_LOBBY))
        b.filter = None
        c, d = w.console("C"), w.console("D")
        c.join()
        self.assertTrue(w.run(1, lambda: c.state == IN_LOBBY))
        d.join()
        self.assertTrue(w.run(1, lambda: d.state == IN_LOBBY and c.can_start))
        w.run(0.3)
        d.filter = lambda to_server, data: data if data[5] != SAVE_CHUNK else None
        self.assertTrue(c.start())
        w.run(2)
        self.lib.pc_recv(b.p, old[0], len(old[0]), w.ms)
        d.filter = None
        w.run(3)
        self.assertEqual([x.state for x in (b, c, d)], [PLAYING] * 3, w.lines)

    def test_server_ping_is_answered_in_every_state(self):
        """The server relies on that when a player's address changes."""
        w, a, b = self.world("A", "B")
        answers = []

        def listen(console):
            def filter(to_server, data):
                if to_server and data[5] == PONG and data[16:] == b"stmp":
                    answers.append(console.state)
                return data
            return filter

        def ask():
            for c in (a, b):
                token = int.from_bytes(w.relay.slots[c.slot].token, "little")
                data = pack(PING, 0xFF, token, b"stmp")
                self.lib.pc_recv(c.p, data, len(data), w.ms)
        a.filter, b.filter = listen(a), listen(b)
        ask()
        a.start(bytes(131072))
        ask()
        w.run(0.3)
        ask()
        w.run(6)
        ask()
        self.assertEqual(set(answers), {IN_LOBBY, REQUESTING, UPLOADING, DOWNLOADING, PLAYING})

    def test_new_address_during_the_save(self):
        w, a, b, c = self.world("A", "B", "C")
        self.assertTrue(a.start(bytes(131072)))
        for i in range(40):
            w.run(0.1)
            (a, b, c)[i % 3].rebind()
        self.assertTrue(w.run(10, lambda: {x.state for x in (a, b, c)} == {PLAYING}), w.lines)
        self.assert_same_game([a, b, c])

    # ---- colours and treasures --------------------------------------------

    def test_choices_reach_everybody(self):
        w, a, b, c = self.world("A", "B", "C")
        t = treasures(3, 4)
        a.choose(colour=4, treasures=t)
        b.choose(colour=3)
        c.choose(colour=5)
        self.assertTrue(w.run(.1, lambda: all(x.sees == ([4, 3, OWN, OWN], t) for x in (a, b, c))))
        w.run(.2)                       # no two within 100 ms
        before = a.picks_of(1), c.picks_of(1)
        b.choose(colour=4)
        self.assertTrue(w.run(.07, lambda: a.sees[0][1] == c.sees[0][1] == 4))     # 40 ms on the way
        self.assertEqual((a.picks_of(1), c.picks_of(1)), (before[0] + 1, before[1] + 1))
        a.choose(treasures=treasures(3))
        self.assertTrue(w.run(.1, lambda: all(x.sees == ([OWN] * 4, treasures(3)) for x in (a, b, c))))
        self.assertEqual(a.picks_of(1), before[0] + 1)
        a.choose(treasures=b"")
        self.assertTrue(w.run(.1, lambda: all(x.sees == ([OWN] * 4, None) for x in (a, b, c))))

    def test_start_waits_for_the_leaders_choices(self):
        """The last choices of the leader are lost at first. The game starts with them all the same."""
        w, a, b = self.world("A", "B")
        t = treasures(1, 2)
        a.filter = lambda up, data: None if up and data[5] in (COLOUR, TREASURES) else data
        a.choose(colour=2, treasures=t)
        b.choose(colour=1)
        self.assertTrue(a.start(b"x"))
        w.run(1)
        self.assertEqual((a.state, b.state), (REQUESTING, IN_LOBBY))
        a.filter = None
        self.assertTrue(w.run(2, lambda: a.state == b.state == PLAYING))
        self.assertEqual((a.sees, b.sees), (([2, 1, OWN, OWN], t),) * 2)

    # ---- the game ---------------------------------------------------------

    def test_new_address_during_the_game(self):
        w, a, b, c = self.world("A", "B", "C")
        a.start()
        self.assertTrue(w.run(5, lambda: {x.state for x in (a, b, c)} == {PLAYING}))
        for i in range(30):
            w.run(0.17)
            (a, b, c)[i % 3].rebind()
        self.assert_same_game([a, b, c])

    def test_second_game_without_a_restart(self):
        w, a, b = self.world("A", "B")
        games = set()
        for save in (SAVE, b"another save" * 700, SAVE):
            leader = min((a, b), key=lambda x: x.slot)
            self.assertTrue(leader.start(save))
            self.assertTrue(w.run(5, lambda: a.state == b.state == PLAYING), w.lines)
            w.run(4)
            self.assertEqual((a.desync, b.desync, a.bad_inputs, b.bad_inputs), (0, 0, 0, 0))
            games.add(a.game)
            for x in (a, b):
                x.leave()
            w.run(0.3)
            self.assertTrue(w.relay.idle)
            for x in (b, a):
                x.join()
                self.assertTrue(w.run(5, lambda: x.state == IN_LOBBY))
            w.run(0.5)
        self.assertEqual(len(games), 3)

    def test_restarted_server(self):
        """In every phase: everyone is told at once and can join again."""
        for phase in ("joining", "lobby", "save", "game"):
            with self.subTest(phase):
                w, a, b = self.world("A", "B")
                late = w.console("C")
                if phase == "joining":
                    late.join()
                    w.run(0.03)
                elif phase != "lobby":
                    a.start(bytes(131072))
                    w.run(0.5 if phase == "save" else 6)
                    self.assertEqual(a.state == PLAYING, phase == "game")
                w.restart_server()
                w.run(1.5)
                self.assertEqual([a.state, b.state], [SERVER_ENDED] * 2)
                self.assertNotIn(late.state, STARTING)
                for x in (a, b):
                    x.join()
                    self.assertTrue(w.run(5, lambda: x.state == IN_LOBBY))
                self.assertTrue(w.run(5, lambda: a.can_start or b.can_start or late.can_start))

    # ---- how far one player is ahead of the others --------------------------

    def test_player_who_sent_far_ahead_and_left_does_not_end_the_game(self):
        for ahead in (16, 64, 192, 1000):
            with self.subTest(ahead=ahead):
                w, a, b, changed = self.world("A", "B", "C")
                self.assertTrue(a.start())
                self.assertTrue(w.run(5, lambda: {x.state for x in (a, b, changed)} == {PLAYING}))
                w.run(2)
                changed.on = False      # its packets are made here from now on
                c = w.relay.slots[changed.slot]
                token = int.from_bytes(c.token, "little")
                first = c.next_frame
                for at in range(first, first + ahead, 16):
                    w.relay.handle(pack(INPUT, c.slot, token, input_body(
                        w.relay.game_id, at, [1] * 16)), changed.addr, w.now)
                w.relay.handle(pack(BYE, c.slot, token, b"\0"), changed.addr, w.now)
                w.run(2)
                self.assert_same_game([a, b])

    def test_real_clients_stay_far_below_the_limit(self):
        """Four players, 200 ms, 2 % loss, and every kind of standstill."""
        w, *players = self.world("A", "B", "C", "D")
        for c in players:
            for link in (c.up, c.down):
                link.delay, link.jitter, link.loss = .1, .015, .01
        leads, on_input = [], ks.Relay.on_input

        def watch(relay, client, data, now):
            p = Packet(data)
            end = p.first + len(p.keys)
            others = [c.next_frame for c in w.relay.clients if c is not client]
            on_input(relay, client, data, now)
            if others:
                leads.append(end - min(others))
                self.assertGreaterEqual(client.next_frame, end, "an honest input was refused")
        w.relay.HANDLERS = {**ks.Relay.HANDLERS, INPUT: watch}
        self.assertTrue(players[0].start())
        self.assertTrue(w.run(20, lambda: {c.state for c in players} == {PLAYING}))
        w.run(20)
        for c in players[:2]:
            for blocked in (lambda up, data: None, lambda up, data: None if up else data,
                            lambda up, data: data if up else None):
                c.filter = blocked
                w.run(3)
                c.filter = None
                w.run(3)
        self.assert_same_game(players)
        players[3].leave()
        w.run(3)
        players[2].on = False           # pulled the plug
        w.run(15)
        self.assert_same_game(players[:2])
        self.assertGreater(len(leads), 10000)
        self.assertGreater(max(leads), 6)
        self.assertLessEqual(max(leads), 12)

    # ---- everything at once -----------------------------------------------

    def test_random_sessions(self):
        """Joining, leaving, new addresses, restarts and Start at random moments on bad networks.
        KATAM_SESSIONS sets how many. Afterwards the network is good and nobody may be stuck."""
        for seed in range(int(os.environ.get("KATAM_SESSIONS", 200))):
            with self.subTest(seed=seed):
                self.random_session(seed)

    def random_session(self, seed):
        r = random.Random(seed)
        w = World(self.lib, seed)
        self.addCleanup(w.close)
        quality = [r.choice(x) for x in ((.01, .04, .07), (0, .02, .1, .4), (0, .02, .1, .3),
                                         (0, .02, .2))]
        for i in range(r.randint(2, 4)):
            c = w.console("P%d" % i)
            for link in (c.up, c.down):
                link.delay, link.jitter, link.loss, link.duplicate = quality
            c.save = bytes((i + 1,)) * r.choice((1, 1024, 1025, 30000))
        started = {}
        for _ in range(r.randint(100, 500)):
            w.run(.05)
            for c in w.consoles:
                x = r.random()
                if r.random() < .04:
                    c.choose(colour=r.randrange(16))
                if r.random() < .03:
                    c.choose(treasures=r.choice([b"", treasures(*r.sample(range(14), 10))]))
                if c.state == PLAYING:      # nothing changes in a game, and it is the same for all
                    colours = started.setdefault(c.game, c.sees[0])
                    self.assertEqual(c.sees[0], colours)
                if c.state in (IDLE, REFUSED, TIMED_OUT, LEFT, SERVER_ENDED, FAILED):
                    self.assertNotEqual(c.state, FAILED, w.lines)
                    if c.flushed and x < .15:
                        c.join()
                elif c.can_start and x < .1:
                    self.assertTrue(c.start(c.save))
                elif x < .002:
                    c.leave()
                elif x < .006:
                    c.rebind()
            if r.random() < .0015:
                w.restart_server()
        for c in w.consoles:
            for link in (c.up, c.down):
                link.jitter = link.loss = link.duplicate = 0
        w.run(16)
        before = [(c.state, c.frames) for c in w.consoles]
        w.run(2)
        games = {}
        for c, (state, frames) in zip(w.consoles, before):
            self.assertNotIn(state, STARTING + (JOINING,), w.lines)
            self.assertEqual((c.desync, c.bad_inputs), (0, 0))
            if state == c.state == PLAYING:
                self.assertGreater(c.frames, frames + 100)
                games.setdefault(c.game, []).append(c)
        self.assertLessEqual(len(games), 1)
        waiting = [c.sees for c in w.consoles if c.state == IN_LOBBY]
        self.assertTrue(all(x == waiting[0] for x in waiting))
        for players in games.values():
            for i in range(min(c.hashes for c in players)):
                self.assertEqual(len({self.lib.pc_hash(c.p, i) for c in players}), 1)
        self.assertNotIn("no progress", "".join(w.lines))


if __name__ == "__main__":
    unittest.main()
