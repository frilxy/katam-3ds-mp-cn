#!/usr/bin/env python3
"""Relay server for Amazing Mirror 3DS co-op. Python 3.8+, no extra packages.

    python3 katam_server.py [--port N] [--bind ADDR]

The wire format is defined in docs/PROTOCOL.md. This program never runs the game
and needs no ROM. `Relay` holds all protocol rules and touches no socket, clock or
random source of its own; `serve` connects it to a real UDP socket.
"""
import argparse
import errno
import hmac
import secrets
import select
import signal
import socket
import struct
import sys
import time
import traceback
import zlib

try:
    import fcntl
except ImportError:  # not macOS or Linux
    fcntl = None

DEFAULT_PORT = 27885
MAGIC = b"KAMP"
VERSION = 1
MAX_DATAGRAM = 1200
MAX_PLAYERS = 4
SERVER_SLOT = 0xFF

(HELLO, WELCOME, REFUSE, LOBBY, PING, PONG, START_REQ, SAVE_CHUNK, SAVE_ACK, START,
 START_ACK, INPUT, DROP, DROP_ACK, CHECKSUM, DESYNC, BYE) = range(1, 18)

(BAD_VERSION, WRONG_ROM, WRONG_BUILD, SESSION_FULL, GAME_STARTED, BAD_NAMETAG) = range(1, 7)
REFUSE_TEXT = {
    BAD_VERSION: "Server and game use different protocol versions",
    WRONG_ROM: "Your ROM is not the same as the other players' ROM",
    WRONG_BUILD: "Your game build is not the same as the other players'",
    SESSION_FULL: "The session is full (4 players)",
    GAME_STARTED: "The game has already started",
    BAD_NAMETAG: "That nametag is not allowed",
}

IN_LOBBY, SENDING_SAVE, IN_GAME = 0, 1, 2

HEADER = struct.Struct("<4sBBBBQ")
S_HELLO = struct.Struct("<I20s16sB12s")
S_WELCOME = struct.Struct("<IBB")
S_REFUSE = struct.Struct("<IBB64s")
S_LOBBY = struct.Struct("<IBBBB" + "B12s" * MAX_PLAYERS)
S_U32 = struct.Struct("<I")
S_START_REQ = struct.Struct("<II")
S_CHUNK = struct.Struct("<IIHHH")
S_SAVE_ACK = struct.Struct("<I16s")
S_START = struct.Struct("<IIB3xI")
S_INPUT = struct.Struct("<II4IbB")
S_DROP = struct.Struct("<IIIBB")
S_DROP_ACK = struct.Struct("<IB")
S_CHECKSUM = struct.Struct("<IIQ")
S_DESYNC = struct.Struct("<IIB3x4Q")

HEAD = HEADER.size
HELLO_MIN = 128
# Exact total length of each fixed-size message a client may send.
FIXED_LENGTH = {
    PING: HEAD + S_U32.size,
    PONG: HEAD + S_U32.size,
    START_REQ: HEAD + S_START_REQ.size,
    SAVE_ACK: HEAD + S_SAVE_ACK.size,
    START_ACK: HEAD + S_U32.size,
    DROP_ACK: HEAD + S_DROP_ACK.size,
    CHECKSUM: HEAD + S_CHECKSUM.size,
    BYE: HEAD + 1,
}
CHUNK_HEAD = HEAD + S_CHUNK.size
INPUT_HEAD = HEAD + S_INPUT.size

CHUNK_SIZE = 1024
MAX_SAVE = 131072
MAX_KEYS = 64            # inputs in one packet, and how far a packet may run ahead
KEEP_FRAMES = 1024       # inputs kept per player, to check repeats against
MAX_CHECKSUMS = 32       # unmatched checksums kept per player

TICK_EVERY = 0.010
LOBBY_EVERY = 0.250
PING_EVERY = 1.0
RESEND_EVERY = 0.100     # START and DROP
CHUNK_RESEND = 0.500     # longer than an overseas round trip
TIMEOUT = 5.0

LOG_BURST = 40           # join/leave/refuse lines allowed at once...
LOG_PER_SECOND = 1.0     # ...and how fast that allowance refills
REFUSE_LOG_EVERY = 30.0  # do not repeat the same refusal sooner than this
REFUSE_LOG_MAX = 256

NAMETAG_CHARS = frozenset(
    b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 -_.")


def valid_nametag(tag):
    return (1 <= len(tag) <= 12 and NAMETAG_CHARS.issuperset(tag)
            and tag[0] != 32 and tag[-1] != 32)


def chunk_count(save_len):
    return (save_len + CHUNK_SIZE - 1) // CHUNK_SIZE


class Client:
    """One occupied slot."""

    def __init__(self, slot, addr, nonce, tag, token, now):
        self.slot = slot
        self.addr = addr
        self.hello_addr = addr
        self.nonce = nonce
        self.tag = tag
        self.token = token              # 8 bytes, as on the wire
        self.last_rx = now
        self.next_ping = now + PING_EVERY
        self.clear_save()
        self.clear_game()

    @property
    def name(self):
        return "Player %d (%s)" % (self.slot + 1, self.tag.decode("ascii"))

    def clear_save(self):
        self.loaded = False
        self.held = 0                   # bit i set: this client holds chunk i
        self.chunk_sent = {}            # chunk index -> time last sent

    def clear_game(self):
        self.started = False
        self.next_start = 0.0
        self.next_frame = 0             # "next[slot]" in the spec
        self.keys = bytearray()         # u16 inputs for frames base..next_frame-1
        self.base = 0
        self.checksums = {}             # frame -> hash, not yet compared


class Relay:
    """The protocol. Call handle() per datagram and tick() about every 10 ms.

    send(data, addr) must not block. rand(n) returns n unpredictable bytes.
    """

    def __init__(self, send, rand=secrets.token_bytes, log=lambda text: None):
        self.send = send
        self.rand = rand
        self.log = log
        self.slots = [None] * MAX_PLAYERS
        self.lobby_seq = 0
        self.next_lobby = 0.0
        self.log_credit = float(LOG_BURST)
        self.log_time = None
        self.log_hidden = 0
        self.refuse_logged = {}
        self.reset()

    def reset(self):
        self.state = IN_LOBBY
        self.rom = None
        self.build = None
        self.clear_save()
        self.game_id = 0
        self.start_body = b""
        self.drops = {}                 # dropped slot -> [body, waiting slots, resend time]
        self.desync_sent = False

    def clear_save(self):
        self.uploader = None
        self.save_len = 0
        self.save_crc = 0
        self.chunks = []
        self.missing = 0
        self.save_ready = False

    # ---- small helpers ----------------------------------------------------

    @property
    def clients(self):
        return [c for c in self.slots if c is not None]

    @property
    def empty(self):
        return self.slots == [None] * MAX_PLAYERS

    def leader(self):
        for c in self.slots:
            if c is not None:
                return c
        return None

    def send_to(self, client, kind, body):
        self.send(MAGIC + bytes((VERSION, kind, SERVER_SLOT, 0)) + client.token + body,
                  client.addr)

    def random_u32(self):
        return int.from_bytes(self.rand(4), "little")

    def say(self, now, text):
        """Log a line that strangers can trigger, so it is rate limited."""
        if self.log_time is not None:
            self.log_credit = min(float(LOG_BURST), self.log_credit
                                  + max(0.0, now - self.log_time) * LOG_PER_SECOND)
        self.log_time = now
        if self.log_credit < 1.0:
            self.log_hidden += 1
            return
        self.log_credit -= 1.0
        if self.log_hidden:
            self.log("(%d messages not shown)" % self.log_hidden)
            self.log_hidden = 0
        self.log(text)

    # ---- incoming packets -------------------------------------------------

    def handle(self, data, addr, now):
        size = len(data)
        if size < HEAD or size > MAX_DATAGRAM or data[:4] != MAGIC:
            return
        kind = data[5]
        if kind == HELLO:
            if size >= HELLO_MIN:
                self.on_hello(data, addr, now)
            return
        if data[4] != VERSION:
            return
        # Length first, so that only a well-formed packet counts as a sign of life.
        if kind == INPUT:
            if (size < INPUT_HEAD or not 1 <= data[INPUT_HEAD - 1] <= MAX_KEYS
                    or size != INPUT_HEAD + 2 * data[INPUT_HEAD - 1]):
                return
        elif kind == SAVE_CHUNK:
            if (size < CHUNK_HEAD
                    or size != CHUNK_HEAD + int.from_bytes(data[CHUNK_HEAD - 2:CHUNK_HEAD],
                                                          "little")):
                return
        elif FIXED_LENGTH.get(kind) != size:
            return
        slot = data[6]
        if slot >= MAX_PLAYERS:
            return
        client = self.slots[slot]
        if client is None or not hmac.compare_digest(data[8:16], client.token):
            return
        client.last_rx = now
        client.addr = addr              # follows the player if their router remaps them
        self.HANDLERS[kind](self, client, data, now)

    def on_hello(self, data, addr, now):
        nonce, rom, build, tag_len, tag = S_HELLO.unpack_from(data, HEAD)
        if data[4] != VERSION:
            self.refuse(addr, nonce, BAD_VERSION, now)
            return
        if data[6] != SERVER_SLOT or data[8:16] != bytes(8):
            return
        for c in self.clients:
            if c.nonce == nonce and addr in (c.hello_addr, c.addr):
                c.last_rx = now
                self.welcome(c, addr)
                return
        # Problems the player must fix come before ones that pass with time.
        if self.rom is not None and rom != self.rom:
            reason = WRONG_ROM
        elif self.build is not None and build != self.build:
            reason = WRONG_BUILD
        elif tag_len > 12 or not valid_nametag(tag[:tag_len]):
            reason = BAD_NAMETAG
        elif self.state != IN_LOBBY:
            reason = GAME_STARTED
        elif None not in self.slots:
            reason = SESSION_FULL
        else:
            reason = 0
        if reason:
            self.refuse(addr, nonce, reason, now)
            return
        token = self.rand(8)
        while token == bytes(8) or any(token == c.token for c in self.clients):
            token = self.rand(8)
        client = Client(self.slots.index(None), addr, nonce, tag[:tag_len], token, now)
        self.slots[client.slot] = client
        self.rom, self.build = rom, build
        self.say(now, "%s joined from %s:%d" % (client.name, addr[0], addr[1]))
        self.welcome(client, addr)
        self.send_lobby(now)

    def welcome(self, client, addr):
        self.send(MAGIC + bytes((VERSION, WELCOME, SERVER_SLOT, 0)) + client.token
                  + S_WELCOME.pack(client.nonce, client.slot, MAX_PLAYERS), addr)

    def refuse(self, addr, nonce, reason, now):
        text = REFUSE_TEXT[reason].encode("ascii")
        self.send(HEADER.pack(MAGIC, VERSION, REFUSE, SERVER_SLOT, 0, 0)
                  + S_REFUSE.pack(nonce, reason, len(text), text), addr)
        # The client repeats HELLO, so say this once, not four times a second.
        key = (addr[0], reason)
        if now - self.refuse_logged.get(key, -REFUSE_LOG_EVERY) >= REFUSE_LOG_EVERY:
            if len(self.refuse_logged) >= REFUSE_LOG_MAX:
                self.refuse_logged.clear()
            self.refuse_logged[key] = now
            self.say(now, "Refused %s: %s" % (addr[0], REFUSE_TEXT[reason]))

    def on_ping(self, client, data, now):
        self.send_to(client, PONG, data[HEAD:])

    def on_pong(self, client, data, now):
        pass

    def on_bye(self, client, data, now):
        self.remove(client, "left", now)

    # ---- sending the save -------------------------------------------------

    def on_start_req(self, client, data, now):
        save_len, save_crc = S_START_REQ.unpack_from(data, HEAD)
        if (self.state != IN_LOBBY or client is not self.leader() or len(self.clients) < 2
                or not 1 <= save_len <= MAX_SAVE):
            return
        self.state = SENDING_SAVE
        self.uploader = client
        self.save_len = save_len
        self.save_crc = save_crc
        self.chunks = [None] * chunk_count(save_len)
        self.missing = len(self.chunks)
        self.say(now, "%s pressed Start. Sending the save to everyone." % client.name)
        self.send_lobby(now)

    def on_save_chunk(self, client, data, now):
        if self.state != SENDING_SAVE or client is not self.uploader:
            return
        crc, save_len, index, count, data_len = S_CHUNK.unpack_from(data, HEAD)
        if (crc != self.save_crc or save_len != self.save_len or count != len(self.chunks)
                or index >= count
                or data_len != min(CHUNK_SIZE, save_len - index * CHUNK_SIZE)):
            return
        if self.chunks[index] is None:
            self.chunks[index] = bytes(data[CHUNK_HEAD:])
            self.missing -= 1
        if self.missing == 0 and not self.save_ready:
            if zlib.crc32(b"".join(self.chunks)) & 0xFFFFFFFF != crc:
                self.back_to_lobby(now, "The save arrived damaged")
                self.send_lobby(now)
                return
            self.save_ready = True
            client.loaded = True
            self.send_lobby(now)
        held = sum(1 << i for i, chunk in enumerate(self.chunks) if chunk is not None)
        self.send_to(client, SAVE_ACK, S_SAVE_ACK.pack(crc, held.to_bytes(16, "little")))

    def on_save_ack(self, client, data, now):
        crc, bitmap = S_SAVE_ACK.unpack_from(data, HEAD)
        if (self.state != SENDING_SAVE or not self.save_ready or client.loaded
                or crc != self.save_crc):
            return
        everything = (1 << len(self.chunks)) - 1
        client.held |= int.from_bytes(bitmap, "little") & everything
        if client.held == everything:
            client.loaded = True
            self.start_if_ready(now)
            self.send_lobby(now)

    def send_chunk(self, client, now):
        """Send the client one chunk: a new one, else the one unanswered longest."""
        best, best_time = None, now - CHUNK_RESEND
        for i in range(len(self.chunks)):
            if client.held >> i & 1:
                continue
            sent = client.chunk_sent.get(i)
            if sent is None:
                best = i
                break
            if sent <= best_time:
                best, best_time = i, sent
        if best is None:
            return
        client.chunk_sent[best] = now
        chunk = self.chunks[best]
        self.send_to(client, SAVE_CHUNK,
                     S_CHUNK.pack(self.save_crc, self.save_len, best, len(self.chunks),
                                  len(chunk)) + chunk)

    def back_to_lobby(self, now, why):
        self.say(now, "%s. Back to the lobby." % why)
        self.state = IN_LOBBY
        self.clear_save()
        for c in self.clients:
            c.clear_save()

    # ---- playing ----------------------------------------------------------

    def start_if_ready(self, now):
        players = self.clients
        if not self.save_ready or not all(c.loaded for c in players):
            return
        previous = self.game_id
        while self.game_id in (0, previous):
            self.game_id = self.random_u32()
        mask = sum(1 << c.slot for c in players)
        self.start_body = S_START.pack(self.game_id, self.random_u32(), mask, self.save_crc)
        self.state = IN_GAME
        self.clear_save()               # everyone has it; free the memory
        self.log("Game started with %d players: %s"
                 % (len(players), ", ".join(c.tag.decode("ascii") for c in players)))
        for c in players:
            c.next_start = now + RESEND_EVERY
            self.send_to(c, START, self.start_body)

    def on_start_ack(self, client, data, now):
        if self.state == IN_GAME and S_U32.unpack_from(data, HEAD)[0] == self.game_id:
            client.started = True

    def on_input(self, client, data, now):
        fields = S_INPUT.unpack_from(data, HEAD)
        first, count = fields[1], fields[7]
        if self.state != IN_GAME or fields[0] != self.game_id:
            return
        keys = data[INPUT_HEAD:]
        end = first + count
        # count <= 64 was checked already, so no packet can run further ahead than that.
        if (max(keys[1::2]) > 3 or first > client.next_frame or first < client.base
                or end > 0xFFFFFFFF):
            return
        # The first value received for a frame is final.
        known = 2 * (min(end, client.next_frame) - first)
        at = 2 * (first - client.base)
        if client.keys[at:at + known] != keys[:known]:
            return
        head = MAGIC + bytes((VERSION, INPUT, client.slot, 0))
        body = data[HEAD:]
        for other in self.slots:
            if other is not None and other is not client:
                self.send(head + other.token + body, other.addr)
        client.started = True
        if end > client.next_frame:
            client.keys += keys[known:]
            client.next_frame = end
            if len(client.keys) > 2 * 4 * KEEP_FRAMES:
                del client.keys[:-2 * KEEP_FRAMES]
                client.base = end - KEEP_FRAMES

    def on_drop_ack(self, client, data, now):
        game_id, slot = S_DROP_ACK.unpack_from(data, HEAD)
        if self.state == IN_GAME and game_id == self.game_id and slot in self.drops:
            self.drops[slot][1].discard(client.slot)
            if not self.drops[slot][1]:
                del self.drops[slot]

    def on_checksum(self, client, data, now):
        game_id, frame, value = S_CHECKSUM.unpack_from(data, HEAD)
        if (self.state != IN_GAME or game_id != self.game_id or self.desync_sent
                or frame > client.next_frame + MAX_KEYS or frame in client.checksums):
            return
        client.checksums[frame] = value
        if len(client.checksums) > MAX_CHECKSUMS:
            del client.checksums[min(client.checksums)]
        self.compare_checksums(frame)

    def compare_checksums(self, frame):
        players = self.clients
        if (self.desync_sent or len(players) < 2
                or not all(frame in c.checksums for c in players)):
            return
        hashes = [0] * MAX_PLAYERS
        for c in players:
            hashes[c.slot] = c.checksums.pop(frame)
        if len({hashes[c.slot] for c in players}) == 1:
            return
        self.desync_sent = True
        self.log("DESYNC at frame %d: the games no longer match. %s" % (
            frame, ", ".join("%s %016x" % (c.name, hashes[c.slot]) for c in players)))
        body = S_DESYNC.pack(self.game_id, frame, sum(1 << c.slot for c in players), *hashes)
        for c in players:
            c.checksums.clear()
            self.send_to(c, DESYNC, body)

    # ---- leaving ----------------------------------------------------------

    def remove(self, client, why, now):
        slot = client.slot
        self.slots[slot] = None
        self.say(now, "%s %s" % (client.name, why))
        players = self.clients
        if not players:
            self.reset()
            self.say(now, "Everyone has left. Ready for a new game.")
            return
        if self.state == SENDING_SAVE:
            if len(players) < 2:
                self.back_to_lobby(now, "Not enough players left")
            elif client is self.uploader and not self.save_ready:
                self.back_to_lobby(now, "The save was only partly received")
            else:
                self.start_if_ready(now)
        elif self.state == IN_GAME:
            for other in list(self.drops):
                self.drops[other][1].discard(slot)
                if not self.drops[other][1]:
                    del self.drops[other]
            keys = bytes(client.keys[-2 * MAX_KEYS:])
            count = len(keys) // 2
            body = S_DROP.pack(self.game_id, client.next_frame, client.next_frame - count,
                               slot, count) + keys
            self.drops[slot] = [body, {c.slot for c in players}, now + RESEND_EVERY]
            for c in players:
                self.send_to(c, DROP, body)
            self.log("Player %d's Kirby is computer-controlled from frame %d"
                     % (slot + 1, client.next_frame))
            for frame in sorted(players[0].checksums):
                self.compare_checksums(frame)
        self.send_lobby(now)

    # ---- timers -----------------------------------------------------------

    def send_lobby(self, now):
        self.next_lobby = now + LOBBY_EVERY
        self.lobby_seq = (self.lobby_seq + 1) & 0xFFFFFFFF
        present = loaded = 0
        tags = []
        for slot, c in enumerate(self.slots):
            if c is None:
                tags += (0, b"")
                continue
            present |= 1 << slot
            loaded |= c.loaded << slot
            tags += (len(c.tag), c.tag)
        body = S_LOBBY.pack(self.lobby_seq, self.state, present, self.leader().slot,
                            loaded, *tags)
        for c in self.clients:
            self.send_to(c, LOBBY, body)

    def tick(self, now):
        for c in self.clients:
            if now - c.last_rx >= TIMEOUT:
                self.remove(c, "timed out (nothing heard for %d seconds)" % TIMEOUT, now)
        if self.empty:
            return
        if now >= self.next_lobby:
            self.send_lobby(now)
        for c in self.clients:
            if now >= c.next_ping:
                c.next_ping = now + PING_EVERY
                self.send_to(c, PING, S_U32.pack(int(now * 1000) & 0xFFFFFFFF))
            if self.state == SENDING_SAVE and self.save_ready and not c.loaded:
                self.send_chunk(c, now)
            elif self.state == IN_GAME and not c.started and now >= c.next_start:
                c.next_start = now + RESEND_EVERY
                self.send_to(c, START, self.start_body)
        for drop in self.drops.values():
            if now >= drop[2]:
                drop[2] = now + RESEND_EVERY
                for slot in drop[1]:
                    self.send_to(self.slots[slot], DROP, drop[0])

    HANDLERS = {
        PING: on_ping, PONG: on_pong, START_REQ: on_start_req, SAVE_CHUNK: on_save_chunk,
        SAVE_ACK: on_save_ack, START_ACK: on_start_ack, INPUT: on_input,
        DROP_ACK: on_drop_ack, CHECKSUM: on_checksum, BYE: on_bye,
    }


# ---- the real network -----------------------------------------------------

def make_sender(sock):
    def send(data, addr):
        try:
            sock.sendto(data, addr)
        except OSError:
            pass    # like a lost packet: whatever matters is sent again
    return send


def serve(sock, relay, clock=time.monotonic, stopped=lambda: False):
    """Relay packets until stopped() is true. Packets always go before timers."""
    sock.setblocking(False)
    next_tick = 0.0
    while not stopped():
        wait = 0.5 if relay.empty else max(0.0, next_tick - clock())
        if select.select([sock], [], [], wait)[0]:
            for _ in range(64):         # a flood must not keep timers from running
                try:
                    data, addr = sock.recvfrom(2048)
                except BlockingIOError:
                    break
                except OSError:
                    continue
                guarded(relay, relay.handle, data, addr, clock())
        now = clock()
        if now >= next_tick:
            next_tick = now + TICK_EVERY
            guarded(relay, relay.tick, now)


def guarded(relay, function, *args):
    """A bug must not end everyone's game: report it and carry on."""
    try:
        function(*args)
    except Exception:
        relay.say(args[-1], "Internal error, carrying on:\n" + traceback.format_exc())


def lan_addresses():
    """This machine's IPv4 addresses, most likely one first. Sends no packets."""
    found = []
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        try:
            # connect() on a UDP socket only picks a route; nothing is sent.
            s.connect(("10.255.255.255", 9))
            found.append(s.getsockname()[0])
        except OSError:
            pass
        if fcntl is not None:
            request = 0x8915 if sys.platform.startswith("linux") else 0xC0206921
            for _, name in socket.if_nameindex():
                try:
                    reply = fcntl.ioctl(s.fileno(), request,
                                        struct.pack("40s", name.encode()[:15]))
                    found.append(socket.inet_ntoa(reply[20:24]))
                except OSError:
                    pass
    return [a for a in dict.fromkeys(found) if not a.startswith(("127.", "0."))]


def port_number(text):
    port = int(text)
    if not 0 <= port <= 65535:
        raise ValueError
    return port


def ipv4_address(text):
    if text == "localhost":
        return "127.0.0.1"
    socket.inet_pton(socket.AF_INET, text)
    return text


def parse_args(argv):
    parser = argparse.ArgumentParser(
        description="Relay server for Amazing Mirror 3DS co-op (2 to 4 players).")
    parser.add_argument("--port", type=port_number, default=DEFAULT_PORT,
                        help="UDP port to use, 0 to 65535 (default %d; 0 picks a free one)"
                             % DEFAULT_PORT)
    parser.add_argument("--bind", default="0.0.0.0", metavar="ADDR",
                        help="IPv4 address of this machine to listen on (default: all)")
    args = parser.parse_args(argv)
    try:
        args.bind = ipv4_address(args.bind)
    except OSError:
        parser.error("--bind needs an IPv4 address such as 192.168.1.20")
    return args


def open_socket(bind, port):
    # No SO_REUSEADDR: on Linux it would let two servers share the port silently.
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        sock.bind((bind, port))
    except OSError:
        sock.close()
        raise
    for option in (socket.SO_RCVBUF, socket.SO_SNDBUF):
        try:
            sock.setsockopt(socket.SOL_SOCKET, option, 1 << 20)
        except OSError:
            pass
    return sock


def show(text=""):
    try:
        print(text, flush=True)
    except (OSError, ValueError):
        pass    # the terminal is gone; the game should not stop for that


def banner(bind, port):
    show("Amazing Mirror co-op server")
    show("Listening on UDP port %d" % port)
    show()
    addresses = lan_addresses() if bind == "0.0.0.0" else [bind]
    if addresses:
        show("Players on the same home network type this address on the 3DS:")
        for i, address in enumerate(addresses):
            show("    %s%s" % (address, "" if i == 0 else "   (if the first does not work)"))
    else:
        show("No network address found. Is this computer connected?")
    show()
    show("Players elsewhere type your public IP address. For that, your router must")
    show("forward one UDP port, %d, to this computer. Players forward nothing." % port)
    show()
    show("Press Ctrl-C to stop.")
    show()


def main(argv=None):
    args = parse_args(argv)

    def interrupt(signum, frame):
        raise KeyboardInterrupt

    try:
        signal.signal(signal.SIGTERM, interrupt)
        try:
            sock = open_socket(args.bind, args.port)
        except OSError as error:
            if error.errno == errno.EADDRINUSE:
                reason = ("UDP port %d is already in use. Is the server already running in "
                          "another window?" % args.port)
            elif error.errno == errno.EACCES:
                reason = "No permission to use port %d. Pick one above 1023." % args.port
            elif error.errno == errno.EADDRNOTAVAIL:
                reason = "%s is not an address of this computer." % args.bind
            else:
                reason = "Cannot open UDP port %d: %s" % (args.port, error.strerror)
            print("Cannot start: " + reason, file=sys.stderr)
            return 1
        with sock:
            banner(args.bind, sock.getsockname()[1])
            serve(sock, Relay(make_sender(sock),
                              log=lambda text: show(time.strftime("%H:%M:%S  ") + text)))
    except KeyboardInterrupt:
        show("\nServer stopped.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
