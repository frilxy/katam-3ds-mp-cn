"""How the server and the consoles' network code hold up under bad conditions.

    python3 server/tests/stress.py            about a minute: before every build
    python3 server/tests/stress.py --long     some minutes: before a release
    python3 server/tests/stress.py --list     names and what they do
    python3 server/tests/stress.py jam3 -v    only these, second by second
    python3 server/tests/stress.py --host     the relay of a console that hosts (net/host.c) instead

The real server code and up to four real clients (net/, with a small made-up game) play whole games
in made-up time, over made-up links. Only `socket` uses real packets, between programs on this
computer: there is no way to aim any of this at another one.

It ends with an error if a limit is broken. Needs a C compiler and the net/ folder.
"""
import argparse
import collections
import concurrent.futures
import ctypes
import os
import random
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from helpers import *
from helpers import ks
from test_c_client import COMPILER, NET, ROOT

SOURCES = [os.path.join(NET, name) for name in
           ("proto.c", "rollback.c", "client.c", "session.c", os.path.join("tests", "consoles.c"))]
(STATE, FRAME, STALLS, PACE, REPLAYS, BAD_INPUTS, PING_MS, DESYNCED, SEND_EVERY, LEFT_OUT, DROPPED,
 BYE_REASON, COUNT) = range(13)
PLAYING, ENDED = 6, 10                  # kn_state
TICK = 1000 / 59.7275                   # ms
CLOCK = 0xFFFFF000                      # the consoles' clock wraps early in every game
GOOD = 1000                             # packets a second that an undisturbed radio carries
QUEUE_UP, QUEUE_DOWN = 60, 1200         # packets that wait in front of a radio


def load_library():
    folder = BUILD_DIR
    os.makedirs(folder, exist_ok=True)
    path = os.path.join(folder, "consoles.so")
    headers = [os.path.join(NET, name) for name in os.listdir(NET) if name.endswith(".h")]
    if (not os.path.exists(path)
            or os.path.getmtime(path) < max(map(os.path.getmtime, SOURCES + headers))):
        part = "%s.%d" % (path, os.getpid())
        subprocess.run([COMPILER, "-std=c11", "-O2", "-fPIC", "-shared", "-Wall", "-Wextra",
                        "-Werror", "-o", part] + SOURCES, check=True)
        os.replace(part, path)
    return ctypes.CDLL(path)


class Console:
    """One console and its way to the server.

    delay, jitter: ms each way. loss: share of packets lost each way. radio(t): packets a second
    that its Wi-Fi carries, both ways together (None = plenty, 0 = nothing moves, all wait).
    gone(t): everything is lost; or "up" or "down": only that way. way(t): extra ms each way, a
    longer route. still(tick): extra ms that this tick takes. speed: ticks a second
    compared with a New console. All times t are seconds since the game began.
    """

    def __init__(self, delay=25, jitter=0, loss=0.0, radio=None, gone=None, still=None, speed=1.0,
                 limit=12, told=0, leaves=None, vanishes=None, moves=(), deaf=None, way=None):
        self.delay, self.jitter, self.loss, self.radio = delay, jitter, loss, radio
        self.gone, self.still, self.speed, self.limit = gone, still, speed, limit
        self.told = told                # the limit that the others hear of, 0 = the same
        self.leaves, self.vanishes, self.moves, self.deaf = leaves, vanishes, list(moves), deaf
        self.way = way
        self.up, self.down = collections.deque(), collections.deque()       # on the wire
        self.queue_up, self.queue_down = collections.deque(), collections.deque()
        self.radio_free = 0.0
        self.turn = False
        self.info = [0] * COUNT
        self.ticks = 0
        self.advanced_at = None
        self.standstill = 0.0           # longest, ms


class Game:
    def __init__(self, consoles, seed=1, foreign=None, save=5000):
        self.lib = load_library()
        self.rng = random.Random(seed)
        self.consoles, self.foreign, self.save = consoles, foreign, save
        self.now, self.began = 0.0, None        # ms
        self.log = []
        self.relay = ks.Relay(self.from_server, seeded_bytes(self.rng), self.log.append)
        self.out = (ctypes.c_uint8 * 65536)()
        self.numbers = (ctypes.c_int32 * COUNT)()
        self.packets = collections.Counter()
        self.seconds = []               # per second: slowest console's frames, and more
        self.recorded = collections.deque(maxlen=2000)      # real packets, for floods
        self.server_time = 0.0
        self.jams = 0
        for i, c in enumerate(consoles):
            c.number, c.addr = i, ("10.0.0.%d" % (i + 1), 1000)
            c.next_tick = 1.0 + 40 * i
            assert self.lib.cs_open(i, c.limit, c.told, self.clock()) == 0

    def clock(self):
        return (CLOCK + int(self.now)) & 0xFFFFFFFF

    @property
    def t(self):
        return -1.0 if self.began is None else (self.now - self.began) / 1000

    # ---- the links ----

    def lost(self, c, way):
        return self.began is not None and (
            self.rng.random() < c.loss or (c.gone is not None and c.gone(self.t) in (True, way)))

    def put(self, queue, c, data):
        at = self.now + c.delay + (self.rng.random() * c.jitter if c.jitter else 0)
        if c.way is not None and self.began is not None:
            at += c.way(self.t)
        if queue and queue[-1][0] > at:
            at = queue[-1][0]           # in order, as nearly always
        queue.append((at, data))

    def from_server(self, data, addr):
        c = next((c for c in self.consoles if c.addr == addr), None)
        self.packets["out"] += 1
        if c is None:
            self.packets["to strangers"] += 1
            return
        if self.lost(c, "down") or (c.deaf is not None and data[5] == c.deaf):
            return
        self.packets["down", c.number] += 1
        if c.radio is None:
            self.put(c.down, c, data)
        elif len(c.queue_down) < QUEUE_DOWN:
            c.queue_down.append(data)

    def from_console(self, c, data):
        self.packets["up", c.number] += 1
        if self.foreign is not None:
            self.recorded.append(data)
        if self.lost(c, "up"):
            return
        if c.radio is None:
            self.put(c.up, c, data)
        elif len(c.queue_up) < QUEUE_UP:
            c.queue_up.append(data)

    def run_radio(self, c):
        """Serves the two queues in turn."""
        rate = GOOD if self.began is None else c.radio(self.t)
        if rate == 0:
            c.radio_free = self.now
            return
        rate = rate or GOOD
        while c.radio_free <= self.now and (c.queue_up or c.queue_down):
            upward = bool(c.queue_up) and (not c.queue_down or c.turn)
            c.turn = not upward
            if upward:
                self.put(c.up, c, c.queue_up.popleft())
            else:
                self.put(c.down, c, c.queue_down.popleft())
            c.radio_free = max(c.radio_free, self.now - 1) + 1000 / rate

    # ---- time ----

    def to_server(self, data, addr):
        self.packets["in"] += 1
        begin = time.perf_counter()
        self.relay.handle(data, addr, 50 + self.now / 1000)
        self.server_time += time.perf_counter() - begin

    def tick(self, c):
        while c.down and c.down[0][0] <= self.now:
            data = c.down.popleft()[1]
            self.lib.cs_recv(c.number, data, len(data), self.clock())
        size = self.lib.cs_frame(c.number, self.clock(), self.out, self.numbers)
        before, c.info = c.info, list(self.numbers)
        packets, at = ctypes.string_at(self.out, size), 0
        while at < size:
            end = at + 2 + int.from_bytes(packets[at:at + 2], "little")
            self.from_console(c, packets[at + 2:end])
            at = end
        c.ticks += 1
        c.next_tick += TICK * (1 + c.info[PACE] * 1e-6) / c.speed
        if self.began is not None:
            if c.still is not None:
                c.next_tick += c.still(c.ticks)
            if (c.info[FRAME] != before[FRAME] or c.advanced_at is None
                    or c.info[STATE] != PLAYING):
                c.advanced_at = self.now
            c.standstill = max(c.standstill, self.now - c.advanced_at)

    def playing(self):
        return [c for c in self.consoles if c.info[STATE] == PLAYING and c.vanishes is None]

    def step(self):
        """1 ms."""
        for c in self.consoles:
            if c.radio is not None:
                self.run_radio(c)
            while c.up and c.up[0][0] <= self.now:
                self.to_server(c.up.popleft()[1], c.addr)
        if self.foreign is not None and self.began is not None:
            for data, addr in self.foreign(self):
                self.packets["foreign"] += 1
                self.to_server(data, addr)
        if int(self.now) % 10 == 0:
            begin = time.perf_counter()
            self.relay.tick(50 + self.now / 1000)
            self.server_time += time.perf_counter() - begin
        for c in self.consoles:
            if self.began is not None:
                if c.leaves is not None and self.t >= c.leaves:
                    self.lib.cs_leave(c.number, self.clock())
                    c.leaves = None
                if c.moves and self.t >= c.moves[0]:
                    c.moves.pop(0)
                    c.addr = (c.addr[0], c.addr[1] + 1)
                if c.vanishes is not None and self.t >= c.vanishes:
                    c.next_tick = float("inf")
            while self.now >= c.next_tick:
                self.tick(c)
        self.now += 1

    def start(self):
        everyone = len(self.consoles)
        while len(self.relay.clients) < everyone:
            self.step()
            assert self.now < 20000, "not everyone could join: %s" % self.log
        while not all(c.info[STATE] == PLAYING for c in self.consoles):
            for c in self.consoles:     # whoever leads presses Start, again if it had no effect
                self.lib.cs_start(c.number, self.save, self.clock())
            self.step()
            assert self.now < 90000, "the game did not start: %s" % self.log
        self.began = self.now
        self.sample()

    def sample(self):
        self.last = ([list(c.info) for c in self.consoles], self.packets.copy(), self.server_time)

    def play(self, seconds, watch=None):
        if self.began is None:
            self.start()
        for _ in range(seconds):
            for _ in range(1000):
                self.step()
            numbers, packets, server_time = self.last
            running = self.playing()
            self.jams = max(self.jams, sum(c.forwarding.jams for c in self.relay.slots
                                           if hasattr(c, "forwarding")))
            self.seconds.append(dict(
                fps=min((c.info[FRAME] - numbers[c.number][FRAME] for c in running), default=0),
                replays=max((c.info[REPLAYS] - numbers[c.number][REPLAYS] for c in running),
                            default=0),
                every=max(c.info[SEND_EVERY] for c in self.consoles),
                step=max((c.forwarding.ticks if c.forwarding.step is not None else 0
                          for c in self.relay.slots if hasattr(c, "forwarding")), default=0),
                queued=max(len(c.queue_up) + len(c.queue_down) for c in self.consoles),
                packets_in=self.packets["in"] - packets["in"],
                packets_out=self.packets["out"] - packets["out"],
                server_ms=(self.server_time - server_time) * 1000))
            self.sample()
            if watch:
                watch(self)
        return self

    # ---- results ----

    def fps(self, start=0, end=None):
        part = [s["fps"] for s in self.seconds[start:end]]
        return sum(part) / len(part)

    def lowest(self, start=0, end=None):
        return min(s["fps"] for s in self.seconds[start:end])

    def recovered(self, end, enough=55):
        """Seconds after `end` until every later second is good."""
        bad = [i for i, s in enumerate(self.seconds) if i >= end and s["fps"] < enough]
        return bad[-1] + 1 - end if bad else 0

    def standstill(self):
        return max(c.standstill for c in self.consoles) / 1000


# ---- what is measured ------------------------------------------------------

class Result:
    """Collects figures and broken limits of one scenario."""

    def __init__(self, name, verbose=False):
        self.name, self.verbose = name, verbose
        self.lines, self.broken = [], []

    def limit(self, ok, text):
        if not ok:
            self.broken.append(text)

    def game(self, what, game, fps=None, during=(0, None), healed=None, standstill=None, end=None,
             removed=0, jams=None):
        """fps: least average within `during`. healed: most seconds until good after `end`."""
        average, longest = game.fps(*during), game.standstill()
        text = "%-34s fps %4.1f, lowest second %2d, longest standstill %5.2f s" % (
            what, average, game.lowest(*during), longest)
        if end is not None:
            text += ", good again after %d s" % game.recovered(end)
        self.lines.append(text)
        if self.verbose:
            for i, s in enumerate(game.seconds):
                self.lines.append("  %4d  %s" % (i + 1, "  ".join(
                    "%s %.0f" % item for item in s.items())))
        if fps is not None:
            self.limit(average >= fps, "%s: %.1f fps, expected %g" % (what, average, fps))
        if healed is not None:
            self.limit(game.recovered(end) <= healed, "%s: good again only after %d s, allowed %d"
                       % (what, game.recovered(end), healed))
        if standstill is not None:
            self.limit(longest <= standstill, "%s: stood still for %.2f s, allowed %g"
                       % (what, longest, standstill))
        if jams is not None:
            self.limit(game.jams <= jams, "%s: took a good link for a jammed one %d times"
                       % (what, game.jams))
        self.limit(not any(c.info[DESYNCED] for c in game.consoles), what + ": DESYNC")
        self.limit(not any(c.info[BAD_INPUTS] for c in game.consoles), what + ": inputs missing")
        gone = bin(max((c.info[DROPPED] for c in game.playing()), default=0)).count("1")
        self.limit(gone == removed, "%s: %d players gone, expected %d" % (what, gone, removed))


HOST = False                            # set by --host: no jam handling on that side
SCENARIOS = collections.OrderedDict()


def scenario(long=False, host=True):
    def add(function):
        SCENARIOS[function.__name__] = (function, long, host)
        return function
    return add


def during(start, length, bad, otherwise=None):
    return lambda t: bad if start <= t < start + length else otherwise


def others(n, delay=50, **kw):
    return [Console(delay=delay, **kw) for _ in range(n)]


@scenario()
def calm(r, long):
    """Good links, 50 ms and 2 % loss: full speed, nothing held back."""
    for n in (2, 3, 4):
        g = Game([Console(delay=25, jitter=10, loss=.01) for _ in range(n)]).play(60 if long else 15)
        r.game("%d players" % n, g, fps=59, during=(1, None), standstill=.15, jams=0)


@scenario()
def far(r, long):
    """Overseas: 150 ms one way between the players, jitter, 2 % loss."""
    for n in (2, 4):
        g = Game([Console(delay=70, jitter=15, loss=.01) for _ in range(n)]).play(60 if long else 15)
        r.game("%d players" % n, g, fps=57, during=(1, None), standstill=.3, jams=0)


def jam(r, players, rates, long):
    # A console that hosts holds nothing back: it takes longer to recover, up to 14 s so far.
    normal = 75 * players               # a little more than the game needs, before and after
    for rate, least in rates:
        slow = Console(delay=1, radio=during(5, 20, rate, normal))
        g = Game([slow] + others(players - 1, 70)).play(60 if long else 45)
        r.game("%d players, %d packets/s for 20 s" % (players, rate), g, during=(6, 25), end=25,
               fps=0 if HOST else least, healed=16 if HOST else 8, standstill=None if HOST else 6)


@scenario()
def jam2(r, long):
    """One Wi-Fi carries less than the game sends for 20 s, 2 players."""
    jam(r, 2, ((90, 50), (60, 38), (40, 25)), long)


@scenario()
def jam3(r, long):
    """The same with 3 players."""
    jam(r, 3, ((120, 50), (90, 40), (60, 30)), long)


@scenario()
def jam4(r, long):
    """The same with 4 players."""
    jam(r, 4, ((180, 48), (120, 40), (60, 20)), long)


@scenario()
def routes(r, long):
    """A route that is suddenly 130 ms longer each way, for a while or for good, is no jam."""
    ways = {"15 s now and then": lambda t: 130 if t > 5 and (t - 5) % 25 < 15 else 0,
            "5 s now and then": lambda t: 130 if t > 5 and (t - 5) % 12 < 5 else 0,
            "for good": lambda t: 130 if t > 5 else 0}
    seconds, brake = 60 if long else 35, ks.Forwarding.judge
    for what, way in ways.items():
        for n, limit, told in ((2, 12, 0), (3, 12, 0), (2, 4, 0), (3, 4, 0), (2, 8, 4), (3, 8, 4)):
            def play():
                return Game([Console(delay=15, jitter=4, way=way)]
                            + others(n - 1, 20, jitter=4, limit=limit, told=told)).play(seconds)
            try:                        # the same game if nothing is ever held back
                ks.Forwarding.judge = lambda self, late, took, now: None
                best = play().fps(5)
            finally:
                ks.Forwarding.judge = brake
            # The longer way is just beyond 8 frames. The game is not at full speed then, and the server takes that
            # for a jam until it has seen a few answers: about 2 fps, with or without a told limit.
            r.game("%s, %d players, limit %d" % (what, n, limit), play(), fps=best - (3 if limit == 8 else 1),
                   during=(5, None))
            r.lines[-1] += ", %.1f without the brake" % best


@scenario()
def stops(r, long):
    """A link that stops for 1 to 11 s: packets lost, or delivered late all at once."""
    for seconds in (1, 4, 11) if not long else (1, 2, 4, 5, 8, 11):
        for way in (True, "up", "down"):
            g = Game([Console(gone=during(5, seconds, way, False))] + others(2)).play(15 + seconds)
            r.game("%d s, all lost%s" % (seconds, "" if way is True else ", only " + way), g,
                   end=5 + seconds, healed=2, standstill=seconds + .7)
        g = Game([Console(radio=during(5, seconds, 0))] + others(2)).play(20 + seconds)
        r.game("%d s, all late" % seconds, g, end=5 + seconds, healed=5, standstill=seconds + 1)


@scenario()
def bursts(r, long):
    """Every 5 s all packets of one player are lost for 0.3 s; and much loss all the time."""
    g = Game([Console(gone=lambda t: t % 5 < .3)] + others(2)).play(60 if long else 25)
    r.game("0.3 s lost every 5 s", g, fps=55, during=(1, None), standstill=.6, jams=0)
    g = Game([Console(loss=.5)] + others(1)).play(60 if long else 20)
    r.game("half of all packets lost", g, fps=54, during=(1, None), standstill=.8)


@scenario(host=False)
def moves(r, long):
    """The router gives a player another address during the game."""
    g = Game([Console(moves=(5, 5.05, 8, 11))] + others(3)).play(16)
    r.game("4 new addresses", g, fps=57, during=(1, None), standstill=.5)


@scenario()
def heavy(r, long):
    """Frames that take one console far too long, as in the busiest moments of the game."""
    for ms, every in ((20, 10), (50, 60), (100, 120), (500, 600)):
        slow = Console(still=lambda n, ms=ms, every=every: ms if n % every == 0 else 0)
        g = Game([slow] + others(2, 40)).play(60 if long else 25)
        share = every * TICK / (every * TICK + ms)
        r.game("%d ms more every %d ticks" % (ms, every), g, fps=60 * share - 3.5,
               during=(2, None), standstill=ms / 1000 + .35)


@scenario()
def slow_console(r, long):
    """One console runs at half speed for the whole game: the others follow it evenly."""
    g = Game([Console(speed=.5, limit=8, told=4)] + others(2)).play(30)
    r.game("30 ticks a second", g, fps=27, during=(3, None), standstill=.6)


@scenario()
def leaving(r, long):
    """Players leave or vanish at the worst moment, also while another one's link is jammed."""
    g = Game([Console(), Console(delay=50, leaves=5)] + others(2)).play(12)
    r.game("one leaves", g, fps=58, during=(1, None), standstill=.4, removed=1)
    g = Game([Console(), Console(delay=50, vanishes=5)] + others(2)).play(22)
    r.game("one vanishes", g, end=17, healed=2, standstill=12.6, removed=1)
    g = Game([Console(delay=1, radio=during(5, 15, 70)), Console(delay=70, leaves=10, loss=.05),
              Console(delay=70, loss=.05)]).play(40)
    r.game("one leaves during a jam", g, end=20, healed=9, standstill=None if HOST else 6, removed=1)
    g = Game([Console(delay=1, radio=during(5, 15, 70), leaves=10)] + others(2, 70)).play(25)
    r.game("the jammed one leaves", g, end=16, healed=3, removed=1)


@scenario(host=False)
def goodbye(r, long):
    """A player who is removed and misses the first messages about it still learns it soon."""
    deaf = Console(gone=during(5, 13, True, False))
    g = Game([deaf] + others(2)).play(22)
    r.game("timed out behind a dead link", g, removed=1, end=18, healed=1)
    r.limit(deaf.info[STATE] in (ENDED, ENDED - 1, ENDED - 2), "goodbye: still plays alone")
    for i in range(3):
        relay = ks.Relay(lambda data, addr: sent.append(data), seeded_bytes(random.Random(i)))
        sent = []
        relay.handle(hello(1), ("10.0.0.1", 1), 1.0)
        token = Packet(sent[-1]).token
        relay.handle(pack(PING, 0, token, bytes(4)), ("10.0.0.1", 1), 1.0)
        relay.tick(14.0)
        relay.repeat_goodbyes(14.1)
        relay.repeat_goodbyes(14.2)
        sent.clear()
        for ms in range(1000):          # 60 packets a second; an answer twice a second
            relay.handle(pack(PING, 0, token, bytes(4)), ("10.0.0.1", 1), 15.0 + ms / 60)
        answers = [Packet(d).type for d in sent]
        r.limit(set(answers) == {BYE} and 30 <= len(answers) <= 35,
                "goodbye: %d answers to 1000 late packets" % len(answers))


@scenario(host=False)
def flood(r, long):
    """3000 foreign, cut and repeated packets a second during a game."""
    def foreign(game):
        rng = game.rng
        for _ in range(3):
            addr = ("10.9.%d.%d" % (rng.randrange(256), rng.randrange(256)), rng.randrange(65536))
            how = rng.randrange(6)
            if how == 0:
                yield bytes(rng.getrandbits(8) for _ in range(rng.randrange(200))), addr
            elif how == 1:
                yield hello(rng.getrandbits(32)), addr
            elif how == 2:
                yield hello(rng.getrandbits(32), version=rng.randrange(4)), addr
            elif game.recorded:
                data = bytearray(rng.choice(game.recorded))
                if how == 3:            # a real packet once more, from its real sender
                    addr = game.consoles[data[6] % len(game.consoles)].addr
                elif how == 4:          # one that was cut short
                    addr = game.consoles[data[6] % len(game.consoles)].addr
                    del data[rng.randrange(len(data)):]
                else:                   # and one with another token
                    data[8 + rng.randrange(8)] ^= 1 << rng.randrange(8)
                yield bytes(data), addr
    players = [Console(delay=25, jitter=10, loss=.01) for _ in range(4)]
    g = Game(players, foreign=foreign).play(120 if long else 12)
    # A copy of a PONG whose original was lost looks like a late one, so a few may be mistaken.
    r.game("4 players", g, fps=58.5, during=(1, None), standstill=.3, jams=3)
    r.limit(g.packets["to strangers"] <= g.packets["foreign"], "flood: answers more than it gets")
    r.limit(len(g.relay.joining) <= ks.MAX_JOINING, "flood: remembers too many strangers")
    r.lines[-1] += ", %.0f ms of server time a second" % (
        sum(s["server_ms"] for s in g.seconds) / len(g.seconds))


@scenario()
def transfer(r, long):
    """The save is sent over a bad link: the game must start."""
    for loss, delay in ((0, 25), (.2, 100)):
        g = Game([Console(delay=delay) for _ in range(4)], save=65536)
        g.lost = lambda c, way, g=g, loss=loss: g.rng.random() < loss      # from the first packet on
        g.start()
        r.lines.append("%d %% loss, %d ms: starts after %.1f s" % (loss * 100, delay, g.now / 1000))
        r.limit(g.now < 15000, "transfer: took %.1f s" % (g.now / 1000))


def size_of(thing, seen=None):
    """Bytes held by the server's objects."""
    seen = seen if seen is not None else set()
    if id(thing) in seen or callable(thing) or isinstance(thing, (type, int, float, str)):
        return 0
    seen.add(id(thing))
    size = sys.getsizeof(thing)
    if isinstance(thing, dict):
        return size + sum(size_of(k, seen) + size_of(v, seen) for k, v in list(thing.items()))
    if isinstance(thing, (list, tuple, set, collections.deque)):
        return size + sum(size_of(v, seen) for v in thing)
    if hasattr(thing, "__dict__"):
        return size + size_of(vars(thing), seen)
    return size


@scenario()
def hour(r, long):
    """A long game (quick: 20 minutes, long: 1 hour) with some trouble: no growth, no slow-down."""
    minutes = 60 if long else 20
    trouble = lambda t: 60 if t % 300 > 280 else None
    players = [Console(delay=10, radio=trouble, loss=.01)] + others(3, 50, jitter=10, loss=.01)
    g = Game(players)
    sizes, sweep = [], []

    def watch(game):
        if not HOST and len(game.seconds) % 60 == 0:
            sizes.append(size_of(game.relay))
            sweep.append(sum(s["server_ms"] for s in game.seconds[-60:]))
    g.play(60 * minutes, watch)
    good = [s["fps"] for i, s in enumerate(g.seconds) if i % 300 < 280 and i % 300 > 10]
    r.game("%d minutes, 4 players" % minutes, g)
    r.lines[-1] += ", %.1f fps outside the jams" % (sum(good) / len(good))
    r.limit(sum(good) / len(good) > 58.5, "hour: %.1f fps outside the jams" % (sum(good) / len(good)))
    if sizes:
        r.lines.append("server memory: %d KB after 2 minutes, %d KB at the end"
                       % (sizes[1] / 1024, sizes[-1] / 1024))
        r.limit(sizes[-1] < sizes[1] * 1.3 + 20000, "hour: the server's memory grows")
        r.limit(sweep[-1] < sweep[1] * 2 + 50, "hour: the server gets slower")


@scenario(host=False)
def socket(r, long):
    """The server as a program, real packets on this computer: its work per packet, 4 players."""
    import test_process
    server = test_process.Server()
    try:
        took, load, lost = drive(server, 20 if long else 5)
    finally:
        server.stop()
    took.sort()
    middle, late = took[len(took) // 2] * 1000, took[int(len(took) * .99)] * 1000
    r.lines.append("a packet passes in %.2f ms (99 %%: %.2f ms); a game with 4 players takes %.1f %% "
                   "of one processor" % (middle, late, load * 100))
    # So a computer 10 times slower still has most of its time left.
    r.limit(load < .04, "socket: %.1f %% of this processor" % (load * 100))
    r.limit(middle < 1, "socket: half of the packets take more than %.1f ms" % middle)
    r.limit(lost == 0, "socket: %d packets lost" % lost)


def drive(server, seconds):
    """Four players who send 60 INPUTs a second. Returns times, processor share, lost packets."""
    from test_process import join, udp_socket
    target = ("127.0.0.1", server.port)
    socks = [udp_socket() for _ in range(4)]
    try:
        for s in socks:
            s.settimeout(2)
        tokens = [join(s, server.port, i).token for i, s in enumerate(socks)]

        def send(i, kind, body):
            socks[i].sendto(pack(kind, i, tokens[i], body), target)

        def wait(i, kind):
            while True:
                p = Packet(socks[i].recv(2048))
                if p.type == kind:
                    return p
        save = b"s" * 100
        send(0, START_REQ, start_req_body(save))
        send(0, SAVE_CHUNK, chunk_body(save, 0))
        wait(0, SAVE_ACK)
        for i in (1, 2, 3):
            send(i, SAVE_ACK, save_ack_body(zlib.crc32(save), 1))
        game = wait(0, START).game_id
        for s in socks:
            s.setblocking(False)
        took, got, frames = [], 0, 60 * seconds
        before, begin = processor_time(server.process.pid), time.perf_counter()
        for frame in range(frames):
            while time.perf_counter() < begin + frame / 60:
                time.sleep(.0005)
            first = max(0, frame - 7)
            for i in range(4):
                sent = time.perf_counter()
                send(i, INPUT, input_body(game, first, [f & 1023 for f in range(first, frame + 1)],
                                          ack=(first,) * 4))
                waiting = {j for j in range(4) if j != i}
                while waiting and time.perf_counter() < sent + .25:
                    for j in list(waiting):
                        try:
                            data = socks[j].recv(2048)
                        except BlockingIOError:
                            continue
                        if data[5] == PING:
                            send(j, PONG, data[16:])
                        elif data[5] == INPUT and data[6] == i:
                            waiting.discard(j)
                            took.append(time.perf_counter() - sent)
                            got += 1
        used = processor_time(server.process.pid) - before
        return took, used / (time.perf_counter() - begin), 12 * frames - got
    finally:
        for s in socks:
            s.close()


def processor_time(pid):
    """Seconds of processor time a program has used."""
    text = subprocess.run(["ps", "-o", "time=", "-p", str(pid)], capture_output=True, text=True,
                          check=True).stdout.strip()
    seconds = 0.0
    for part in text.replace("-", ":").split(":"):
        seconds = seconds * 60 + float(part)
    return seconds


@scenario(long=True)
def random_links(r, long):
    """Random links, consoles, gaps and new addresses: nobody lost, no DESYNC, all recover.
    KATAM_GAMES=5000:10000 plays these instead of the first 200."""
    first, last = map(int, os.environ.get("KATAM_GAMES", "0:200").split(":"))
    for seed in range(first, last):
        rng = random.Random(seed)
        players = []
        for _ in range(rng.randrange(2, 5)):
            start, length = rng.uniform(1, 8), rng.uniform(.2, 11)
            bad = rng.choice([None, None, "gone", "radio"])
            way = rng.choice([True, True, "up", "down"])
            players.append(Console(
                delay=rng.uniform(1, 60), jitter=rng.uniform(0, 30), loss=rng.choice([0, .02, .05]),
                gone=during(start, length, way, False) if bad == "gone" else None,
                radio=during(start, length, rng.choice([0, 30, 60, 90])) if bad == "radio" else None,
                # Some come back with a new address, as after a new socket. Local wireless has none.
                moves=[start + length * rng.random()] if bad and rng.random() < .5 and not HOST else (),
                limit=rng.choice([4, 6, 12, 12, 12])))
            if players[-1].limit == 6:  # an Old 3DS
                players[-1].limit, players[-1].told = 8, 4
        g = Game(players, seed).play(40)
        slowest = sum(sorted((c.delay + c.jitter / 2 for c in players))[-2:])
        limit = min(c.limit for c in players)
        if slowest < limit * 11:        # else these players are too far apart for full speed
            r.limit(g.fps(32, None) >= 55, "game %d: %.1f fps long after the trouble"
                    % (seed, g.fps(32, None)))
        r.limit(not any(c.info[DESYNCED] for c in players), "game %d: DESYNC" % seed)
        r.limit(not any(c.info[BAD_INPUTS] for c in players), "game %d: wrong inputs" % seed)
        r.limit(not any(c.info[DROPPED] for c in players), "game %d: a player was removed" % seed)
    r.lines.append("%d games of 40 s" % (last - first))


# ---- running them ----------------------------------------------------------

def use_host():
    global HOST
    import test_host
    HOST = True
    test_host.HostRelay.lib = test_host.HostRelay.lib or test_host.load_library()
    ks.Relay = test_host.HostRelay


def run(name, long=False, verbose=False, host=False):
    if host and not HOST:
        use_host()
    result, begin = Result(name, verbose), time.perf_counter()
    try:
        SCENARIOS[name][0](result, long)
    except Exception as error:          # a scenario that breaks off has failed
        result.broken.append("%s: %s: %s" % (name, type(error).__name__, error))
    return name, result.lines, result.broken, time.perf_counter() - begin


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("names", nargs="*", metavar="scenario")
    parser.add_argument("--long", action="store_true", help="the long form")
    parser.add_argument("--host", action="store_true", help="net/host.c instead of the server")
    parser.add_argument("--list", action="store_true", help="show all scenarios")
    parser.add_argument("--shared", action="store_true", help="without `socket`: it measures a computer that nobody else uses")
    parser.add_argument("-v", action="store_true", help="every second of every game")
    parser.add_argument("-j", type=int, default=3, metavar="N", help="programs at once (3)")
    options = parser.parse_args()
    if options.list:
        for name, (function, long, host) in SCENARIOS.items():
            print("%-13s %s%s%s" % (name, function.__doc__.split("\n")[0], " (only --long)" * long,
                                    "" if host else " (not --host)"))
        return 0
    unknown = [n for n in options.names if n not in SCENARIOS]
    if unknown:
        parser.error("no scenario %s; see --list" % ", ".join(unknown))
    if not COMPILER:
        parser.error("needs a C compiler")
    names = options.names or [n for n, (_, long, host) in SCENARIOS.items()
                              if (options.long or not long) and (host or not options.host)
                              and not (options.shared and n == "socket")]
    load_library()
    if options.host:                    # build it once here: the programs below would all do it at once
        import test_host
        test_host.load_library()
    begin, broken = time.perf_counter(), []
    # Times are only true if nothing else runs, so `socket` comes last and alone.
    alone = [n for n in names if n == "socket"]
    with concurrent.futures.ProcessPoolExecutor(max(1, options.j)) as pool:
        for group in ([n for n in names if n not in alone], alone):
            for name, lines, bad, took in pool.map(run, group, *(
                    [value] * len(group) for value in (options.long, options.v, options.host))):
                print("%-13s %s  (%.0f s)" % (name, "FAILED" if bad else "ok", took))
                for line in lines:
                    print("    " + line)
                for line in bad:
                    print("  ! " + line)
                sys.stdout.flush()
                broken += bad
    print("%s, %.0f s" % ("%d LIMITS BROKEN" % len(broken) if broken else "All ok",
                          time.perf_counter() - begin))
    return 1 if broken else 0


if __name__ == "__main__":
    sys.exit(main())
