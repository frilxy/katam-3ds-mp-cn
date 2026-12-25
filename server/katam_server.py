#!/usr/bin/env python3
"""Relay server for Amazing Mirror 3DS co-op. Python 3.8+, no extra packages.

    python3 katam_server.py [--port N] [--bind ADDR] [--log FILE] [--open-port]

The wire format is defined in docs/PROTOCOL.md. This program never runs the game
and needs no ROM. `Relay` holds all protocol rules and touches no socket, clock or
random source of its own; `serve` connects it to a real UDP socket.
"""
import argparse
import errno
import hmac
import ipaddress
import os
import re
import secrets
import select
import signal
import socket
import struct
import subprocess
import sys
import time
import traceback
import urllib.parse
import zlib
from xml.etree import ElementTree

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
SERVER_CLOSED, TIMED_OUT = 0, 1             # BYE reasons, server to client
LEFT_TEXT = {1: "closed the game", 2: "left because of an error"}   # client to server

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
RESEND_EVERY = 0.100     # START, DROP and DESYNC
DESYNC_COPIES = 10
BYE_EVERY = 0.020
BYE_COPIES = 3
CLOSE_WITHIN = 0.060     # longest delay on exit, to tell the players
CHUNK_RESEND = 0.500     # longer than an overseas round trip
TIMEOUT = 5.0

LOG_BURST = 40           # join/leave/refuse lines allowed at once...
LOG_PER_SECOND = 1.0     # ...and how fast that allowance refills
REFUSE_LOG_EVERY = 30.0  # do not repeat the same refusal sooner than this
REFUSE_LOG_MAX = 256
LOG_FILE_LIMIT = 5000000

NAMETAG_CHARS = frozenset(
    b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 -_.")


def valid_nametag(tag):
    return (1 <= len(tag) <= 12 and NAMETAG_CHARS.issuperset(tag)
            and tag[0] != 32 and tag[-1] != 32)


def private(shown, logged):
    """Text for the console, with what the log file gets in its place."""
    return "\x02%s\x1f%s\x03" % (shown, logged)


def for_console(line):
    return re.sub("\x02(.*?)\x1f.*?\x03", r"\1", line)


def for_file(line):
    line = re.sub("\x02.*?\x1f(.*?)\x03", r"\1", line)
    return re.sub(r"\b\d+(\.\d+){3}\b", "(address)", line)     # in case one slipped through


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
        return "Player %d (%s)" % (self.slot + 1, self.short_name)

    @property
    def short_name(self):
        return private(self.tag.decode("ascii"), "slot %d" % self.slot)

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
        self.goodbyes = []              # [packet, address, copies left, time of the next]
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
        self.desync = None              # [body, copies left, time of the next]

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

    @property
    def idle(self):
        return self.empty and not self.goodbyes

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
            self.refuse(addr, nonce, BAD_VERSION, now, data[4])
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
        self.say(now, "%s joined%s" % (client.name, private(" from %s:%d" % addr, "")))
        self.welcome(client, addr)
        self.send_lobby(now)

    def welcome(self, client, addr):
        self.send(MAGIC + bytes((VERSION, WELCOME, SERVER_SLOT, 0)) + client.token
                  + S_WELCOME.pack(client.nonce, client.slot, MAX_PLAYERS), addr)

    def refuse(self, addr, nonce, reason, now, version=VERSION):
        text = REFUSE_TEXT[reason].encode("ascii")
        self.send(HEADER.pack(MAGIC, VERSION, REFUSE, SERVER_SLOT, 0, 0)
                  + S_REFUSE.pack(nonce, reason, len(text), text), addr)
        # The client repeats HELLO, so say this once, not four times a second.
        key = (addr[0], reason, version == 0)
        if now - self.refuse_logged.get(key, -REFUSE_LOG_EVERY) >= REFUSE_LOG_EVERY:
            if len(self.refuse_logged) >= REFUSE_LOG_MAX:
                self.refuse_logged.clear()
            self.refuse_logged[key] = now
            if version == 0:            # no game uses this; katam_check.py does
                self.say(now, "Connection check from %s"
                         % private(addr[0], "someone, address not logged"))
            else:
                self.say(now, "Refused %s: %s" % (private(addr[0], "a console"),
                                                  REFUSE_TEXT[reason]))

    def on_ping(self, client, data, now):
        self.send_to(client, PONG, data[HEAD:])

    def on_pong(self, client, data, now):
        pass

    def on_bye(self, client, data, now):
        self.remove(client, LEFT_TEXT.get(data[HEAD], "left"), now)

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
                 % (len(players), ", ".join(c.short_name for c in players)))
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
        self.compare_checksums(frame, now)

    def compare_checksums(self, frame, now):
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
        self.desync = [body, DESYNC_COPIES - 1, now + RESEND_EVERY]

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
            self.log("%s is computer-controlled from frame %d"
                     % (client.name, client.next_frame))
            for frame in sorted(players[0].checksums):
                self.compare_checksums(frame, now)
        self.send_lobby(now)

    def say_goodbye(self, client, reason, now):
        """Send BYE, and queue its repeats. They need no slot, so it may be gone already."""
        packet = (MAGIC + bytes((VERSION, BYE, SERVER_SLOT, 0)) + client.token
                  + bytes((reason,)))
        self.send(packet, client.addr)
        self.goodbyes.append([packet, client.addr, BYE_COPIES - 1, now + BYE_EVERY])

    def repeat_goodbyes(self, now):
        for goodbye in self.goodbyes:
            if now >= goodbye[3]:
                goodbye[2] -= 1
                goodbye[3] += BYE_EVERY
                self.send(goodbye[0], goodbye[1])
        self.goodbyes = [g for g in self.goodbyes if g[2]]

    def close(self, now):
        for c in self.clients:
            self.say_goodbye(c, SERVER_CLOSED, now)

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
                self.say_goodbye(c, TIMED_OUT, now)
        if self.goodbyes:
            self.repeat_goodbyes(now)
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
        if self.desync is not None and now >= self.desync[2]:
            self.desync[1] -= 1
            self.desync[2] += RESEND_EVERY
            for c in self.clients:
                self.send_to(c, DESYNC, self.desync[0])
            if not self.desync[1]:
                self.desync = None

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


def serve(sock, relay, clock=time.monotonic, stopped=lambda: False, side=None):
    """Relay packets until stopped() is true. Packets always go before anything else.

    side is an optional (file number, function), called when there is something to read. The
    function returns False when it wants no more.
    """
    sock.setblocking(False)
    watched = [sock] + ([side[0]] if side else [])
    next_tick = 0.0
    while not stopped():
        wait = 0.5 if relay.idle else max(0.0, next_tick - clock())
        ready = select.select(watched, [], [], wait)[0]
        if sock in ready:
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
        if side and side[0] in ready and not side[1]():
            watched = [sock]


def close(relay, clock=time.monotonic, sleep=time.sleep):
    """Tell the players that the server is stopping."""
    end = clock() + CLOSE_WITHIN
    relay.close(clock())
    while relay.goodbyes and clock() < end:
        sleep(0.004)
        relay.repeat_goodbyes(clock())


def guarded(relay, function, *args):
    """A bug must not end everyone's game: report it and carry on."""
    try:
        function(*args)
    except Exception:
        trace = traceback.format_exc().rstrip().replace(os.path.expanduser("~"), "~")
        relay.say(args[-1], "Internal error, carrying on:\n" + trace)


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


# ---- opening the port on the router (--open-port) -------------------------
#
# This runs in a second process, so that nothing a router does can delay an input or stop
# the server. It talks to the home router only, and checks everything the router says.

LEASE = 3600                    # seconds; the router forgets the opening after that
RETRY_AFTER = 60
OUR_LABEL = "katam-3ds"
MAX_REPLY = 100000              # bytes of one router reply over HTTP
HTTP_TIMEOUT = 3.0
SSDP_WAIT = 2.5
ASK_WAITS = (0.25, 0.5, 1.0)    # a request is repeated after these
UPNP_SERVICES = ("urn:schemas-upnp-org:service:WANIPConnection:2",
                 "urn:schemas-upnp-org:service:WANIPConnection:1",
                 "urn:schemas-upnp-org:service:WANPPPConnection:1")
NO_SUCH_MAPPING = 714


class NotSupported(Exception):
    """The router does not offer this way of opening a port."""


class Refused(Exception):
    """The router understood and said no. The text is ours, never the router's."""


class UpnpError(Exception):
    def __init__(self, code):
        super().__init__(code)
        self.code = code


def ask(sock, request, understand):
    """Send a request a few times. understand(reply) returns None to ignore a reply."""
    for wait in ASK_WAITS:
        end = time.monotonic() + wait
        try:
            sock.send(request)
            while True:
                left = end - time.monotonic()
                if left <= 0:
                    break
                sock.settimeout(left)
                answer = understand(sock.recv(2048))
                if answer is not None:
                    return answer
        except socket.timeout:
            pass
        except OSError:                 # nothing listens there
            break
    raise NotSupported


class PortMethod:
    def __init__(self, gateway, local, port, pmp_port, ssdp):
        self.gateway, self.local, self.port = gateway, local, port
        self.pmp_port, self.ssdp = pmp_port, ssdp

    def udp(self):
        """A socket that can only send to, and only hears from, the router."""
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.bind((self.local, 0))
        sock.connect((self.gateway, self.pmp_port))
        return sock


class Pcp(PortMethod):
    """Port Control Protocol, RFC 6887."""

    def __init__(self, *args):
        super().__init__(*args)
        self.nonce = secrets.token_bytes(12)

    def request(self, lifetime):
        def mapped(ip):
            return bytes(10) + b"\xff\xff" + socket.inet_aton(ip)
        packet = (struct.pack("!BBHI", 2, 1, 0, lifetime) + mapped(self.local) + self.nonce
                  + struct.pack("!B3xHH", 17, self.port, self.port) + mapped("0.0.0.0"))
        if lifetime:
            packet += struct.pack("!BBH", 2, 0, 0)      # PREFER_FAILURE: this port or none

        def understand(reply):
            if len(reply) < 4 or len(reply) > 1100:
                return None
            if reply[0] != 2:
                return "other version"
            if reply[1] != 0x81:
                return None
            if reply[3]:
                return reply[3]
            if (len(reply) < 60 or reply[24:36] != self.nonce or reply[36] != 17
                    or reply[40:42] != packet[40:42]):
                return None
            return reply
        with self.udp() as sock:
            return ask(sock, packet, understand)

    def open(self):
        reply = self.request(LEASE)
        if reply == 2:
            raise Refused("it does not allow this computer to open ports")
        if reply in (8, 10):
            raise Refused("it has no room for another open port")
        if reply == 11:
            raise Refused("the port is already used by something else")
        if not isinstance(reply, bytes):
            raise NotSupported
        lifetime, = struct.unpack("!I", reply[4:8])
        if struct.unpack("!H", reply[42:44])[0] != self.port:
            self.close()
            raise Refused("the port is already used by something else")
        if not lifetime:
            raise NotSupported
        ip = reply[44:60]
        return (socket.inet_ntoa(ip[12:]) if ip[:12] == bytes(10) + b"\xff\xff" else None,
                lifetime)

    def close(self):
        return isinstance(self.request(0), bytes)


class NatPmp(PortMethod):
    """NAT Port Mapping Protocol, RFC 6886."""

    def request(self, opcode, body, size):
        def understand(reply):
            if len(reply) < 4 or len(reply) > 1100 or reply[0] != 0 or reply[1] != 128 + opcode:
                return None
            code, = struct.unpack("!H", reply[2:4])
            if code == 2:
                raise Refused("it does not allow this computer to open ports")
            if code == 4:
                raise Refused("it has no room for another open port")
            if code:
                raise NotSupported
            if len(reply) != size or (opcode == 1 and reply[8:10] != body[2:4]):
                return None
            return reply
        with self.udp() as sock:
            return ask(sock, bytes((0, opcode)) + body, understand)

    def change(self, outside, lifetime):
        reply = self.request(1, struct.pack("!HHHI", 0, self.port, outside, lifetime), 16)
        return struct.unpack("!HI", reply[10:16])

    def open(self):
        ip = socket.inet_ntoa(self.request(0, b"", 12)[8:12])
        outside, lifetime = self.change(self.port, LEASE)
        if outside != self.port:        # the router gives another port if ours is taken
            self.close()
            raise Refused("the port is already used by something else")
        if not lifetime:
            raise NotSupported
        return ip, lifetime

    def close(self):
        self.change(0, 0)
        return True


class Upnp(PortMethod):
    """UPnP Internet Gateway Device. The device must be the router itself."""

    service = None                      # (port, path, service type)
    keep = False                        # the rule was made by hand: leave it alone

    def local_url(self, url):
        """(port, path) of a URL on the router, or an error. No other host is ever asked."""
        parts = urllib.parse.urlsplit(url)
        path = (parts.path or "/") + ("?" + parts.query if parts.query else "")
        if (parts.scheme != "http" or parts.hostname != self.gateway or "@" in parts.netloc
                or not re.match(r"[!-~]{1,1000}\Z", path)):
            raise NotSupported
        return parts.port or 80, path

    def find(self):
        """URLs of descriptions announced by the router."""
        seen = set()
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.bind((self.local, 0))
            sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 1)
            sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF,
                            socket.inet_aton(self.local))
            for wanted in ("device:InternetGatewayDevice:1", "device:InternetGatewayDevice:2",
                           "service:WANIPConnection:1"):
                for target in self.ssdp:
                    try:
                        sock.sendto(("M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\n"
                                     "MAN: \"ssdp:discover\"\r\nMX: 1\r\n"
                                     "ST: urn:schemas-upnp-org:%s\r\n\r\n" % wanted).encode(),
                                    target)
                    except OSError:
                        pass
            end = time.monotonic() + SSDP_WAIT
            while len(seen) < 5:
                left = end - time.monotonic()
                if left <= 0:
                    return
                sock.settimeout(left)
                try:
                    reply, sender = sock.recvfrom(2048)
                except OSError:
                    continue
                found = re.search(rb"(?im)^location:[ \t]*([!-~]{1,1000})[ \t]*\r?$", reply)
                if (sender[0] == self.gateway and len(reply) < 2048 and found
                        and re.match(rb"HTTP/1\.[01] 200\b", reply)):
                    url = found.group(1).decode("ascii")
                    if url not in seen:
                        seen.add(url)
                        yield url

    def http(self, port, request):
        """Send one request to the router. Returns (status, body), within size and time limits."""
        end = time.monotonic() + HTTP_TIMEOUT
        data = b""
        with socket.create_connection((self.gateway, port), HTTP_TIMEOUT) as sock:
            sock.sendall(request)
            while True:
                left = end - time.monotonic()
                if left <= 0:
                    raise NotSupported
                sock.settimeout(left)
                part = sock.recv(16384)
                data += part
                if len(data) > MAX_REPLY:
                    raise NotSupported
                head, gap, body = data.partition(b"\r\n\r\n")
                size = re.search(rb"(?im)^content-length:[ \t]*(\d{1,9})[ \t]*\r?$", head)
                if not part or (gap and size and len(body) >= int(size.group(1))):
                    break
        status = re.match(rb"HTTP/1\.[01] (\d{3})\b", head)
        if not status:
            raise NotSupported
        if re.search(rb"(?im)^transfer-encoding:[ \t]*chunked", head):
            joined, rest = b"", body
            while True:
                length, _, rest = rest.partition(b"\r\n")
                if not re.match(rb"[0-9a-fA-F]{1,6}\s*(;|\Z)", length):
                    raise NotSupported
                length = int(length.split(b";")[0], 16)
                if not length:
                    break
                joined += rest[:length]
                rest = rest[length + 2:]
            body = joined
        return int(status.group(1)), body

    @staticmethod
    def xml(data):
        text = data.decode("utf-8", "replace")
        if re.search(r"<!\s*(DOCTYPE|ENTITY)", text, re.I):     # no entities of any kind
            raise NotSupported
        return ElementTree.fromstring(text)

    @staticmethod
    def values(element):
        """{tag without namespace: text} of everything inside the element."""
        return {e.tag.rsplit("}", 1)[-1]: (e.text or "").strip() for e in element.iter()}

    def find_service(self):
        for url in self.find():
            try:
                port, path = self.local_url(url)
                status, body = self.http(port, self.head("GET", port, path) + b"\r\n")
                if status != 200:       # redirects are not followed
                    continue
                services = [e for e in self.xml(body).iter()
                            if e.tag.rsplit("}", 1)[-1] == "service"]
                offered = [self.values(e) for e in services[:50]]
                for kind in UPNP_SERVICES:
                    for service in offered:
                        if service.get("serviceType") == kind:
                            control = urllib.parse.urljoin(url, service.get("controlURL", ""))
                            return self.local_url(control) + (kind,)
            except Exception:           # broken in some way: try the next one
                continue
        raise NotSupported

    def head(self, method, port, path):
        return ("%s %s HTTP/1.1\r\nHost: %s:%d\r\nConnection: close\r\n"
                % (method, path, self.gateway, port)).encode("ascii")

    def call(self, action, *args):
        port, path, kind = self.service
        body = ('<?xml version="1.0"?>\r\n<s:Envelope '
                'xmlns:s="http://schemas.xmlsoap.org/soap/envelope/" '
                's:encodingStyle="http://schemas.xmlsoap.org/soap/encoding/"><s:Body>'
                '<u:%s xmlns:u="%s">%s</u:%s></s:Body></s:Envelope>\r\n'
                % (action, kind, "".join("<%s>%s</%s>" % (k, v, k) for k, v in args),
                   action)).encode("ascii")
        status, reply = self.http(port, self.head("POST", port, path) + (
            'Content-Type: text/xml; charset="utf-8"\r\nSOAPAction: "%s#%s"\r\n'
            'Content-Length: %d\r\n\r\n' % (kind, action, len(body))).encode("ascii") + body)
        values = self.values(self.xml(reply))
        if status == 200:
            return values
        code = values.get("errorCode", "")
        raise UpnpError(int(code) if re.match(r"[0-9]{1,4}\Z", code) else 0)

    def current(self):
        """The router's rule for our port: None, "ours", "same" (made by hand) or "other"."""
        try:
            rule = self.call("GetSpecificPortMappingEntry", ("NewRemoteHost", ""),
                             ("NewExternalPort", self.port), ("NewProtocol", "UDP"))
        except UpnpError as error:
            if error.code == NO_SUCH_MAPPING:
                return None
            raise
        if rule.get("NewInternalClient") != self.local:
            return "other"
        if rule.get("NewPortMappingDescription") == OUR_LABEL:
            return "ours"
        return "same" if rule.get("NewInternalPort") == str(self.port) else "other"

    def open(self):
        if self.service is None:
            self.service = self.find_service()
        try:
            rule = self.current()
            if rule == "other":
                raise Refused("the port is already forwarded to another computer or program")
            self.keep = rule == "same"
            if not self.keep:
                self.call("AddPortMapping", ("NewRemoteHost", ""),
                          ("NewExternalPort", self.port), ("NewProtocol", "UDP"),
                          ("NewInternalPort", self.port), ("NewInternalClient", self.local),
                          ("NewEnabled", 1), ("NewPortMappingDescription", OUR_LABEL),
                          ("NewLeaseDuration", LEASE))
                if self.current() not in ("ours", "same"):
                    raise NotSupported          # it said yes and did nothing
        except UpnpError as error:
            if error.code == 718:
                raise Refused("the port is already forwarded to another computer or program")
            if error.code == 725:
                raise Refused("it only makes permanent openings, which this program does not "
                              "ask for")
            raise Refused("it does not allow this computer to open ports (error %d)"
                          % error.code)
        try:
            ip = self.call("GetExternalIPAddress").get("NewExternalIPAddress", "")
            ip = ip if len(ip) <= 15 else None
        except Exception:               # the port is open; only the address is missing
            ip = None
        return ip, LEASE

    def close(self):
        if not self.keep and self.current() == "ours":
            self.call("DeletePortMapping", ("NewRemoteHost", ""),
                      ("NewExternalPort", self.port), ("NewProtocol", "UDP"))
        return True


def in_network(ip, *networks):
    return any(ipaddress.ip_address(ip) in ipaddress.ip_network(n) for n in networks)


def is_home_address(ip):
    return in_network(ip, "10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16")


def describe_outside(ip):
    """What to tell the host about the address the router reports."""
    try:
        address = ipaddress.IPv4Address(ip)
    except ValueError:
        address = None
    if address is None or address.is_unspecified:
        return ["The router did not say what its public address is. Look for it on the router's "
                "status page and give it to your friends."]
    shown = private(address, "(address)")
    if address.is_global and not address.is_multicast:
        return ["Friends outside your home type this address on the 3DS: %s" % shown]
    if in_network(ip, "100.64.0.0/10"):
        why = "Your internet provider shares one public address between customers."
    else:
        why = "Another router sits between this one and the internet."
    return ["WARNING: friends outside your home still CANNOT connect. " + why,
            "Your router's own address is %s, which is not a public one. Ask your provider for "
            "a public IPv4 address, or let a friend host." % shown]


def default_gateway():
    """The router's address from this machine's own tables. Sends nothing."""
    try:
        if sys.platform.startswith("linux"):
            routes = []
            with open("/proc/net/route") as f:
                for line in f.readlines()[1:]:
                    field = line.split()
                    if field[1] == "00000000" and int(field[3], 16) & 2:
                        routes.append((int(field[6]),
                                       socket.inet_ntoa(struct.pack("<I", int(field[2], 16)))))
            return min(routes)[1] if routes else None
        text = subprocess.run(["/sbin/route", "-n", "get", "default"], timeout=3,
                              stdout=subprocess.PIPE, stderr=subprocess.DEVNULL).stdout
        found = re.search(rb"gateway: (\d+\.\d+\.\d+\.\d+)\s", text)
        return found.group(1).decode("ascii") if found else None
    except (OSError, ValueError, IndexError, subprocess.SubprocessError):
        return None


class PortOpener:
    """Opens the port, keeps it open and closes it. say(line) gets plain text."""

    def __init__(self, gateway, local, port, say, pmp_port=5351,
                 ssdp=(("239.255.255.250", 1900),)):
        self.args = (gateway, local, port, pmp_port, tuple(ssdp))
        self.port, self.say = port, say
        self.method = None
        self.outside = None

    def open(self):
        """Try every way. Returns seconds until the next call, or None if there is no hope."""
        refused = None
        for way in (Pcp, NatPmp, Upnp):
            method = way(*self.args)
            try:
                outside, lifetime = method.open()
            except Refused as error:
                refused = error
            except Exception:           # not offered, or the reply made no sense
                pass
            else:
                self.method, self.outside = method, outside
                self.say("Your router has %s UDP port %d." % (
                    "a rule for" if getattr(method, "keep", False) else "opened", self.port))
                for line in describe_outside(outside):
                    self.say(line)
                return self.pause(lifetime)
        if refused:
            self.say("Your router refused to open the port: %s." % refused)
        else:
            self.say("Your router does not support opening ports by itself, or this is switched "
                     "off.")
        self.say("The server works, but friends outside your home need UDP port %d forwarded by "
                 "hand." % self.port)
        return None

    @staticmethod
    def pause(lifetime):
        return max(30, min(lifetime, LEASE) / 2)

    def renew(self):
        try:
            outside, lifetime = self.method.open()
        except Exception:
            self.method.service = None  # a restarted router may have moved its UPnP service
            self.say("The router did not renew the open port. Trying again in %d seconds."
                     % RETRY_AFTER)
            return RETRY_AFTER
        if outside != self.outside:
            self.outside = outside
            for line in describe_outside(outside):
                self.say(line)
        return self.pause(lifetime)

    def close(self):
        if self.method is None or getattr(self.method, "keep", False):
            return                      # nothing of ours to close
        try:
            closed = self.method.close()
        except Exception:
            closed = False
        self.say("The router closed the port again." if closed else
                 "The router did not confirm closing the port. It will close by itself within "
                 "an hour.")


def port_helper(port, bind, test_router):
    """The second process. It ends, and closes the port, when its input is closed."""
    def ended(seconds):
        return bool(select.select([sys.stdin], [], [], seconds)[0])

    if test_router:                     # simulated router; can only be this machine
        pmp_port, ssdp_port = map(int, test_router.split(":"))
        opener = PortOpener("127.0.0.1", "127.0.0.1", port, show, pmp_port,
                            [("127.0.0.1", ssdp_port)])
    else:
        gateway = default_gateway()
        if gateway is None or not is_home_address(gateway):
            show("Cannot open the port: this computer's way to the internet is not a home router "
                 "(is a VPN on?).")
            return 0
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.connect((gateway, 9))  # picks our address; nothing is sent
            local = sock.getsockname()[0]
        if bind not in ("0.0.0.0", local):
            show("Cannot open the port: the server listens on %s only, and the router is reached "
                 "from %s." % (private(bind, "one address"), private(local, "another")))
            return 0
        opener = PortOpener(gateway, local, port, show,
                            ssdp=[("239.255.255.250", 1900), (gateway, 1900)])
    pause = opener.open()
    while pause is not None and not ended(pause):
        pause = opener.renew()
    opener.close()
    return 0


class HelperProcess:
    """The server's side of port_helper."""

    def __init__(self, port, bind, test_router):
        self.process = subprocess.Popen(
            [sys.executable, "-I", os.path.abspath(__file__), "--port", str(port), "--bind", bind,
             "--port-helper"] + (["--test-router", test_router] if test_router else []),
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            start_new_session=True)     # Ctrl-C is for the server, which then ends the helper
        self.output = self.process.stdout.fileno()
        self.partial = b""
        self.spoke = False

    def lines(self):
        """New lines from the helper, or None when it has ended. Call when output is ready."""
        data = os.read(self.output, 4096)
        if not data:
            return None
        self.spoke = True
        *lines, self.partial = (self.partial + data).split(b"\n")
        self.partial = self.partial[:4096]
        return [line.decode("utf-8", "replace") for line in lines]

    def stop(self):
        try:
            rest, _ = self.process.communicate(timeout=6)
        except subprocess.TimeoutExpired:
            self.process.kill()
            rest, _ = self.process.communicate()
        return (self.partial + rest).decode("utf-8", "replace").splitlines()


# ---- the program ----------------------------------------------------------

class LogFile:
    """Appends lines with their time. At the size limit the older half is thrown away."""

    OUR_LINE = re.compile(rb"\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3} ")

    def __init__(self, path, limit=LOG_FILE_LIMIT):
        self.limit = limit
        if os.path.exists(path) and not os.path.isfile(path):
            raise OSError("it is not a normal file")
        self.file = open(path, "a+b", buffering=0)
        self.size = self.file.seek(0, os.SEEK_END)
        self.file.seek(0)
        if self.size and not self.OUR_LINE.match(self.file.read(30)):
            self.file.close()
            raise OSError("it exists and is not a log of this server")

    def write(self, text):
        now = time.time()
        stamp = "%s.%03d %s  " % (time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(now)),
                                  now % 1 * 1000, time.strftime("%z", time.localtime(now)))
        data = "".join(stamp + line[:1000] + "\n" for line in text.splitlines()[:50]).encode(
            "utf-8", "replace")
        if self.size + len(data) > self.limit:
            self.forget_older_half()
        self.file.write(data)
        self.size += len(data)

    def forget_older_half(self):
        self.file.seek(max(0, self.size - self.limit // 2))
        newer = self.file.read()
        newer = newer[newer.find(b"\n") + 1:]
        self.file.truncate(0)
        self.file.write(newer)          # opened for appending, so this starts at 0
        self.size = len(newer)

    def close(self):
        self.file.close()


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
    parser.add_argument("--log", metavar="FILE",
                        help="also append the messages to this file (at most 5 MB, without "
                             "nametags or IP addresses)")
    parser.add_argument("--open-port", action="store_true",
                        help="ask your home router to forward the port while the server runs")
    parser.add_argument("--port-helper", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--test-router", help=argparse.SUPPRESS)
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


def banner(bind, port, open_port=False):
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
    if open_port:
        show("Asking your router to open UDP port %d for players elsewhere..." % port)
    else:
        show("Players elsewhere type your public IP address. For that, your router must")
        show("forward one UDP port, %d, to this computer. Players forward nothing." % port)
    show()
    show("Press Ctrl-C to stop.")
    show()


def main(argv=None):
    args = parse_args(argv)
    if args.port_helper:
        return port_helper(args.port, args.bind, args.test_router)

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
            log_file = None
            if args.log:
                try:
                    log_file = LogFile(args.log)
                except OSError as error:
                    print("Cannot start: the log file %s cannot be used: %s"
                          % (args.log, error.strerror or error), file=sys.stderr)
                    return 1

            def note(text):
                nonlocal log_file
                if log_file is None:
                    return
                try:
                    log_file.write(for_file(text))
                except OSError as error:
                    log_file = None
                    show("The log file stopped working: %s" % (error.strerror or error))

            def log(text):
                show(time.strftime("%H:%M:%S  ") + for_console(text))
                note(text)

            port = sock.getsockname()[1]
            banner(args.bind, port, args.open_port)
            note("Server started on UDP port %d" % port)
            relay = Relay(make_sender(sock), log=log)
            helper = side = None
            no_helper = "Could not ask the router to open the port. The server works without it."
            if args.open_port:
                try:
                    helper = HelperProcess(port, args.bind, args.test_router)
                except OSError:
                    log(no_helper)

            def helper_spoke():
                lines = helper.lines()
                for line in lines or ():
                    log(line)
                if lines is None and not helper.spoke:
                    log(no_helper)
                return lines is not None

            if helper:
                side = (helper.output, helper_spoke)
            try:
                serve(sock, relay, side=side)
            except KeyboardInterrupt:
                # A second Ctrl-C must not cut the goodbye short.
                signal.signal(signal.SIGINT, signal.SIG_IGN)
                signal.signal(signal.SIGTERM, signal.SIG_IGN)
                close(relay)
                show()
                if helper:
                    for line in helper.stop():
                        log(line)
                show("Server stopped.")
                note("Server stopped")
    except KeyboardInterrupt:           # stopped before it was running
        show("\nServer stopped.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
