#!/usr/bin/env python3
"""Wireless link to the console: live log, reports into logs/, and new builds.

    devlink.py pair            show a code to type on the console, then run
    devlink.py run             wait for paired consoles (Ctrl-C ends it)
    devlink.py send FILE       offer a .3dsx or .cia; the console asks before installing it
    devlink.py list            paired consoles
    devlink.py forget [ID]     remove one console, or all

The console connects to this computer, never the other way round. The program listens on one address
of the local network only and answers only consoles with a key agreed at pairing. Everything received
is treated as untrusted. Python standard library only; protocol in port/diag/LINK.md.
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
MAGIC = b"KDL1"
HEAD, MAC = 8, 16
MAX_BODY = 32768 + 64
PIECE = 16384
MAX_FILE = 80 << 20
MAX_BUILD = 64 << 20
MAX_TOTAL = 1 << 30
MAX_FILES = 500
MAX_CONNECTIONS = 4
MAX_LIVE = 32 << 20
KEEP_LIVE = 10
ROUNDS = 10000
CODE_LETTERS = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"
CODE_SECONDS, CODE_TRIES = 300, 5
HANDSHAKE_SECONDS, IDLE_SECONDS = 10, 30
(INFO, LIVE, OFFER, DATA, DONE, BUILD_STATE, PING, BUILD_WANT) = range(1, 9)
(WELCOME, WANT, RESULT, BUILD_OFFER, BUILD_DATA, PONG) = range(16, 22)
B_NONE, B_RECEIVING, B_ASK, B_INSTALLING, B_DONE, B_FAILED = range(6)
NAME = re.compile(r"[0-9]{5}-(app|game|crash)-[0-9a-f]{8}\.kdg")
OK, UNKNOWN, NO_PAIRING, BUSY = range(4)


class Refused(Exception):
    """The other side broke the protocol; the connection is closed."""


def derive(key, label, hello, challenge):
    return hmac.new(key, label + hello + challenge[:40], hashlib.sha256).digest()


def code_key(code, hello, nonce):
    return hashlib.pbkdf2_hmac("sha256", code.encode(), hello[8:24] + hello[24:56] + nonce, ROUNDS)


def new_code():
    """60 random bits: too many to guess later from a recorded handshake."""
    return "".join(secrets.choice(CODE_LETTERS) for _ in range(12))


def address_tail(address):
    """Low 20 bits of our address as 4 letters: the console knows the rest, being on the same network."""
    v = int(ipaddress.ip_address(address))
    return "".join(CODE_LETTERS[v >> s & 31] for s in (15, 10, 5, 0))


class Keys:
    """Paired consoles. The file can open the link, so only its owner may read it."""

    def __init__(self, folder):
        self.folder = pathlib.Path(folder) / ".devlink"
        self.path = self.folder / "paired.json"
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
        self.keys[cid] = key
        self.save()


class Pairing:
    def __init__(self, code=None, clock=time.monotonic):
        self.code, self.tries, self.clock = code or new_code(), CODE_TRIES, clock
        self.until = clock() + CODE_SECONDS

    def open(self):
        return self.tries > 0 and self.clock() < self.until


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
        """Returns the offset to go on from, or None if there is no room."""
        if not NAME.fullmatch(name) or not 0 < size <= MAX_FILE or int(name[:5]) != number:
            raise Refused("bad file offer")
        if self.f:
            self.f.close()
            self.f = None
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


class Build:
    def __init__(self, path):
        self.path = pathlib.Path(path)
        size = self.path.stat().st_size
        if not 0 < size <= MAX_BUILD:
            raise ValueError("a build must be 1 byte to 64 MB")
        self.data = self.path.read_bytes()
        kind = self.path.suffix.lower()
        if not (kind == ".3dsx" and self.data[:4] == b"3DSX") and not (kind == ".cia" and self.data[:4] == b"\x20\x20\0\0"):
            raise ValueError("not a .3dsx or .cia file")
        self.is_cia = kind == ".cia"
        self.sha = hashlib.sha256(self.data).digest()

    def offer(self):
        name = re.sub(r"[^A-Za-z0-9._-]", "_", self.path.name).encode()[-47:]
        return struct.pack("<I", len(self.data)) + self.sha + bytes([self.is_cia]) + self.sha[:16] + bytes([len(name)]) + name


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
        self.cid = self.store = None
        self.info = b""
        self.build = self.build_at = None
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
        if self.state == "hello":
            hello = self.take(56)
            if hello is None:
                return
            self.challenge(hello)
        if self.state == "proof":
            proof = self.take(32)
            if proof is None:
                return
            self.check(proof)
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
            self.message(typ, whole[HEAD:-MAC])

    def refuse(self, status, why):
        self.out += MAGIC + bytes([status, 0, 0, 0])
        self.state = "closing"
        self.link.say("devlink: a console was refused: " + why)

    def challenge(self, hello):
        if hello[:4] != MAGIC or hello[4] not in (1, 2):
            raise Refused("not a console")
        self.cid, nonce, self.pairing = hello[8:24].hex(), secrets.token_bytes(32), None
        if hello[4] == 1:
            self.pairing = self.link.pairing
            if not self.pairing or not self.pairing.open():
                return self.refuse(NO_PAIRING, "no pairing is open")
            self.key = code_key(self.pairing.code, hello, nonce)
            self.pairing.tries -= 1     # given back when it proves right
        else:
            self.key = self.link.keys.keys.get(self.cid)
            if not self.key:
                return self.refuse(UNKNOWN, "it is not paired")
        self.hello, self.ch = hello, MAGIC + b"\0\0\0\0" + nonce
        self.out += self.ch + derive(self.key, b"mac", hello, self.ch)
        self.state = "proof"

    def check(self, proof):
        if not hmac.compare_digest(proof, derive(self.key, b"console", self.hello, self.ch)):
            raise Refused("wrong key")
        self.rx_key = derive(self.key, b"to mac", self.hello, self.ch)
        self.tx_key = derive(self.key, b"to console", self.hello, self.ch)
        if self.pairing:
            if self.link.pairing is not self.pairing:
                raise Refused("the code was already used")
            self.link.keys.add(self.cid, derive(self.key, b"long term", self.hello, self.ch))
            self.link.pairing = None
            self.link.say("devlink: paired with console %s" % self.cid[:8])
        self.store = Store(self.link.logs, self.cid, self.link.total)
        self.state = "open"
        self.link.opened(self)
        self.send(WELCOME)

    def message(self, typ, b):
        if typ == INFO:
            if len(b) > 2048:
                raise Refused("bad info")
            self.info = b
            self.link.say("devlink: console %s connected, build %s" % (
                self.cid[:8], diag.key_values(b).get("build_hash", "?")[:8]))
            if self.link.build:
                self.offer_build()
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
        elif typ == BUILD_WANT:
            if len(b) != 4 or not self.link.build:
                return
            self.build, self.build_at = self.link.build, struct.unpack("<I", b)[0]
            if self.build_at > len(self.build.data):
                raise Refused("bad build offset")
        elif typ == BUILD_STATE:
            if not b:
                raise Refused("bad build state")
            self.link.build_state(b[0], diag.clean(b[1:].decode("ascii", "replace"), 48))
        else:
            raise Refused("unknown message")

    def offer_build(self):
        self.send(BUILD_OFFER, self.link.build.offer())

    def more(self):
        """Called when the output is nearly empty: next piece of a build."""
        if self.build and self.build is self.link.build and self.build_at < len(self.build.data):
            piece = self.build.data[self.build_at:self.build_at + PIECE]
            self.send(BUILD_DATA, struct.pack("<I", self.build_at) + piece)
            self.build_at += len(piece)

    def close(self):
        if self.store:
            self.store.close()


class Link:
    """What the connections share."""

    def __init__(self, logs=LOGS, say=print, clock=time.monotonic, total=MAX_TOTAL):
        self.logs, self.say, self.clock, self.total = pathlib.Path(logs), say, clock, total
        self.keys, self.pairing, self.build, self.peers, self.files = Keys(logs), None, None, [], []
        self.outbox = self.logs / ".devlink" / "outbox.json"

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
        shown = os.path.relpath(path, ROOT) if ROOT in path.resolve().parents else path.name
        self.say("devlink: received %s (%d KB)" % (shown, path.stat().st_size // 1024))
        self.say("         next: tools/diag.py report %s" % shown)

    def build_state(self, status, text):
        if not self.build:
            return
        say = {B_ASK: "build received; confirm it on the console", B_INSTALLING: "installing",
               B_DONE: text, B_FAILED: "not installed: " + text, B_NONE: "declined on the console"}.get(status)
        if say:
            self.say("devlink: " + say)
        if status in (B_DONE, B_FAILED, B_NONE):
            self.build = None

    def set_build(self, path):
        self.build = Build(path)
        self.say("devlink: offering %s" % self.build.path.name)
        for p in self.peers:
            if p.ready():
                p.offer_build()

    def check_outbox(self):
        try:
            path = json.loads(self.outbox.read_text())["path"]
            self.outbox.unlink()
            self.set_build(path)
        except FileNotFoundError:
            pass
        except (OSError, ValueError, KeyError, TypeError) as e:
            self.say("devlink: cannot send that build: %s" % e)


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
        self.sel.register(self.sock, selectors.EVENT_READ, None)
        self.conns = {}
        self.last_outbox = 0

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
            if key.data is None:
                self.accept()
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
            except (diag.Bad, struct.error) as e:
                self.drop(s, "unreadable data (%s)" % e)
            except OSError as e:
                self.drop(s, e.strerror or "network error")
        now = self.link.clock()
        for s, peer in list(self.conns.items()):
            limit = IDLE_SECONDS if peer.state == "open" else HANDSHAKE_SECONDS
            if now - peer.heard > limit or (peer.state == "closing" and not peer.out):
                self.drop(s, "timeout" if now - peer.heard > limit else None)
                continue
            if peer.ready() and len(peer.out) < PIECE:
                peer.more()
            self.sel.modify(s, selectors.EVENT_READ | (selectors.EVENT_WRITE if peer.out else 0), peer)
        if now - self.last_outbox > 1:
            self.last_outbox = now
            self.link.check_outbox()

    def close(self):
        for s in list(self.conns):
            self.drop(s)
        self.sel.close()
        self.sock.close()


def local_networks():
    """[(name, interface address with its network)] for private IPv4 addresses, default route first."""
    found = []
    try:
        text = subprocess.run(["/sbin/ifconfig"], capture_output=True, text=True, check=True).stdout
        name = ""
        for line in text.splitlines():
            if line and not line[0].isspace():
                name = line.split(":")[0]
            m = re.match(r"\s+inet (\d+\.\d+\.\d+\.\d+) netmask (0x[0-9a-f]{8}|\d+\.\d+\.\d+\.\d+)", line)
            if m and re.match("en|eth|wl", name):
                mask = m.group(2)
                mask = str(ipaddress.ip_address(int(mask, 16))) if mask.startswith("0x") else mask
                i = ipaddress.ip_interface("%s/%s" % (m.group(1), mask))
                if i.is_private:
                    found.append((name, i))
    except (OSError, subprocess.CalledProcessError, ValueError):
        pass
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("192.0.2.1", 9))         # sends nothing; it only selects a route
        main = s.getsockname()[0]
    except OSError:
        main = None
    finally:
        s.close()
    return sorted(found, key=lambda x: str(x[1].ip) != main)


def run(args, pair):
    if args.bind:
        address = ipaddress.ip_address(args.bind)
        if address.is_unspecified or not address.is_private:
            sys.exit("devlink: --bind needs one address of the local network")
        network = next((i.network for _, i in local_networks() if i.ip == address), None)
        if address.is_loopback:
            network = ipaddress.ip_network("127.0.0.0/8")
        if not network:
            sys.exit("devlink: this computer does not have that address")
    else:
        nets = local_networks()
        if not nets:
            sys.exit("devlink: no local network found; connect to Wi-Fi, or give --bind ADDRESS")
        address, network = nets[0][1].ip, nets[0][1].network
        if len(nets) > 1:
            print("devlink: using %s; others: %s (choose with --bind)" % (
                nets[0][0], ", ".join("%s %s" % (n, i.ip) for n, i in nets[1:])))
    link = Link()
    try:
        server = Server(link, str(address), args.port, network)
    except OSError as e:
        sys.exit("devlink: cannot listen on port %d: %s" % (args.port, e.strerror))
    print("devlink: waiting on %s%s" % (address, "" if args.port == PORT else ":%d" % args.port))
    if pair:
        link.pairing = Pairing()
        c = link.pairing.code + address_tail(address)
        print("\n  Enter this code on the console, in the settings of the wireless link:\n\n      %s\n\n"
              "  It works once, for 5 minutes.\n" % "-".join(c[i:i + 4] for i in range(0, 16, 4)))
    elif not link.keys.keys:
        print("devlink: no console is paired yet; use: devlink.py pair")
    try:
        while True:
            server.step()
            if link.pairing and not link.pairing.open():
                link.pairing = None
                print("devlink: the code is no longer valid; use devlink.py pair for a new one")
    except KeyboardInterrupt:
        print()
    finally:
        server.close()


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("pair", "run"):
        p = sub.add_parser(name)
        p.add_argument("--bind", help="local address to listen on")
        p.add_argument("--port", type=int, default=PORT)
    sub.add_parser("send").add_argument("file")
    sub.add_parser("list")
    sub.add_parser("forget").add_argument("id", nargs="?")
    a = ap.parse_args(argv)
    if a.cmd in ("pair", "run"):
        run(a, a.cmd == "pair")
        return 0
    link = Link()
    if a.cmd == "send":
        try:
            Build(a.file)
        except (OSError, ValueError) as e:
            sys.exit("devlink: %s" % e)
        link.outbox.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
        link.outbox.write_text(json.dumps({"path": str(pathlib.Path(a.file).resolve())}))
        print("devlink: the running link will offer it; the console asks before installing")
    elif a.cmd == "list":
        print("\n".join(c[:8] for c in link.keys.keys) or "no console is paired")
    elif a.cmd == "forget":
        link.keys.keys = {c: k for c, k in link.keys.keys.items() if a.id and not c.startswith(a.id)}
        link.keys.save()
        print("devlink: %d paired" % len(link.keys.keys))
    return 0


if __name__ == "__main__":
    sys.exit(main())
