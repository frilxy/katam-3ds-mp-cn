"""Shared test tools. The packet layouts here are written out from docs/PROTOCOL.md, not
imported from the server, so a wrong layout in the server makes tests fail."""
import hashlib
import heapq
import os
import random
import re
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import zlib

SERVER_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, SERVER_DIR)

import katam_server as ks  # noqa: E402

(HELLO, WELCOME, REFUSE, LOBBY, PING, PONG, START_REQ, SAVE_CHUNK, SAVE_ACK, START,
 START_ACK, INPUT, DROP, DROP_ACK, CHECKSUM, DESYNC, BYE, INPUTS, COLOUR,
 TREASURES) = range(1, 21)
VERSION = 3
OWN = 0xFF                              # the slot's own colour
BUILD_DIR = os.environ.get("KATAM_NET_BUILD") or os.path.join(
    os.path.dirname(SERVER_DIR), "build", "net")     # for the C parts, compiled as libraries
ROM = bytes(range(20))
BUILD = bytes(range(100, 116))


def pack(kind, slot, token, body=b"", version=VERSION, magic=b"KAMP", flags=0):
    return struct.pack("<4sBBBBQ", magic, version, kind, slot, flags, token) + body


def hello(nonce=1, rom=ROM, build=BUILD, tag=b"Kirby", tag_len=None, version=VERSION, size=128,
          slot=0xFF, token=0, max_rollback=12):
    body = struct.pack("<I20s16sB12sB", nonce, rom, build,
                       len(tag) if tag_len is None else tag_len, tag, max_rollback)
    return pack(HELLO, slot, token, body, version).ljust(size, b"\0")


def start_req_body(save):
    return struct.pack("<II", len(save), zlib.crc32(save))


def chunk_total(save_len):
    return -(-save_len // 1024)


def chunk_body(save, index, crc=None):
    data = save[index * 1024:(index + 1) * 1024]
    return struct.pack("<IIHHH", zlib.crc32(save) if crc is None else crc, len(save), index,
                       chunk_total(len(save)), len(data)) + data


def save_ack_body(crc, held):
    return struct.pack("<I16s", crc, held.to_bytes(16, "little"))


def input_body(game_id, first, keys, ack=(0, 0, 0, 0), advantage=0):
    return struct.pack("<II4IbB", game_id, first, *ack, advantage, len(keys)) + struct.pack(
        "<%dH" % len(keys), *keys)


def treasures(*paints):
    """The game's 36 bytes for a save with these spray paints, and a few other things."""
    return bytes(range(1, 21)) + struct.pack("<I", sum(1 << p for p in paints)) + bytes(range(12))


def has_paint(treasures, colour):
    if colour >= 14:                    # extra ones, for everybody
        return colour <= 23
    return (treasures is not None
            and struct.unpack_from("<I", treasures, 20)[0] >> colour & 1 == 1)


def colour_body(seq, colour):
    return struct.pack("<HB", seq, colour)


def treasures_body(seq, treasures):
    return struct.pack("<HB36s", seq, treasures is not None, treasures or b"")


def checksum_body(game_id, frame, value):
    return struct.pack("<IIQ", game_id, frame, value)


class Packet:
    """A decoded packet from the server. Decoding asserts the exact length."""

    def __init__(self, data):
        assert len(data) <= 1200, "datagram too long"
        magic, version, self.type, self.slot, flags, self.token = struct.unpack_from(
            "<4sBBBBQ", data)
        assert (magic, version, flags) == (b"KAMP", VERSION, 0)
        self.body = b = data[16:]
        t = self.type
        if t == WELCOME:
            self.nonce, self.assigned, self.max_players = struct.unpack("<IBB", b)
        elif t == REFUSE:
            self.nonce, self.reason, n, text = struct.unpack("<IBB64s", b)
            assert n <= 64 and text[n:] == bytes(64 - n)
            self.text = text[:n].decode("ascii")
        elif t == LOBBY:
            v = struct.unpack("<IBBBB" + "B12s" * 4 + "4HI4s4H4HB36s", b)
            self.seq, self.state, self.present, self.leader, self.loaded = v[:5]
            self.tags = [v[6 + 2 * i][:v[5 + 2 * i]] for i in range(4)]
            self.pings, self.desync = v[13:17], v[17]
            self.colours, self.colour_seq, self.treasures_seq = list(v[18]), v[19:23], v[23:27]
            assert v[27] < 2 and (v[27] or v[28] == bytes(36))
            self.treasures = v[28] if v[27] else None
            for i, colour in enumerate(self.colours):
                assert colour == OWN or (self.present >> i & 1 and has_paint(self.treasures, colour))
        elif t in (PING, PONG):
            self.stamp, = struct.unpack("<I", b)
        elif t == SAVE_CHUNK:
            self.crc, self.save_len, self.index, self.count, n = struct.unpack_from("<IIHHH", b)
            self.data = b[14:]
            assert n == len(self.data)
        elif t == SAVE_ACK:
            self.crc, bitmap = struct.unpack("<I16s", b)
            self.held = int.from_bytes(bitmap, "little")
        elif t == START:
            self.game_id, self.seed, self.mask, pad, self.crc, *rest = struct.unpack(
                "<IIB3sI8B", b)
            self.limits, self.colours = rest[:4], rest[4:]
            for i, colour in enumerate(self.colours):
                assert colour == OWN or (self.mask >> i & 1 and colour < 24)
            assert pad == bytes(3)
        elif t == INPUT:
            v = struct.unpack_from("<II4IbB", b)
            self.game_id, self.first, self.ack, self.advantage = v[0], v[1], v[2:6], v[6]
            self.keys = struct.unpack("<%dH" % v[7], b[26:])
        elif t == INPUTS:
            self.game_id, n = struct.unpack_from("<IB", b)
            self.inputs, at = [], 5         # an INPUT for each player in it
            for _ in range(n):
                size = 22 + 2 * b[at + 22]
                self.inputs.append(Packet(data[:5] + bytes((INPUT, b[at], 0)) + data[8:16]
                                          + b[:4] + b[at + 1:at + 1 + size]))
                at += 1 + size
            assert at == len(b) and 1 < n < 4 and len({p.slot for p in self.inputs}) == n
        elif t == DROP:
            (self.game_id, self.cpu_frame, self.first, self.dropped, self.reason,
             n) = struct.unpack_from("<IIIBBB", b)
            self.keys = struct.unpack("<%dH" % n, b[15:])
        elif t == BYE:
            self.reason, = b
        elif t == DESYNC:
            v = struct.unpack("<IIB3s4Q", b)
            self.game_id, self.frame, self.present, self.hashes = v[0], v[1], v[2], v[4:]
        else:
            raise AssertionError("server sent type %d" % t)
        if t != INPUT:
            assert self.slot == 0xFF


def seeded_bytes(rng):
    return lambda n: bytes(rng.getrandbits(8) for _ in range(n))


class Player:
    def __init__(self, addr, nonce, slot, token):
        self.addr, self.nonce, self.slot, self.token = addr, nonce, slot, token


class Bench:
    """A Relay with a hand-moved clock and a list for a network."""

    def __init__(self, seed=1):
        self.now = 1000.0
        self.sent = []
        self.lines = []                 # as on the console
        self.logged = []                # as the relay wrote them
        self.relay = ks.Relay(lambda data, addr: self.sent.append((data, addr)),
                              seeded_bytes(random.Random(seed)), self.log)
        self.nonce = 0

    def log(self, text):
        self.logged.append(text)
        self.lines.append(ks.for_console(text))

    def raw(self, data, addr):
        """Deliver one datagram and return [(Packet, addr)] sent in answer."""
        self.sent.clear()
        self.relay.handle(data, addr, self.now)
        return [(Packet(d), a) for d, a in self.sent]

    def send(self, player, kind, body=b""):
        return self.raw(pack(kind, player.slot, player.token, body), player.addr)

    def tick(self, seconds=0.0):
        self.now += seconds
        self.sent.clear()
        self.relay.tick(self.now)
        return [(Packet(d), a) for d, a in self.sent]

    def run(self, seconds, alive=()):
        """Tick every 10 ms, with `alive` players pinging often. Returns all output."""
        out = []
        for i in range(round(seconds * 100)):
            if i % 50 == 0:
                for p in alive:
                    self.send(p, PING, bytes(4))
            out += self.tick(0.01)
        return out

    def knock(self, tag=b"Kirby", addr=None, **kw):
        """HELLO and WELCOME. The server has not seen the token yet."""
        self.nonce += 1
        addr = addr or ("10.0.0.%d" % self.nonce, 5000 + self.nonce)
        out = self.raw(hello(self.nonce, tag=tag, **kw), addr)
        w = only(out, WELCOME)
        return Player(addr, self.nonce, w.assigned, w.token)

    def join(self, *args, **kw):
        player = self.knock(*args, **kw)
        self.send(player, PING, bytes(4))
        return player

    def begin(self, count=2, save=b"save" * 700):
        """Join `count` players and go through the save transfer. Returns players, START."""
        players = [self.join() for _ in range(count)]
        self.send(players[0], START_REQ, start_req_body(save))
        for i in range(chunk_total(len(save))):
            self.send(players[0], SAVE_CHUNK, chunk_body(save, i))
        full = (1 << chunk_total(len(save))) - 1
        out = []
        for p in players[1:]:
            out = self.send(p, SAVE_ACK, save_ack_body(zlib.crc32(save), full))
        starts = [p for p, _ in out if p.type == START]
        assert len(starts) == count
        return players, starts[0]

    def play(self, player, game_id, first, keys, **kw):
        return self.send(player, INPUT, input_body(game_id, first, keys, **kw))

    def play_all(self, players, game_id, first, keys):
        """The same inputs from everyone, so that nobody runs ahead."""
        for p in players:
            self.play(p, game_id, first, keys)


def of_type(out, kind, addr=None):
    return [p for p, a in out if p.type == kind and addr in (None, a)]


def only(out, kind, addr=None):
    found = of_type(out, kind, addr)
    assert len(found) == 1, "expected one packet of type %d, got %d" % (kind, len(found))
    return found[0]


SCRIPT = os.path.join(SERVER_DIR, "katam_server.py")


class Server:
    """The real program. Always on 127.0.0.1, so no firewall dialog appears."""

    def __init__(self, *args):
        self.process = subprocess.Popen(
            [sys.executable, "-B", SCRIPT, "--port", "0", "--bind", "127.0.0.1"] + list(args),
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


def scratch_folder():
    """Inside the project, never in the system's temporary folder."""
    folder = os.path.join(os.path.dirname(SERVER_DIR), "tmp")
    os.makedirs(folder, exist_ok=True)
    return tempfile.TemporaryDirectory(prefix="server-test-", dir=folder)


def udp_socket():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 0))
    return s


class Link:
    """Delays, drops, duplicates and reorders packets. Time comes from the caller."""

    def __init__(self, rng, delay, jitter, loss, duplicate=0.02):
        self.rng, self.delay, self.jitter = rng, delay, jitter
        self.loss, self.duplicate = loss, duplicate
        self.queue = []
        self.order = 0

    def push(self, now, deliver, *args):
        for _ in range(2 if self.rng.random() < self.duplicate else 1):
            if self.rng.random() >= self.loss:
                self.order += 1
                heapq.heappush(self.queue, (now + self.delay + self.rng.random() * self.jitter,
                                            self.order, deliver, args))

    def pump(self, now):
        while self.queue and self.queue[0][0] <= now:
            _, _, deliver, args = heapq.heappop(self.queue)
            deliver(*args)


class SimClient:
    """A complete protocol client with a trivial game: its state is a hash of all inputs."""

    ROLLBACK = 12

    def __init__(self, index, send, save, players, corrupt_from=None):
        self.index, self.send, self.players = index, send, players
        self.colour = 3 * index
        self.treasures = treasures(0, 3, 9 - index)  # differ; the leader's are used
        self.own_save = save[index:] + save[:index]     # differs; the leader's is used
        self.save = None
        self.rng = random.Random(1000 + index)
        self.nonce = 77 + index
        self.tag = b"Sim%d" % index
        self.token = None
        self.slot = 0xFF
        self.lobby = None
        self.crc = None
        self.chunks = {}
        self.uploaded = 0
        self.upload_at = 0
        self.start = None
        self.inputs = {}                # slot -> list of keys, including our own
        self.acked = {}                 # live peer slot -> our frames it holds
        self.cpu = {}                   # slot -> frame it became a CPU player
        self.checked = 0
        self.desync = None
        self.bye = None
        self.stalls = 0
        self.stop_at = None             # stop producing new inputs at this frame
        self.silent = False
        self.corrupt_from = corrupt_from
        self.hashes = {}
        self.next_ping = 0
        self.next_hello = 0
        self.last_rx = None             # None until the first step
        self.now = 0
        self.failed = None              # "timed out" or "refused"
        self.refused = None

    @property
    def frame(self):
        return len(self.inputs.get(self.slot, ()))

    def out(self, kind, body=b""):
        self.send(pack(kind, self.slot, self.token, body))

    def leave(self):
        for _ in range(3):
            self.out(BYE, b"\0")
        self.silent = True

    def receive(self, data):
        if self.silent:
            return
        p = Packet(data)
        if p.type == REFUSE and p.nonce == self.nonce and self.token is None:
            self.failed, self.refused, self.silent = "refused", p.reason, True
            return
        if p.type == WELCOME:
            if p.nonce == self.nonce:
                assert self.token in (None, p.token), "a second slot was given"
                self.token, self.slot = p.token, p.assigned
                self.last_rx = self.now
            return
        if self.token is None or p.token != self.token:
            return
        self.last_rx = self.now
        if p.type == LOBBY:
            if self.lobby is None or p.seq > self.lobby.seq:
                self.lobby = p
        elif p.type == BYE:
            self.bye = p.reason
        elif p.type == PING:
            self.out(PONG, p.body)
        elif p.type == PONG:
            pass
        elif p.type == SAVE_ACK:
            self.uploaded |= p.held
        elif p.type == SAVE_CHUNK:
            self.chunks[p.index] = p.data
            self.out(SAVE_ACK, save_ack_body(p.crc, sum(1 << i for i in self.chunks)))
            if len(self.chunks) == p.count:
                self.save = b"".join(self.chunks[i] for i in range(p.count))
                assert zlib.crc32(self.save) == p.crc
        elif p.type == START:
            self.out(START_ACK, struct.pack("<I", p.game_id))
            if self.start is None:
                assert zlib.crc32(self.save) == p.crc
                self.start = p
                self.inputs = {s: [] for s in range(4) if p.mask >> s & 1}
                self.acked = {s: 0 for s in self.inputs if s != self.slot}
        elif self.start is None or p.game_id != self.start.game_id:
            return
        elif p.type == INPUT:
            self.learn(p.slot, p.first, p.keys)
            if p.slot in self.acked:
                self.acked[p.slot] = max(self.acked[p.slot], p.ack[self.slot])
        elif p.type == DROP:
            self.learn(p.dropped, p.first, p.keys)
            assert len(self.inputs[p.dropped]) == p.cpu_frame, "switch frame does not match"
            assert self.cpu.setdefault(p.dropped, p.cpu_frame) == p.cpu_frame
            self.acked.pop(p.dropped, None)
            self.out(DROP_ACK, struct.pack("<IB", p.game_id, p.dropped))
        elif p.type == DESYNC:
            self.desync = p

    def learn(self, slot, first, keys):
        held = self.inputs[slot]
        for frame, key in enumerate(keys, first):
            if frame < len(held):
                assert held[frame] == key, "an input changed after it was sent"
            elif frame == len(held):
                assert slot not in self.cpu, "input after the switch to CPU control"
                held.append(key)

    def confirmed(self):
        return min(len(v) for s, v in self.inputs.items() if s not in self.cpu)

    def state_hash(self, frame):
        h = hashlib.sha256()
        for slot in sorted(self.inputs):
            keys = self.inputs[slot][:frame]
            keys += [0] * (frame - len(keys))
            h.update(struct.pack("<%dH" % frame, *keys))
        return int.from_bytes(h.digest()[:8], "little")

    def step(self, now):
        """One video frame."""
        if self.silent:
            return
        self.now = now
        if self.last_rx is None:
            self.last_rx = now
        if self.bye is not None:        # the server ended it
            self.silent = True
            return
        if now - self.last_rx >= (12 if self.start else 5):
            self.failed, self.silent = "timed out", True
            return
        if self.token is None:
            if now >= self.next_hello:
                self.next_hello = now + 0.25
                self.send(hello(self.nonce, tag=self.tag))
            return
        if now >= self.next_ping:
            self.next_ping = now + 1
            self.out(PING, struct.pack("<I", int(now)))
        if self.start is None:
            self.step_lobby()
            return
        if self.acked and self.frame - min(
                len(self.inputs[s]) for s in self.acked) >= self.ROLLBACK:
            self.stalls += 1
        elif self.stop_at is None or self.frame < self.stop_at:
            self.inputs[self.slot].append(self.rng.getrandbits(10))
        mine = self.inputs[self.slot]
        first = max(0, min(list(self.acked.values()) + [len(mine) - 1]))
        if mine:
            self.out(INPUT, input_body(self.start.game_id, first, mine[first:first + 64],
                                       [len(self.inputs[s]) if s in self.acked else 0
                                        for s in range(4)]))
        while self.checked + 60 <= self.confirmed():
            self.checked += 60
            value = self.state_hash(self.checked)
            if self.corrupt_from is not None and self.checked > self.corrupt_from:
                value ^= 1
            frame = self.checked - 1    # the state after this frame: 59, 119, ...
            self.hashes[frame] = value
            self.out(CHECKSUM, checksum_body(self.start.game_id, frame, value))

    def step_lobby(self):
        lobby = self.lobby
        if lobby is None or lobby.colour_seq[self.slot] != 1:
            self.out(COLOUR, colour_body(1, self.colour))
        if lobby is None or lobby.treasures_seq[self.slot] != 1:
            self.out(TREASURES, treasures_body(1, self.treasures))
        if lobby is None or lobby.leader != self.slot:
            return
        self.save = self.own_save
        if lobby.state == 0 and bin(lobby.present).count("1") == self.players:
            self.out(START_REQ, start_req_body(self.save))
        elif lobby.state == 1:
            missing = [i for i in range(chunk_total(len(self.save)))
                       if not self.uploaded >> i & 1]
            for _ in range(min(4, len(missing))):
                self.upload_at += 1
                self.out(SAVE_CHUNK, chunk_body(self.save, missing[self.upload_at % len(missing)]))
