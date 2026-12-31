#!/usr/bin/env python3
"""Wireless link to the console: live log and problem reports into logs/.

    devlink.py pair            accept one new console, then go on like run
    devlink.py run             wait for paired consoles (Ctrl-C ends it)
    devlink.py list            paired consoles
    devlink.py forget [ID]     remove one console, or all

The console finds this computer by itself and connects to it, never the other way round. When pairing, both
show a number; the player confirms on the console that it is the same. The program listens in the local
network only, and answers only paired consoles, or a new one while pairing. It only receives: nothing here
can change anything on the console. Everything received is treated as untrusted. Python standard library
only; protocol in port/diag/LINK.md.
"""
import argparse
import hashlib
import hmac
import ipaddress
import json
import os
import pathlib
import re
import secrets
import selectors
import shutil
import socket
import struct
import subprocess
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import diag  # noqa: E402

ROOT = pathlib.Path(__file__).resolve().parent.parent
LOGS = ROOT / "logs"
PORT = 27886
MAGIC, FIND, HERE = b"KDL2", b"KDF2", b"KDA2"
HEAD, MAC = 8, 16
MAX_BODY = 32768 + 64
MAX_TEXT = 32768
MAX_FILE = 80 << 20
MAX_TOTAL = 1 << 30
MAX_FILES = 500
MAX_CONNECTIONS = 8
MAX_CONSOLES = 16
MAX_LIVE = 32 << 20
KEEP_LIVE = 10
PAIR_SECONDS, PAIR_TRIES = 600, 10
HANDSHAKE_SECONDS, NUMBER_SECONDS, IDLE_SECONDS = 10, 75, 30
ANSWERS_PER_SECOND = 20
TO_PAIR, TO_CONNECT, STRANGER = 1, 2, 3
(INFO, LIVE, OFFER, DATA, DONE, TEXT, PING) = range(1, 8)
(WELCOME, WANT, RESULT, PONG) = range(16, 20)
NAME = re.compile(r"[0-9]{5}-(app|game|crash)-[0-9a-f]{8}\.kdg")
OK, UNKNOWN, NO_PAIRING, BUSY = range(4)
PRIME = 2 ** 255 - 19


class Refused(Exception):
    """The other side broke the protocol; the connection is closed."""


def x25519(secret, point):
    """RFC 7748. None if the result is zero: the other side sent a useless key. Not constant in time, which is
    good enough for keys that are used once."""
    k = int.from_bytes(secret, "little") & (1 << 254) - 8 | 1 << 254
    u = int.from_bytes(point, "little") & (1 << 255) - 1
    x2, z2, x3, z3, swap = 1, 0, u, 1, 0
    for t in range(254, -1, -1):
        bit = k >> t & 1
        if swap ^ bit:
            x2, x3, z2, z3 = x3, x2, z3, z2
        swap = bit
        a, b = x2 + z2, x2 - z2
        da, cb = (x3 - z3) * a, (x3 + z3) * b
        aa, bb = a * a, b * b
        e = aa - bb
        x2, z2 = aa * bb % PRIME, e * (aa + 121665 * e) % PRIME
        x3, z3 = (da + cb) ** 2 % PRIME, u * (da - cb) ** 2 % PRIME
    if swap:
        x2, z2 = x3, z3
    return (x2 * pow(z2, PRIME - 2, PRIME) % PRIME).to_bytes(32, "little") if x2 * z2 else None


BASE = bytes([9]) + bytes(31)


def mac(key, *parts):
    return hmac.new(key, b"".join(parts), hashlib.sha256).digest()


def derive(key, label, hello, challenge):
    return mac(key, label, hello, challenge[:40])


def commitment(reveal):
    return hashlib.sha256(b"KDL2 commit" + reveal).digest()


def pair_key(shared, hello, challenge, reveal):
    return mac(shared, b"pair", hello, challenge, reveal)


def number_of(key):
    return "%06d" % (int.from_bytes(mac(key, b"number")[:8], "little") % 1000000)


def console_id(key):
    """The name of a console on this computer. It is never sent."""
    return hashlib.sha256(b"id" + key).hexdigest()[:32]


class Keys:
    """Paired consoles. The file can open the link, so only its owner may read it."""

    def __init__(self, folder):
        self.folder = pathlib.Path(folder) / ".devlink"
        self.path = self.folder / "consoles.json"
        self.load()

    def load(self):
        """Read again before each use: "forget" may have run meanwhile."""
        self.keys = {}
        try:
            for cid, key in json.loads(self.path.read_text()).items():
                if re.fullmatch("[0-9a-f]{32}", cid) and re.fullmatch("[0-9a-f]{64}", key):
                    self.keys[cid] = bytes.fromhex(key)
        except FileNotFoundError:
            pass
        except (ValueError, AttributeError, TypeError):
            print("devlink: %s is damaged; pair again" % self.path.name, file=sys.stderr)

    def save(self):
        self.folder.mkdir(parents=True, exist_ok=True, mode=0o700)
        new = self.path.with_suffix(".new")
        with os.fdopen(os.open(new, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w") as f:
            json.dump({c: k.hex() for c, k in self.keys.items()}, f)
        os.replace(new, self.path)

    def add(self, cid, key):
        self.load()
        self.keys[cid] = key
        while len(self.keys) > MAX_CONSOLES:
            del self.keys[next(iter(self.keys))]
        self.save()

    def find(self, tag, *signed):
        """(ID, key) of the console that signed this, or None."""
        self.load()
        for cid, key in self.keys.items():
            if hmac.compare_digest(mac(key, *signed)[:16], tag):
                return cid, key
        return None


class Pairing:
    """The time in which one new console is accepted."""

    def __init__(self, clock=time.monotonic):
        self.clock, self.until, self.tries = clock, clock() + PAIR_SECONDS, PAIR_TRIES
        self.peer = None        # the connection that is pairing: one at a time
        self.stored = None      # its ID once it has confirmed; finished when it says something with its new key

    def open(self):
        return self.tries > 0 and self.clock() < self.until


class Finder:
    """Answers searches in the local network. An answer is never longer than the question."""

    def __init__(self, link):
        self.link, self.second, self.count = link, 0, 0

    def answer(self, ask, port):
        if len(ask) != 40 or ask[:4] != FIND or ask[4] not in (TO_PAIR, TO_CONNECT) or ask[5:8] != b"\0\0\0":
            return None
        second = int(self.link.clock())
        if second != self.second:
            self.second, self.count = second, 0
        self.count += 1
        if self.count > ANSWERS_PER_SECOND:
            return None
        kind, key = ask[4], None
        if kind == TO_PAIR:
            pairing = self.link.pairing
            if ask[24:] != bytes(16) or not pairing or not pairing.open() or pairing.peer:
                return None
        else:
            found = self.link.keys.find(ask[24:], b"find", ask[:24])
            kind, key = (TO_CONNECT, found[1]) if found else (STRANGER, None)
        head = HERE + struct.pack("<BBH", kind, 0, port) + ask[8:24]
        return head + (mac(key, b"here", head)[:16] if key else bytes(16))


class Store:
    """Files from one console, as logs/console-ID/NAME. Partial files end in .part."""

    def __init__(self, folder, cid, total=MAX_TOTAL):
        self.logs = pathlib.Path(folder)
        self.dir = self.logs / ("console-" + cid[:8])
        self.total = total
        self.now = None         # (number, size, name) being received
        self.f = None
        self.live = None

    def close(self):
        for f in (self.f, self.live):
            if f:
                f.close()
        self.f = self.live = None

    def room_for(self, size):
        used = n = 0
        for p in self.logs.glob("console-*/*"):
            used += p.stat().st_size
            n += 1
        return used + size <= self.total and n < MAX_FILES

    def offer(self, number, size, name):
        """Returns the offset to go on from, None if there is no room, -1 if it is never wanted: an empty file, which a
        power cut can leave, or one that is too large."""
        if not NAME.fullmatch(name) or int(name[:5]) != number:
            raise Refused("bad file offer")
        if self.f:
            self.f.close()
            self.f = None
        if not 0 < size <= MAX_FILE:
            return -1
        done, part = self.dir / name, self.dir / (name + ".part")
        have = max(p.stat().st_size if p.is_file() else 0 for p in (done, part))
        if not self.room_for(max(0, size - have) + (have if done.is_file() else 0)):
            return None
        self.dir.mkdir(parents=True, exist_ok=True)
        if done.is_file() and (not part.is_file() or part.stat().st_size < done.stat().st_size):
            shutil.copyfile(done, part)         # the open file on the console has grown since
        self.f = open(part, "r+b" if part.is_file() else "w+b")
        if self.f.seek(0, 2) > size:
            self.f.truncate(0)
        self.now = (number, size, name)
        return self.f.seek(0, 2)

    def data(self, number, offset, body):
        if not self.f or number != self.now[0]:
            return
        if offset > self.f.seek(0, 2) or offset + len(body) > self.now[1]:
            raise Refused("data outside its file")
        self.f.seek(offset)
        self.f.truncate()
        self.f.write(body)

    def done(self, number, size, digest):
        """The finished file, or None if it is damaged (it is then dropped and sent again)."""
        if not self.f or (number, size) != self.now[:2]:
            return None
        part, name = self.dir / (self.now[2] + ".part"), self.now[2]
        self.f.flush()
        self.f.seek(0)
        h = hashlib.sha256()
        for piece in iter(lambda: self.f.read(1 << 20), b""):
            h.update(piece)
        whole = self.f.tell() == size and hmac.compare_digest(h.digest(), digest)
        self.f.close()
        self.f = None
        if not whole:
            part.unlink()
            return None
        os.replace(part, self.dir / name)
        return self.dir / name

    def text(self, body):
        """The speed test's result, once per content. Returns the file if it is new."""
        body = "\n".join(diag.clean(x, 400) for x in body.decode("utf-8", "replace").split("\n")).encode()
        path = self.dir / ("speedtest-%s.txt" % hashlib.sha256(body).hexdigest()[:8])
        if path.exists() or not self.room_for(len(body)):
            return None
        self.dir.mkdir(parents=True, exist_ok=True)
        path.write_bytes(body)
        return path

    def add_live(self, chunk, info):
        """What was seen live is kept as well: it survives when the console cannot save any more."""
        if not self.live:
            if not self.room_for(MAX_LIVE):
                return
            self.dir.mkdir(parents=True, exist_ok=True)
            old = sorted(self.dir.glob("live-*.kdg"))
            for p in old[:max(0, len(old) - KEEP_LIVE + 1)]:
                p.unlink()
            self.live = open(self.dir / time.strftime("live-%Y%m%d-%H%M%S.kdg"), "wb")
            self.live.write(diag.FILE_MAGIC + struct.pack("<HHI", diag.VERSION, 16, 0))
            head = diag.SYNC + struct.pack("<BBHII", diag.CH_HEADER, 0, 0, 0, len(info))
            self.live.write(head + struct.pack("<I", diag.zlib.crc32(info, diag.zlib.crc32(head))) + info)
        if self.live.tell() + len(chunk) <= MAX_LIVE:
            self.live.write(chunk)
            self.live.flush()


class View:
    """The live log as lines of text."""

    def __init__(self, out=print):
        self.out, self.frames = out, []

    def chunk(self, data):
        log = diag.Log(diag.FILE_MAGIC + struct.pack("<HHI", diag.VERSION, 16, 0) + data)
        if log.header:
            self.out("-- %s, build %s" % (log.header.get("kind", "?"), log.header.get("build_hash", "?")[:8]))
        for e in log.events:
            self.out("%9s  %s" % (diag.at_time(e.time_us), diag.event_line(e)))
        for d in log.drops:
            self.out("%9s  %d log records lost" % (diag.at_time(d.time_us), d.minor + d.essential))
        for r in log.reports:
            self.out("** report: %s (frame %s)" % (r.get("reason", "?"), r.get("frame", "?")))
        for c in log.crashes:
            for f in diag.analyse(log)[:1]:
                self.out("** " + f.title)
                for line in f.lines:
                    self.out("     " + line)
        if log.end:
            self.out("-- end: %s" % log.end.get("reason", "?"))
        self.frames += log.frames
        if len(self.frames) >= 60:
            v = self.frames
            self.frames = []
            span = max(1, v[-1].time_us - v[0].time_us)
            work = [diag.work_of(f) for f in v]
            line = "%9s  frame %d  %.1f fps  work %.1f ms, worst %.1f" % (diag.at_time(v[-1].time_us), v[-1].frame,
                1e6 * (len(v) - 1) / span, diag.median(work) / 1000, max(work) / 1000)
            for key, text, pick in (("rtt_ms", "rtt %d ms", max), ("rollback_depth", "rollback %d", max),
                                    ("stall", "stalls %d", sum), ("audio_underrun", "sound breaks %d", sum)):
                n = pick([f.c.get(key, 0) for f in v])
                if n:
                    line += "  " + text % n
            self.out(line)


class Peer:
    """One connection: bytes in, bytes out. No sockets, so it can be tested directly."""

    def __init__(self, link):
        self.link, self.state = link, "hello"
        self.inbuf, self.out = bytearray(), bytearray()
        self.rx_seq = self.tx_seq = 0
        self.cid = self.store = self.pairing = None
        self.info = b""
        self.heard = link.clock()
        self.view = View(link.say)

    def ready(self):
        return self.state == "open"

    def send(self, typ, body=b""):
        msg = struct.pack("<II", len(body), typ) + body
        self.out += msg + hmac.new(self.tx_key, struct.pack("<Q", self.tx_seq) + msg, hashlib.sha256).digest()[:MAC]
        self.tx_seq += 1

    def take(self, n):
        if len(self.inbuf) < n:
            return None
        got = bytes(self.inbuf[:n])
        del self.inbuf[:n]
        return got

    def feed(self, data):
        self.inbuf += data
        for state, size, step in (("hello", 56, self.challenge), ("reveal", 64, self.show), ("number", 32, self.confirmed),
                                  ("proof", 32, self.check)):
            if self.state == state:
                part = self.take(size)
                if part is None:
                    return
                step(part)
        while self.state == "open" and len(self.inbuf) >= HEAD:
            n, typ = struct.unpack_from("<II", self.inbuf)
            if n > MAX_BODY:
                raise Refused("message too long")
            whole = self.take(HEAD + n + MAC)
            if whole is None:
                return
            want = hmac.new(self.rx_key, struct.pack("<Q", self.rx_seq) + whole[:-MAC], hashlib.sha256).digest()[:MAC]
            if not hmac.compare_digest(want, whole[-MAC:]):
                raise Refused("message with a wrong signature")
            self.rx_seq += 1
            self.heard = self.link.clock()
            self.link.finished(self)
            self.message(typ, whole[HEAD:-MAC])

    def refuse(self, status, why):
        self.out += MAGIC + bytes([status, 0, 0, 0])
        self.state = "closing"
        self.link.say("devlink: a console was refused: " + why)

    def challenge(self, hello):
        if hello[:4] != MAGIC or hello[4] not in (TO_PAIR, TO_CONNECT) or hello[5:8] != b"\0\0\0":
            raise Refused("not a console")
        nonce, self.hello = secrets.token_bytes(32), hello
        self.ch = MAGIC + bytes(4) + nonce
        if hello[4] == TO_PAIR:
            pairing = self.link.pairing
            if hello[8:24] != bytes(16):
                raise Refused("not a console")
            if not pairing or not pairing.open():
                return self.refuse(NO_PAIRING, "no pairing is open")
            if pairing.peer:
                return self.refuse(BUSY, "another one is pairing")
            pairing.peer = self
            self.pairing, self.secret = pairing, secrets.token_bytes(32)
            self.ch += x25519(self.secret, BASE)
            self.state = "reveal"
        else:
            found = self.link.keys.find(hello[8:24], b"who", hello[24:])
            if not found:
                return self.refuse(UNKNOWN, "it is not paired")
            self.cid, self.key = found
            self.ch += derive(self.key, b"computer", hello, self.ch)
            self.state = "proof"
        self.out += self.ch

    def show(self, reveal):
        """The console was bound to its key before it saw ours, so nobody in between can choose the number."""
        shared = x25519(self.secret, reveal[:32])
        self.secret = None
        if not hmac.compare_digest(commitment(reveal), self.hello[24:]) or not shared:
            raise Refused("a false key")
        self.key = pair_key(shared, self.hello, self.ch, reveal)
        self.number = number_of(self.key)
        self.pairing.tries -= 1
        self.state, self.heard = "number", self.link.clock()
        self.link.say("\n      %s %s\n\n  Press A on the console if it shows the same number, B if not.\n" % (
            self.number[:3], self.number[3:]))

    def confirmed(self, proof):
        if not hmac.compare_digest(proof, mac(self.key, b"same")):
            raise Refused("a false confirmation")
        long_term = mac(self.key, b"long term")
        self.cid = console_id(long_term)
        self.link.keys.add(self.cid, long_term)
        self.pairing.stored, self.pairing.peer = self.cid, None
        self.link.say("devlink: paired with console %s. If nobody pressed A just now: devlink.py forget %s" % (
            self.cid[:8], self.cid[:8]))
        self.out += mac(self.key, b"stored")
        self.start(mac(self.key, b"to computer"), mac(self.key, b"to console"))

    def check(self, proof):
        if not hmac.compare_digest(proof, derive(self.key, b"console", self.hello, self.ch)):
            raise Refused("wrong key")
        self.start(derive(self.key, b"to computer", self.hello, self.ch), derive(self.key, b"to console", self.hello, self.ch))

    def start(self, rx, tx):
        self.rx_key, self.tx_key, self.key = rx, tx, None
        self.store = Store(self.link.logs, self.cid, self.link.total)
        self.state, self.heard = "open", self.link.clock()
        self.link.opened(self)
        self.send(WELCOME)

    def message(self, typ, b):
        if typ == INFO:
            if len(b) > 2048:
                raise Refused("bad info")
            self.info = b
            self.link.say("devlink: console %s connected, build %s" % (
                self.cid[:8], diag.key_values(b).get("build_hash", "?")[:8]))
        elif typ == LIVE:
            if len(b) < 20 or b[:4] != diag.SYNC:
                raise Refused("bad live data")
            self.store.add_live(b, self.info)
            self.view.chunk(b)
        elif typ == OFFER:
            if len(b) < 10 or len(b) != 10 + b[9]:
                raise Refused("bad file offer")
            number, size = struct.unpack_from("<II", b)
            at = self.store.offer(number, size, b[10:].decode("ascii", "replace"))
            if at is None:
                self.link.say("devlink: no room in %s; move or delete old files" % self.link.logs.name)
            elif at < 0:
                self.send(RESULT, struct.pack("<IB", number, 2))    # or it would be offered for ever, before all others
                self.link.say("devlink: left out %s: %d bytes" % (b[10:].decode("ascii", "replace"), size))
            else:
                self.send(WANT, struct.pack("<II", number, at))
        elif typ == DATA:
            if len(b) < 9:
                raise Refused("bad data")
            self.store.data(*struct.unpack_from("<II", b), b[8:])
        elif typ == DONE:
            if len(b) != 40:
                raise Refused("bad end of file")
            number, size = struct.unpack_from("<II", b)
            path = self.store.done(number, size, b[8:])
            self.send(RESULT, struct.pack("<IB", number, 1 if path else 0))
            self.link.received(path)
        elif typ == PING:
            self.send(PONG)
        elif typ == TEXT:
            if not 0 < len(b) <= MAX_TEXT:
                raise Refused("bad text")
            path = self.store.text(b)
            if path:
                self.link.say("devlink: received %s" % self.link.shown(path))
        else:
            raise Refused("unknown message")

    def close(self):
        if self.store:
            self.store.close()
        if self.pairing and self.pairing.peer is self:
            self.pairing.peer = None
            self.link.say("devlink: not paired: %s" % (
                "not confirmed on the console" if self.state == "number" else "the connection was lost"))


class Link:
    """What the connections share."""

    def __init__(self, logs=LOGS, say=lambda text: print(text, flush=True), clock=time.monotonic, total=MAX_TOTAL):
        self.logs, self.say, self.clock, self.total = pathlib.Path(logs), say, clock, total
        self.keys, self.pairing, self.peers, self.files = Keys(logs), None, [], []

    def shown(self, path):
        return os.path.relpath(path, ROOT) if ROOT in path.resolve().parents else path.name

    def finished(self, peer):
        """The console has stored its key too: pairing is over."""
        if self.pairing and self.pairing.stored == peer.cid:
            self.pairing = None

    def opened(self, peer):
        """A console that comes back replaces its old connection."""
        for p in self.peers:
            if p is not peer and p.cid == peer.cid and p.state == "open":
                p.state = "closing"

    def received(self, path):
        if not path:
            self.say("devlink: a file arrived damaged; it will be sent again")
            return
        self.files.append(path)
        shown = self.shown(path)
        self.say("devlink: received %s (%d KB)" % (shown, path.stat().st_size // 1024))
        self.say("         next: tools/diag.py report %s" % shown)


class Server:
    def __init__(self, link, address, port=PORT, network=None):
        self.link = link
        self.network = network or ipaddress.ip_network(address + "/32")
        self.sel = selectors.DefaultSelector()
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind((address, port))
        self.sock.listen(4)
        self.sock.setblocking(False)
        self.port = self.sock.getsockname()[1]
        self.sel.register(self.sock, selectors.EVENT_READ, self.accept)
        self.conns = {}
        self.finder = Finder(link)
        self.udp = self.listen_for_searches(address)

    def listen_for_searches(self, address):
        """Our address, the broadcast address, and any address for searches sent to 255.255.255.255. The first
        socket answers. Senders outside the network are ignored."""
        places = [address]
        if not self.network.is_loopback and self.network.num_addresses > 2:
            places += [str(self.network.broadcast_address), "0.0.0.0"]
        found = []
        for place in places:
            u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            u.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            try:
                u.bind((place, self.port))
            except OSError as e:
                u.close()
                if not found:
                    raise
                self.link.say("devlink: cannot listen on %s: %s" % (place, e.strerror))
                continue
            u.setblocking(False)
            self.sel.register(u, selectors.EVENT_READ, lambda sock=u: self.search(sock))
            found.append(u)
        return found

    def search(self, sock):
        for _ in range(32):
            try:
                ask, (ip, port) = sock.recvfrom(64)
                if ipaddress.ip_address(ip) in self.network:
                    answer = self.finder.answer(ask, self.port)
                    if answer:
                        self.udp[0].sendto(answer, (ip, port))
            except OSError:
                return

    def accept(self):
        try:
            s, (ip, _) = self.sock.accept()
        except OSError:
            return
        if ipaddress.ip_address(ip) not in self.network or len(self.conns) >= MAX_CONNECTIONS:
            s.close()
            return
        s.setblocking(False)
        peer = Peer(self.link)
        self.link.peers.append(peer)
        self.conns[s] = peer
        self.sel.register(s, selectors.EVENT_READ, peer)

    def drop(self, s, why=None):
        peer = self.conns.pop(s)
        self.link.peers.remove(peer)
        self.sel.unregister(s)
        s.close()
        if why:
            self.link.say("devlink: connection closed: %s" % why)
        elif peer.state == "open":
            self.link.say("devlink: console %s left" % peer.cid[:8])
        peer.close()

    def step(self, timeout=0.5):
        for key, events in self.sel.select(timeout):
            if not isinstance(key.data, Peer):
                key.data()
                continue
            s, peer = key.fileobj, key.data
            try:
                if events & selectors.EVENT_READ:
                    data = s.recv(65536)
                    if not data:
                        self.drop(s)
                        continue
                    peer.feed(data)
                if peer.out:
                    del peer.out[:s.send(peer.out)]
            except BlockingIOError:
                pass
            except Refused as e:
                self.drop(s, e)
            except (diag.Bad, struct.error, ValueError, LookupError, ArithmeticError) as e:
                self.drop(s, "unreadable data (%s)" % e)
            except OSError as e:
                self.drop(s, e.strerror or "network error")
        now = self.link.clock()
        for s, peer in list(self.conns.items()):
            limit = {"open": IDLE_SECONDS, "number": NUMBER_SECONDS}.get(peer.state, HANDSHAKE_SECONDS)
            if now - peer.heard > limit or (peer.state == "closing" and not peer.out):
                self.drop(s, "timeout" if now - peer.heard > limit else None)
                continue
            self.sel.modify(s, selectors.EVENT_READ | (selectors.EVENT_WRITE if peer.out else 0), peer)

    def close(self):
        for s in list(self.conns):
            self.drop(s)
        self.sel.close()
        for u in [self.sock] + self.udp:
            u.close()


def private(text):
    i = ipaddress.ip_interface(text)
    return i if i.is_private and not i.is_loopback else None


def parse_networks(text):
    """[(name, address with its network)] from the output of ifconfig or of ip -4 -o addr."""
    found, name = [], ""
    for line in text.splitlines():
        m = re.match(r"\d+: (\S+)\s+inet (\d+\.\d+\.\d+\.\d+/\d+)", line)
        if m:
            name, i = m.group(1), private(m.group(2))
        else:
            if line and not line[0].isspace():
                name = line.split(":")[0]
            m = re.match(r"\s+inet (\d+\.\d+\.\d+\.\d+)\s+netmask (0x[0-9a-f]{8}|\d+\.\d+\.\d+\.\d+)", line)
            if not m:
                continue
            mask = m.group(2)
            mask = str(ipaddress.ip_address(int(mask, 16))) if mask.startswith("0x") else mask
            i = private("%s/%s" % (m.group(1), mask))
        if i and re.match("en|eth|wl", name):
            found.append((name, i))
    return found


def route_address():
    """The address this computer uses for the way out, or None."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        try:
            s.connect(("192.0.2.1", 9))         # sends nothing; it only selects a route
            return s.getsockname()[0]
        except OSError:
            return None


def local_networks():
    """Private IPv4 addresses, default route first."""
    main = route_address()
    for cmd in (["/sbin/ifconfig"], ["ip", "-4", "-o", "addr"], ["/sbin/ip", "-4", "-o", "addr"]):
        try:
            found = parse_networks(subprocess.run(cmd, capture_output=True, text=True, check=True).stdout)
        except (OSError, subprocess.CalledProcessError, ValueError):
            continue
        return sorted(found, key=lambda x: str(x[1].ip) != main)
    return []


def choose(bind, quiet=False):
    """(address, network) to listen on, or None while there is no network."""
    if bind:
        address = ipaddress.ip_address(bind)
        if address.is_unspecified or not address.is_private:
            sys.exit("devlink: --bind needs one address of the local network")
        if address.is_loopback:
            return address, ipaddress.ip_network("127.0.0.0/8")
        network = next((i.network for _, i in local_networks() if i.ip == address), None)
        if not network:
            sys.exit("devlink: this computer does not have that address")
        return address, network
    nets = local_networks()
    if not nets:
        return None
    if len(nets) > 1 and not quiet:
        print("devlink: using %s; others: %s (choose with --bind)" % (
            nets[0][0], ", ".join("%s %s" % (n, i.ip) for n, i in nets[1:])))
    return nets[0][1].ip, nets[0][1].network


def run(args, pair):
    link, server, where, looked = Link(), None, None, None
    if pair:
        link.pairing = Pairing()
        print("devlink: on the console choose Settings, Debug link: on. It finds this computer by itself.")
    elif not link.keys.keys:
        print("devlink: no console is paired yet; use: devlink.py pair")
    try:
        while True:
            now = time.monotonic()
            if not server or (not args.bind and now - looked > 10):
                new = where
                if not server or route_address() != str(where[0]):      # the address may change at any time
                    new = choose(args.bind, quiet=looked is not None)
                if not new and looked is None:
                    print("devlink: no local network yet; waiting for one", flush=True)
                looked = now
                if server and new != where:
                    server.close()
                    server = None
                where = new
                if new and not server:
                    try:
                        server = Server(link, str(new[0]), args.port, new[1])
                    except OSError as e:
                        sys.exit("devlink: cannot listen on port %d: %s" % (args.port, e.strerror))
                    print("devlink: waiting on %s%s" % (new[0], "" if args.port == PORT else ":%d" % args.port), flush=True)
            if server:
                server.step()
            else:
                time.sleep(2)
            if link.pairing and not link.pairing.open() and not link.pairing.peer:
                link.pairing = None
                print("devlink: pairing is closed again; use devlink.py pair for a new try", flush=True)
    except KeyboardInterrupt:
        print()
    finally:
        if server:
            server.close()


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("pair", "run"):
        p = sub.add_parser(name)
        p.add_argument("--bind", help="local address to listen on")
        p.add_argument("--port", type=int, default=PORT)
    sub.add_parser("list")
    sub.add_parser("forget").add_argument("id", nargs="?")
    a = ap.parse_args(argv)
    if a.cmd in ("pair", "run"):
        run(a, a.cmd == "pair")
        return 0
    keys = Keys(LOGS)
    if a.cmd == "list":
        print("\n".join(c[:8] for c in keys.keys) or "no console is paired")
    elif a.cmd == "forget":
        keys.keys = {c: k for c, k in keys.keys.items() if a.id and not c.startswith(a.id)}
        keys.save()
        print("devlink: %d paired" % len(keys.keys))
    return 0


if __name__ == "__main__":
    sys.exit(main())
