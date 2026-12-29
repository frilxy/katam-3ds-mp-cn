#!/usr/bin/env python3
"""Play whole sessions with several net_peer processes against the real server.

usage: net_test.py <net_peer> <katam_server.py> [seconds per game] [only cases with this text]
Everything stays on 127.0.0.1. A proxy between peers and server adds delay,
jitter and loss. Starts and stops its own processes only.
"""
import atexit, concurrent.futures, glob, heapq, os, random, re, select, signal, socket, subprocess, sys, tempfile, threading, time

from net_proxy import Proxy, udp

PEER, SERVER = sys.argv[1:3]
ENV = dict(os.environ, ASAN_OPTIONS="abort_on_error=0:allocator_may_return_null=1")
FRAMES = int(float(sys.argv[3]) * 60) if len(sys.argv) > 3 else 1800

ERRORS = {
    "protocol": "The server has a different version.",
    "rom": "You have different ROMs.",
    "build": "You have different versions.",
    "full": "The game is full.",
    "started": "The game has already started.",
    "tag": "This name isn't allowed.",
    "other": "The server refused the connection: Because of the test",
    "silent": "No answer from the server.",
    "lost": "Connection lost.",
    "closed": "The server was closed.",
    "memory": "Not enough memory. Restart the console.",
    "save": "The host's save is damaged.",
    "removed": "Connection lost.",
    "restarted": "The server was restarted.",
}

started, starting, ending = [], threading.Lock(), False


def start(command, **options):
    with starting:
        if ending:
            raise RuntimeError("the test is ending")
        started.append(subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, **options))
        return started[-1]


def end_all():  # nothing is left behind by a case that failed or a test that was stopped
    global ending
    with starting:
        ending = True
    for p in started:
        if p.poll() is None:
            p.kill()
            p.wait()


def stopped(sig, _):
    # A new thread: the signal can arrive while this one holds the lock in start().
    threading.Thread(target=lambda: (end_all(), os._exit(128 + sig))).start()


atexit.register(end_all)
for sig in signal.SIGINT, signal.SIGTERM, signal.SIGHUP:
    signal.signal(sig, stopped)


class Game:
    def __init__(self, delay=0, jitter=0, loss=0):
        with udp() as s:
            port = self.server_port = s.getsockname()[1]
        self.serve()
        self.proxy = Proxy(port, delay, jitter, loss) if delay or jitter or loss else None
        if self.proxy:
            self.proxy.start()
        self.port, self.peers = self.proxy.port if self.proxy else port, []

    def serve(self):
        self.server = start([sys.executable, "-u", SERVER, "--bind", "127.0.0.1", "--port", str(self.server_port)])
        self.said = []
        self.reader = threading.Thread(target=self.read, args=(self.server.stdout, self.said), daemon=True)
        self.reader.start()
        self.wait(lambda: any("Press Ctrl-C" in x for x in self.said))

    @staticmethod
    def read(out, said):
        for line in out:
            said.append(line)

    @staticmethod
    def wait(done):
        end = time.monotonic() + 10
        while not done() and time.monotonic() < end:
            time.sleep(0.02)

    def join(self, tag, program=None, **options):
        """Until the server has an answer for it: the places are given in this order, also on a busy computer."""
        answers = lambda: sum(" joined" in x or "Refused" in x for x in self.said)
        before = answers()
        self.peers.append(start_peer(self.port, tag, program or PEER, **options))
        self.wait(lambda: answers() > before)
        time.sleep(0.2)                 # and the others know of it
        return self.peers[-1]

    def finish(self, timeout):
        outs = [collect(p, timeout) for p in self.peers]
        if self.proxy:
            self.proxy.stop = True
            self.proxy.join()
        if self.server.poll() is None:
            self.server.send_signal(signal.SIGINT)
        self.server.wait(10)
        self.reader.join(10)
        return outs, "".join(self.said)


def start_peer(port, tag, program=PEER, **options):
    args = [x for k, v in options.items() for x in ("--" + k.replace("_", "-"), str(v))]
    return start([program, str(port), tag, *args], env=ENV)


def collect(p, timeout):
    try:
        return p.communicate(timeout=timeout)[0]
    except subprocess.TimeoutExpired:
        p.kill()
        return p.communicate()[0] + "BAD timeout\n"


def expect(ok, what, outs, log=""):
    if not ok:
        raise AssertionError("%s\n%s\nserver:\n%s" % (what, "\n---\n".join(o[-3000:] for o in outs), log[-1500:]))


def hashes(out):
    return dict(re.findall(r"^HASH (\d+) (\w+)", out, re.M))


def healthy(outs, log):
    for o in outs:
        expect("BAD" not in o and "ERROR:" not in o and "runtime error" not in o, "a peer reports a fault", outs, log)
    expect("Traceback" not in log, "the server crashed", outs, log)


def play(count, last=None, frames=None, **net):
    """A whole game. `last`: options for the last peer only, who then leaves early."""
    frames, last = frames or FRAMES, last or {}
    g = Game(**net)
    for i in range(count):
        options = dict(players=count, frames=frames, save=10 + i)
        g.join("Peer%d" % (i + 1), **options, **(last if i == count - 1 else {}))
    outs, log = g.finish(frames / 59 + 40)
    healthy(outs, log)
    stay = outs[:-1] if last else outs
    for i, o in enumerate(outs):
        expect("START mask %d save 10\n" % (2**count - 1) in o, "the save of player 1 is shared", outs, log)
        expect("slot %d leader 0 players %s" % (i, " ".join("%d=Peer%d" % (k, k + 1) for k in range(count))) in o,
               "names and places", outs, log)
    for o in stay:
        expect("DONE" in o and re.search(r"REPLAY \d+ hashes, 0 wrong", o), "replay without rollback", outs, log)
        expect(str(frames) in hashes(o), "reached the last frame", outs, log)
        expect("new socket" not in o, "a good connection keeps its socket", outs, log)
    first = hashes(outs[0])
    for o in outs[1:]:
        both = first.keys() & hashes(o).keys()
        expect(both and all(first[f] == hashes(o)[f] for f in both), "equal hashes", outs, log)
        for i in range(count, 4):
            expect("NAMED %d CPU in frame 0\n" % i in o, "a free place is named CPU from the start", outs, log)
    if last:
        for o in stay:
            shown, switch = (int(re.search(r"^%s (\d+)" % (w % (count - 1)), o, re.M)[1]) for w in ("NAMED %d CPU in frame", "CPU %d"))
            expect(switch <= shown <= switch + 14, "who left is named CPU from the switch on", outs, log)
        cpu = {re.search(r"^CPU %d (\d+)" % (count - 1), o, re.M)[1] for o in stay}
        expect(len(cpu) == 1, "one switch frame", outs, log)
    s = [re.search(r"rollbacks (\d+) replayed (\d+) max (\d+) stalls (\d+) waits \d+ ping (-?\d+) fps ([\d.]+)", o) for o in stay]
    return "hash %s at frame %d; rollbacks %s, deepest %s, stalls %s, ping %s, fps %s" % (
        first[str(frames)][:8], frames, *("/".join(m[i] for m in s) for i in (1, 3, 4, 5, 6)))


def colours():
    """Everybody starts with the same colours, only with those that player 1's save has and the extra ones, and the Old 3DS says 4."""
    g = Game(delay=80, jitter=20, loss=10)
    for i, colour in enumerate((3, 13, 7, 23)):
        g.join("Peer%d" % (i + 1), players=4, frames=600, colour=colour, paints=1 << 3 | 1 << 13 if not i else 0x3FFF,
               **(dict(rollback=8, told=4) if i > 1 else {}))
    outs, log = g.finish(60)
    healthy(outs, log)
    for o in outs:
        expect("COLOURS 3 13 255 23 limits 12 12 4 4\n" in o, "the same colours everywhere", outs, log)
        expect(re.search(r"REPLAY \d+ hashes, 0 wrong", o), "replay without rollback", outs, log)
    return "3 13 own 23"


def leave_at_any_time():
    """Everybody leaves at another moment. What was confirmed by then is on each card, and nothing else ever was."""
    games = lost = never = writes = 0
    for delay in (30, 100, 160):
        g = Game(delay=delay, jitter=10, loss=1)
        for i in range(2):
            g.join("Peer%d" % (i + 1), players=2, frames=60000, games=10, leave_at=130 + 7 * i, leave_step=11)
        outs, log = g.finish(150)
        for o in outs:
            found = re.findall(r"^CARD (\d+) writes, (\d+) never true, (SAVE LOST|whole)", o, re.M)
            expect(len(found) == 10, "ten games", outs, log)
            games += len(found)
            writes += sum(int(f[0]) for f in found)
            never += sum(int(f[1]) for f in found)
            lost += sum(f[2] != "whole" for f in found)
        healthy(outs, log)
    expect(not lost and not never, "%d of %d games lost a save, %d writes of %d were never true" % (lost, games, never, writes), [])
    return "%d games, %d writes, nothing lost" % (games, writes)


def odd_saves():
    """A changed player 1 sends a save that a console of this build never sends: the others refuse it before the start."""
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(SERVER)), "tests"))
    import helpers
    good = subprocess.run([PEER, "0", "Me", "--print-save", "1"], stdout=subprocess.PIPE, env=ENV).stdout
    expect(len(good) == 32768, "a save to begin with", [str(len(good))])

    def changed(*at):
        b = bytearray(good)
        for i in at:
            b[i] ^= 0x55
        return bytes(b)

    file = 24 + 300                         # the first file's data; its second copy lies 788 bytes later
    saves = [("whole", good, True), ("elsewhere", changed(0x7100), True), ("second copy", changed(file + 788), True),
             ("first copy", changed(file), False), ("both copies", changed(file, file + 788), False),
             ("last file", changed(24 + 4 * 788 + 300, 24 + 5 * 788 + 300), False), ("head", changed(10, 22), False),
             ("blank", b"\xff" * 32768, False), ("noise", random.Random(1).randbytes(32768), False),
             ("short", good[:-1], False), ("long", good + good, False)]
    for name, save, fine in saves:
        g = Game()
        with udp() as s:
            s.connect(("127.0.0.1", g.port))
            s.setblocking(False)

            def send(data):
                if data[5] == helpers.HELLO:
                    data = helpers.hello(77, b"\1" * 20, b"\1" * 16, b"Host")
                s.send(data)

            host = helpers.SimClient(0, send, save, 3)
            for i in range(2):
                if i == 0:                  # the host gets the first place
                    while host.token is None:
                        host.step(time.monotonic())
                        time.sleep(0.05)
                        for data in iter(lambda: receive(s), None):
                            host.receive(data)
                g.join("Peer%d" % (i + 2), players=9, frames=60000, leave_at=60)
            end = time.monotonic() + 15
            while time.monotonic() < end and any(p.poll() is None for p in g.peers):
                for data in iter(lambda: receive(s), None):
                    host.receive(data)
                host.step(time.monotonic())
                time.sleep(0.016)
            outs, log = g.finish(5)
        healthy(outs, log)
        for o in outs:
            if fine:
                expect("START mask 7 save 7\n" in o, "%s: accepted" % name, outs, log)
            else:
                expect("START" not in o, "%s: no game begins" % name, outs, log)
                one_error(o, "save", [log])
        if not fine:
            expect(host.start is None, "%s: nor for player 1" % name, outs, log)
            expect(log.count("left because of an error") == 2, "%s: the server is told at once" % name, outs, log)
    g = Game()                              # player 1 of this build does not even ask
    g.join("Peer1", players=2, spoil=324)
    g.join("Peer2", players=9, frames=60)
    time.sleep(2)
    g.server.send_signal(signal.SIGINT)
    outs, log = g.finish(10)
    healthy(outs, log)
    expect("NOT SENT, state 2\n" in outs[0] and "STATE 3" not in outs[1] and "started the game" not in log, "never sent", outs, log)
    return "%d saves, %d refused by all before the start" % (len(saves), sum(not s[2] for s in saves))


def receive(s):
    try:
        return s.recv(2048)
    except OSError:
        return None


def desync(missed=False):
    """missed: player 1 never gets the message itself, as in a gap in the connection."""
    g = Game(delay=40)
    if missed:
        g.proxy.lose = lambda who, data, up: not up and data[5] == 16 and who == g.proxy.players[0]
    for i in range(2):
        g.join("Peer%d" % (i + 1), players=2, frames=900, **({"corrupt_at": 300} if i else {}))
    outs, log = g.finish(60)
    frames = [re.findall(r"^EVENT 12 (\d+) 3 ", o, re.M) for o in outs]
    expect(len(frames[0]) == 1 and frames[0] == frames[1], "both log it once, with the same frame", outs, log)
    for i, o in enumerate(outs):
        expect(" desyncs 1\n" in o, "both consoles know of it", outs, log)
        expect(re.search(r"^EVENT \d+ \d+ %s desync: last frame" % ("0" if missed and not i else "[1-9]"), o, re.M), "who differs", outs, log)
        expect("DONE" in o, "play goes on", outs, log)
    return "first at frame " + frames[0][0]


def desync_in_logs():
    """The same from the log files of both consoles, as tools/diag.py reads them."""
    peer = PEER + "_log"
    if not os.path.exists(peer):
        return "SKIPPED, no " + os.path.basename(peer)
    with tempfile.TemporaryDirectory() as top:
        g, dirs = Game(delay=60, jitter=5, loss=1), [os.path.join(top, "p%d" % (i + 1)) for i in range(2)]
        for i, d in enumerate(dirs):
            os.mkdir(d)
            g.join("Peer%d" % (i + 1), peer, players=2, frames=600, log=d, **({"corrupt_at": 305, "part": 4} if i else {}))
        outs, log = g.finish(60)
        healthy(outs, log)
        files = [glob.glob(os.path.join(d, "**", "*.kdg"), recursive=True) for d in dirs]
        expect(all(len(f) == 1 for f in files), "one log each: %s" % files, outs, log)
        tool = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../tools/diag.py")
        said = subprocess.run([sys.executable, tool, "compare", files[0][0], files[1][0]], stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True, env=ENV).stdout
        expect("First difference at frame 360, equal at frame 300." in said and "Different regions: piece4\n" in said
               and "The inputs are the same" in said, "diag.py names the place", [said, *outs], log)
    return "diag.py compare: frame 360, only the damaged part, equal inputs"


def one_error(out, name, others=()):
    expect("ERROR %s\n" % ERRORS[name] in out, "message for " + name, [out, *others])


def refusals():
    g = Game()
    for i in range(3):
        g.join("Peer%d" % (i + 1), players=4, frames=900)
    for name, options in (("rom", {"rom": 2}), ("build", {"build": 2})):
        one_error(collect(start_peer(g.port, "Odd", **options), 10), name)
    g.join("Peer4", players=5, frames=900)
    time.sleep(3)
    late = collect(start_peer(g.port, "Late"), 10)
    outs, log = g.finish(60)
    one_error(late, "started", outs)
    healthy(outs, log)
    # Five in a lobby where nobody starts.
    g = Game()
    for i in range(4):
        g.join("Peer%d" % (i + 1), players=5)
    one_error(collect(start_peer(g.port, "Fifth"), 10), "full")
    g.server.send_signal(signal.SIGINT)
    outs, log = g.finish(20)
    for o in outs:
        one_error(o, "closed", [log])
    return "rom, build, started, full, closed in the lobby"


def odd_answers():
    """Reasons the real server does not give to this client, and silence."""
    s = udp()
    s.settimeout(5)
    for reason, name in ((1, "protocol"), (6, "tag"), (99, "other")):
        p = start_peer(s.getsockname()[1], "Me")
        hello, addr = s.recvfrom(2048)
        text = b"Because of the test"
        s.sendto(b"KAMP\1\3\xff\0" + bytes(8) + hello[16:20] + bytes([reason, len(text)]) + text.ljust(64, b"\0"), addr)
        one_error(collect(p, 10), name)
        s.setblocking(False)
        try:
            while s.recvfrom(2048):
                pass
        except BlockingIOError:
            s.settimeout(5)
    one_error(collect(start_peer(s.getsockname()[1], "Me"), 10), "silent")
    s.close()
    return "protocol, nametag, unknown reason, no answer"


def server_ends(how):
    g = Game()
    for i in range(2):
        g.join("Peer%d" % (i + 1), players=2, frames=60000)
    time.sleep(3)
    g.server.send_signal(how)
    outs, log = g.finish(20)
    for o in outs:
        one_error(o, "closed" if how == signal.SIGINT else "lost", [log])
        expect("DONE" in o and " 0 wrong" in o, "clean end", outs, log)
    return "told and stopped"


def frozen():
    g = Game()
    for i in range(2):
        g.join("Peer%d" % (i + 1), players=2, frames=900)
    time.sleep(3)
    g.peers[1].send_signal(signal.SIGSTOP)
    time.sleep(14)
    g.peers[1].send_signal(signal.SIGCONT)
    outs, log = g.finish(60)
    one_error(outs[1], "removed", [outs[0], log])
    expect(re.search(r"^CPU 1 \d+", outs[0], re.M) and " 0 wrong" in outs[0], "the other plays on", outs, log)
    return "removed after 12 s, the other played on"


def short_break(how):
    """A connection breaks: the program stands still for a while (frozen), the socket never works again in both
    directions (socket) or only up (up), or nothing passes and then all of it comes late (late)."""
    g = Game(delay=40, jitter=5)
    for i in range(3):
        g.join("Peer%d" % (i + 1), players=3, frames=900)
    time.sleep(5)
    if how == "frozen":
        g.peers[1].send_signal(signal.SIGSTOP)
        time.sleep(9)
        g.peers[1].send_signal(signal.SIGCONT)
    elif how == "late":
        others = {a for i, a in enumerate(g.proxy.players) if i != 1}
        g.proxy.late = lambda who: who not in others        # new sockets of this console too
        g.proxy.lose = lambda who, data, up: up and who not in others
        time.sleep(10.5)
        g.proxy.lose = None
        g.proxy.go_on(150)
    else:
        old = g.proxy.players[1]
        g.proxy.lose = lambda who, data, up: who == old and (up or how == "socket")
    outs, log = g.finish(60)
    healthy(outs, log)
    news = [int(k) for o in outs for k in re.findall(r"^EVENT \d+ (\d+) \d+ no connection, new socket", o, re.M)]
    expect("nothing heard" not in log and all("DONE" in o and hashes(o)["900"] == hashes(outs[0])["900"] for o in outs), "all play on", outs, log)
    if how in ("socket", "up"):
        expect(news == [1], "one new socket on one console", outs, log)
    return "all three play on, %d new sockets" % len(news)


def host_changes():
    """The host goes while the lobby is open: the next one is told so, the other one who it is, and the game starts."""
    g = Game()
    gone = g.join("Peer1", players=5)
    for i in range(2):
        g.join("Peer%d" % (i + 2), players=2 + (i == 0), frames=300)
    time.sleep(3)
    gone.kill()
    time.sleep(7) # in a lobby a silent player is held for 5 s
    g.join("Peer4", players=3, frames=300)
    outs, log = g.finish(60)
    healthy(outs[1:], log)
    said = [re.findall(r"^NOTICE (.*)$", o, re.M) for o in outs[1:]]
    # Peer4 gets the free place, the first one, and with it the start. That can come before the others have shown the message.
    expect([x[:1] for x in said] == [["You're the host now."], ["Peer2 is the host now."], []], "told who the host is: %s" % said, outs, log)
    expect(all(x[1:] in ([], ["Peer4 is the host now."]) for x in said), "and of nothing else: %s" % said, outs, log)
    expect(all("REPLAY" in o and " 0 wrong" in o for o in outs[1:]), "and the game starts", outs, log)
    return "told, and the game started"


def host_gone_in_start():
    """The same while the save of the first host is on its way."""
    g = Game()
    g.join("Quitter", players=3, quit_start=1)
    for i in range(2):
        g.join("Peer%d" % (i + 2), players=2, frames=300, save=20 + i)
    outs, log = g.finish(60)
    healthy(outs[1:], log)
    said = [re.findall(r"^NOTICE (.*)$", o, re.M) for o in outs[1:]]
    expect(said == [["You're the host now."], ["Peer2 is the host now."]], "told who the host is: %s" % said, outs, log)
    expect(all("save 20\n" in o and "REPLAY" in o and " 0 wrong" in o for o in outs[1:]), "and the game starts with the save of the new one", outs, log)
    return "told, and the game started"


def start_cancelled():
    g = Game()
    g.join("Peer1", players=2, frames=600)
    g.join("Quitter", quit_start=1)
    time.sleep(14) # a silent player is held for 12 s
    g.join("Peer3", players=2, frames=600, save=30)
    outs, log = g.finish(60)
    expect("NOTICE The other players left.\n" in outs[0], "told why", outs, log)
    expect("save 7\n" in outs[2] and hashes(outs[0])["600"] == hashes(outs[2])["600"], "the next start works", outs, log)
    return "told why, and the next start worked"


def sessions(outs, log, count):
    """Splits each output into its games. All of the last ones must be whole and equal."""
    healthy(outs, log)
    games = [o.split("GAME ")[1:] for o in outs]
    expect(all(len(g) == count and "DONE" in g[-1] for g in games), "%d games each" % count, outs, log)
    last = [g[-1] for g in games]
    for o in last:
        expect(re.search(r"REPLAY \d+ hashes, 0 wrong", o) and "300" in hashes(o), "the last game is whole", outs, log)
        expect(hashes(o)["300"] == hashes(last[0])["300"], "equal hashes in the last game", outs, log)
    return games


def games_in_a_row():
    g = Game(delay=60, jitter=5, loss=1)
    for i in range(2):
        g.join("Peer%d" % (i + 1), players=2, frames=300, games=4)
    outs, log = g.finish(90)
    for games in sessions(outs, log, 4):
        expect(all(" 0 wrong" in o and "ERROR" not in o for o in games), "each game is whole", outs, log)
    return "4 games on one server, nothing left behind"


def server_restarts(how):
    g = Game()
    for i in range(2):
        g.join("Peer%d" % (i + 1), players=2, frames=600, games=2)
    time.sleep(4)
    g.server.send_signal(how)
    g.server.wait(10)
    time.sleep(8 if how == signal.SIGKILL else 3)  # they are already asking again when it comes back
    g.serve()
    outs, log = g.finish(60)
    for games in sessions(outs, log, 2):
        one_error(games[0], "restarted" if how == signal.SIGKILL else "closed", [log])
    return "the same program joined the new server and played"


def many_joins():
    g = Game(delay=100, jitter=10)
    for i in range(2):
        g.join("Peer%d" % (i + 1), players=2, frames=300, joins=50 if i else 0)
    outs, log = g.finish(120)
    sessions(outs, log, 1)
    expect("nothing heard" not in log, "every slot was given back", outs, log)
    # A slot still held by an earlier join would show up as a third player.
    expect("START mask 3 " in outs[0] and "slot 1 leader 0 players 0=Peer1 1=Peer2" in outs[1], "two players", outs, log)
    n = re.search(r"^JOINS (\d+) left while connecting (\d+) in the lobby (\d+) while starting (\d+) after an error (\d+)", outs[1], re.M)
    # Refused now and then: the start with the previous self is not cancelled yet.
    expect(n and all(int(n[k]) >= 5 for k in (2, 3, 4)) and int(n[5]) <= 15, "left at different moments", outs, log)
    return "left %s connecting, %s in the lobby, %s starting, %s refused; no slot stayed taken" % n.groups()[1:]


def no_memory():
    g = Game()
    for i in range(3):
        g.join("Peer%d" % (i + 1), players=3, frames=600, **({"no_memory": 1} if i == 2 else {}))
    outs, log = g.finish(60)
    one_error(outs[2], "memory", [log])
    healthy(outs[:2], log)
    for o in outs[:2]:
        expect("CPU 2 0\n" in o and " 0 wrong" in o, "the others play on at once", outs, log)
        expect(int(re.search(r"stalls (\d+)", o)[1]) < 30, "no waiting for a timeout", outs, log)
    return "told why, the others played on"


def speed():
    g = Game(delay=60, jitter=5)
    for i in range(2):
        g.join("Peer%d" % (i + 1), players=2, frames=900, speed_from=300, **({"hitch_at": 300} if i else {}))
    outs, log = g.finish(60)
    healthy(outs, log)
    (ahead, ahead_later), (behind, behind_later) = (map(int, re.search(r"^SPEED (-?\d+) (-?\d+)", o, re.M).groups()) for o in outs)
    expect(ahead < -3000 and behind > 3000, "the one behind hurries, the other waits", outs, log)
    expect(abs(ahead_later) < -ahead / 2 and abs(behind_later) < behind / 2, "the gap closes", outs, log)
    return "ppm: behind %+d, ahead %+d; 8 s later %+d, %+d" % (behind, ahead, behind_later, ahead_later)


CASES = [
    ("2 players, no delay", play, (2,), {}),
    ("2 players, 100 ms, 2% loss", play, (2,), dict(delay=100, jitter=10, loss=2)),
    ("3 players, 100 ms, 2% loss", play, (3,), dict(delay=100, jitter=10, loss=2)),
    ("4 players, 100 ms, 2% loss", play, (4,), dict(delay=100, jitter=10, loss=2)),
    ("4 players, 150 ms, 5% loss", play, (4,), dict(delay=150, jitter=10, loss=5)),
    ("4 players, one leaves", play, (4, {"leave_at": 700}), dict(delay=100, jitter=10, loss=2)),
    ("3 players, one vanishes", play, (3, {"vanish_at": 700}), dict(delay=100, jitter=10, loss=2)),
    ("2 players, one leaves", play, (2, {"leave_at": 500}), dict(delay=60, jitter=5, loss=1)),
    ("colours, 10% loss", colours, (), {}),
    ("leaving at any time", leave_at_any_time, (), {}),
    ("odd saves", odd_saves, (), {}),
    ("desync", desync, (), {}),
    ("desync, the message is lost", desync, (True,), {}),
    ("desync, from the logs", desync_in_logs, (), {}),
    ("refusals", refusals, (), {}),
    ("odd answers", odd_answers, (), {}),
    ("server closed in play", server_ends, (signal.SIGINT,), {}),
    ("server gone in play", server_ends, (signal.SIGKILL,), {}),
    ("one console frozen for 14 s", frozen, (), {}),
    ("one console frozen for 9 s", short_break, ("frozen",), {}),
    ("one socket dead for good", short_break, ("socket",), {}),
    ("one socket dead, only up", short_break, ("up",), {}),
    ("10 s of nothing, then late", short_break, ("late",), {}),
    ("host changes", host_changes, (), {}),
    ("host gone in the start", host_gone_in_start, (), {}),
    ("start cancelled", start_cancelled, (), {}),
    ("4 games in a row", games_in_a_row, (), {}),
    ("server restarted", server_restarts, (signal.SIGINT,), {}),
    ("server gone, then back", server_restarts, (signal.SIGKILL,), {}),
    ("50 joins, then a game", many_joins, (), {}),
    ("no memory for snapshots", no_memory, (), {}),
    ("speed correction", speed, (), {}),
]
if len(sys.argv) > 4:
    CASES = [c for c in CASES if sys.argv[4] in c[0]]
bad = 0
with concurrent.futures.ThreadPoolExecutor(3) as pool:
    jobs = [(name, pool.submit(f, *a, **k)) for name, f, a, k in CASES]
    for name, job in jobs:
        try:
            print("  ok      %-28s %s" % (name, job.result()), flush=True)
        except Exception as e:
            bad += 1
            print("  FAILED  %-28s %s: %s" % (name, type(e).__name__, e), flush=True)
print("net_test: %s" % ("%d of %d failed" % (bad, len(CASES)) if bad else "all %d passed" % len(CASES)))
sys.exit(bad != 0)
