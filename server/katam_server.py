#!/usr/bin/env python3
"""Relay server for Amazing Mirror 3DS co-op. Python 3.8+, no extra packages.

    python3 katam_server.py [--port N] [--bind ADDR] [--log FILE] [--open-port]

The wire format is defined in docs/PROTOCOL.md. This program never runs the game
and needs no ROM. `Relay` holds all protocol rules and touches no socket, clock or
random source of its own; `serve` connects it to a real UDP socket.

It is one file on purpose: people copy it to a computer and start it. Its parts, in order:
    Forwarding      which INPUTs a player with a jammed connection gets, and when
    Relay           the protocol: joining, save, game, leaving, timers. Same rules as net/host.c
    serve           socket, clock and signals
    Pcp...PortOpener, port_helper    --open-port, in a process of its own
    Writer, LogFile, main            output and command line
"""
import argparse
import collections
import errno
import hmac
import ipaddress
import os
import queue
import re
import secrets
import select
import signal
import socket
import struct
import subprocess
import sys
import threading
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
VERSION = 3
MAX_DATAGRAM = 1200
MAX_PLAYERS = 4
SERVER_SLOT = 0xFF

(HELLO, WELCOME, REFUSE, LOBBY, PING, PONG, START_REQ, SAVE_CHUNK, SAVE_ACK, START,
 START_ACK, INPUT, DROP, DROP_ACK, CHECKSUM, DESYNC, BYE, INPUTS, COLOUR,
 TREASURES) = range(1, 21)

(BAD_VERSION, WRONG_ROM, WRONG_BUILD, SESSION_FULL, GAME_STARTED, BAD_NAMETAG) = range(1, 7)
REFUSE_TEXT = {
    BAD_VERSION: "The game has a different version than the server",
    WRONG_ROM: "Different ROM than the other players",
    WRONG_BUILD: "Different version than the other players",
    SESSION_FULL: "The game is full",
    GAME_STARTED: "The game has already started",
    BAD_NAMETAG: "That name isn't allowed",
}

IN_LOBBY, SENDING_SAVE, IN_GAME = 0, 1, 2
# BYE reasons, server to client. BEHIND: no new inputs. TOO_LATE: the slot was gone. UNKNOWN: this
# server never saw that client, so it was restarted.
SERVER_CLOSED, TIMED_OUT, BEHIND, SAVE_STALLED, TOO_LATE, UNKNOWN = range(6)
# Reasons in DROP. The first three are the client's own BYE reasons.
GONE_LEFT, GONE_APP_CLOSED, GONE_ERROR, GONE_TIMED_OUT, GONE_BEHIND = range(5)
LEFT_TEXT = {1: "closed the game", 2: "left because of an error"}   # client to server

HEADER = struct.Struct("<4sBBBBQ")
S_HELLO = struct.Struct("<I20s16sB12sB")
S_WELCOME = struct.Struct("<IBB")
S_REFUSE = struct.Struct("<IBB64s")
S_LOBBY = struct.Struct("<IBBBB" + "B12s" * MAX_PLAYERS + "%dHI" % MAX_PLAYERS
                        + "4s4H4HB36s")
S_U32 = struct.Struct("<I")
S_START_REQ = struct.Struct("<II")
S_CHUNK = struct.Struct("<IIHHH")
S_SAVE_ACK = struct.Struct("<I16s")
S_START = struct.Struct("<IIB3xI4B4s")
S_INPUT = struct.Struct("<II4IbB")
S_DROP = struct.Struct("<IIIBBB")
S_DROP_ACK = struct.Struct("<IB")
S_CHECKSUM = struct.Struct("<IIQ")
S_DESYNC = struct.Struct("<IIB3x4Q")
S_COLOUR = struct.Struct("<HB")
S_TREASURES = struct.Struct("<HB36s")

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
    COLOUR: HEAD + S_COLOUR.size,
    TREASURES: HEAD + S_TREASURES.size,
}
CHUNK_HEAD = HEAD + S_CHUNK.size
INPUT_HEAD = HEAD + S_INPUT.size

CHUNK_SIZE = 1024
MAX_SAVE = 131072
MAX_KEYS = 64            # inputs in one packet
MAX_ROLLBACK = 24        # highest limit a console may announce
MAX_AHEAD = 32           # frames ahead of the slowest other player; a console stops at its limit
KEEP_FRAMES = 1024       # inputs kept per player, to check repeats against
MAX_CHECKSUMS = 32       # unmatched checksums kept per player
OWN_COLOUR = 0xFF        # the slot's own; others are spray paints
SAVE_PAINTS = 14         # 0..13: the game's spray paints, found in the save
PAINTS = 24              # all; 14..23 are there from the start, for everybody
PAINTS_AT = 20           # in the treasures, u32: bit n is paint n
NO_TREASURES = bytes(36)

TICK_EVERY = 0.010
LOBBY_EVERY = 0.250
CHOICE_EVERY = 0.100     # one player's choices make the server send LOBBY no more often
PING_EVERY = 1.0
MAX_PINGS = 32           # unanswered PINGs remembered per player
PING_UNKNOWN = 0xFFFF   # in LOBBY
RESEND_EVERY = 0.100     # START, DROP and DESYNC
DESYNC_COPIES = 10
BYE_EVERY = 0.020
BYE_COPIES = 3
BYE_AGAIN = 0.5          # and again, if a removed client still sends after so long
MAX_REMOVED = 8          # removed clients remembered for that
CLOSE_WITHIN = 0.060     # longest delay on exit, to tell the players
CHUNK_RESEND = 0.500     # longer than an overseas round trip
TIMEOUT = 12.0           # a console can be without Wi-Fi for several seconds
LOBBY_TIMEOUT = 5.0      # for a silence that began in the lobby: it must not delay the start

# Slow connections: see Forwarding.
TICK = 1 / 60
REPEAT_TICKS = 12        # longest wait between repeats without news
STEPS = (1, 2, 4, 8, 12) # ticks between packets for a player whose connection is jammed
JAMMED = 0.200           # an answer this much later than the fastest one: a queue on the way
STUCK = 0.500            # the same for confirmations of INPUTs, which loss delays as well
SILENCE = 0.250          # nothing heard for so long: the connection was gone, not jammed
PING_AGAIN = 0.250       # PINGs follow each other this fast while an answer is late
CALM = 1.0               # without a late answer for so long: send more often again...
CALM_MAX = 32.0          # ...later each time, if that brings the queue back...
CALM_AGAIN = 5.0         # ...within this time
SLOW_LOG_EVERY = 60.0    # say so at most this often per player
FREE_STEPS = 2           # up to this step at once; further only if the game is slow as well:
SLOW = 0.85              # share of the full speed...
SLOW_FOR = 1.5           # ...during this time
SAME = 0.080             # late answers that differ by less than this from the start: no queue, the
SAME_ANSWERS = 4         # way is just longer now. So many after the first one decide it
DECIDED = 2.0            # after this time they can no longer
NEW_ROUTE = 10.0         # the same, if sending less did not help for so long
# Without progress, while the others wait for it. Well above TIMEOUT, so that whoever was silent for
# so long still has time to catch up.
STALL = 25.0
HOLD_SLOT = 2.0          # how long a slot waits for the first packet with the token
MAX_JOINING = 2048       # clients remembered that have not sent one yet
NEVER = float("-inf")
PROBE_COPIES = 3         # PINGs to a new address after each packet from it
MAX_PROBES = 4           # new addresses tried at a time, per player

LOG_BURST = 40           # join/leave/refuse lines allowed at once...
GAME_LOG_BURST = 20      # ...lines about games, which have their own allowance...
LOG_PER_SECOND = 1.0     # ...and how fast both refill
REFUSE_LOG_EVERY = 30.0  # do not repeat the same refusal sooner than this
REFUSE_LOG_MAX = 256
LOG_FILE_LIMIT = 5000000

NAMETAG_CHARS = frozenset(
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 -_.")

# HAN_BITS_BEGIN (generated by ctr/tools/zh_font.py; do not edit)
NAMETAG_HAN_FIRST = 0x4e00
NAMETAG_HAN_COUNT = 19546
NAMETAG_HAN_BITS = bytes.fromhex(
    "fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffdffffffffffffffffff"
    "ffffffffffffffffffffffffffffeffffffbfeffffffffffffffffff7fffffffeffffb6ffdfffffffeeffffffbfffbff"
    "ff7fffffbf3fdefffbfff7ffffffffffffffff7fffdfffffffffffbfffffeffffffffffffffffdffbfff77ffbfffbffb"
    "fffffffcffffffffffffffefffafffff7fbff5fffffffffffffffffffffffffffdffffffef7fffefffffffefffffffff"
    "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffeffffefffffffffeffffffffffffffffffffffff"
    "fffffffffffffffffbfffffeffffffffeffffdfffff7ffffafffdf5ffffff6ffe7fefbfeaffbfed8ffffdeffffffbfff"
    "fffffffffffffffffffffbfffffffffdffffffffffffffefffffffffffffffffffffff7efffffbfffffcdfffbfff3fff"
    "bfdffffbffefffeffffdfff7f7ffdffffffefdbfffff9fffd7dff7bfffffff7ffffffffffffffffffffffffffbffffff"
    "ff7fffffefffffffffffffeffffffffffffffefff7dfdcf3ff7edffdfedfffffffdffffeffbed7fffbfbffffff7f2fef"
    "fffffaffffffffffff7ffffffffbfbffffffffffbffdb7ffffffffffffdffff7f7ffffffeffffffff7fffffffffff7ff"
    "fffffffffffffffbbfffff7bfcffffdfff7fffeeffdff7bffebedff8fffffffefffffffff7ffeffffff7faffff5ffeff"
    "fffffffffde9ffebfebf7fbeffffffffffffffffffbfff7ffbfffff6ffffffffffffffffff7fffbffdfffffffffdffff"
    "ffffffffffff7ffefffffffefdfffffffbfffffecff7fffffffdfffffbfffffeffefffffff3ff7f7f6ffffffffffff74"
    "f5efffffff7fffcfdfff9ffafdbcfdfffbfffffffffdffffffffffffdfffffffffffffffffffffffffffffffffffffff"
    "ffffffffffffffffffffffffffffefffffffefffffffffffffffe7ffffffffff77bbfffffff7ffefff75dfdff8fffeef"
    "ffdffffffffbffffffffffffdff3d7ff7dea76fffedffffffff7fffffffffff7ffffffdeffffffbffadbffbff7ffffbf"
    "ffff7fffbfbbfff7ffffffffffffffffbffffffbfdefbfffff7fefff7ffbfff7b9fffffdfffffffffffffbf7ffffffff"
    "befffffffffffbfffbffffffffffffedbdffefffffffffffff7bffbbfffffffbffbdfeffcfff7fff77ffffffdfffffef"
    "ffffdffffffffffeffffbfffefffff7fffffbfdfffffffdbbbffbffffffd7dfe7ffffffb6fef7ffffdfff7ffeea9e7ef"
    "fffd93ff7fffee2fffe3ffffbf7d3e9fff5ffffbffffeefffffffdfffffffffffffffffffbfdffffefffffcf17bdfdff"
    "fbffffffffffffffffffffffffff7fffffffffffffffffffffffffffffeffbffffffdfefff7fffffffffff5ffff79fff"
    "fff7ffffffffffffff7fffffffffff9ffdfffffffffffffdfffffeffeffbfffffffffffffffefffff7fffff7fff7ffeb"
    "ffff7ee79fffdffff7fffffffff7fffff7fffbbeffdfffd6ffdffffdbffe5bffeeeb67ffeff5ffdffff9befffefbf7ff"
    "fdffffff7ffffd7fffedffffffffdf7ff9f7ffff7ffaffffffffffffffdfffefffbfff8fbffbfffefffff7bffffbffff"
    "7f7bd7bebbfdffffffbfdffff7efbffffffff6ffdff2ffffff7fbfffffffdffffff7fbffffdffff3fffffffffdffbf7f"
    "ff7fffffffffffffffffffffeffffffffdffbfffffffffffffdffdffffffefffff7ffffffdfffbff7deefdf7ffc7fffb"
    "3ffe2fdffffffffffffffffffffffff7fffffffffffffffffffffddfffff7fdfffffffd7ff7ffffdff7fd7f9ffffffff"
    "fffffffffff6ffffffffd7dffafefffffffbeffefffffffffbffffdffffffffffffcffffffffffffbe3affffbffffdff"
    "ffffffffeffff7ffffffffffdffffff5fffbffffffffffff7fbffffcffffbf7ffffaff7fd2fff6ffffffffffffffffff"
    "ffeffbffefdf7fffff7fffdfffdfffffffffffffffffdffffffbfb7fffbfffe7ff67febffbff5997fdfdffff7fffdfff"
    "dffdffdfffdf7bf7ffffffffffffff7fffbef7ffffff7efdffff7bfefff6ffdff7fffefbffffafffbbbbfdb57ffdfdff"
    "fffffffbffffbffffffff7fbf7ffddffffffffffdffffffffdffffefffdf7fee7feffffffffffffffffffffffff7f77f"
    "fb7ffffe7effbfef6fbffffffefffdfa7ff7fffdffffffffffffffffffffffffffffffffffffffe7f7f3ffffffdfffff"
    "fffffffffffffff763f77de7ffffffbfffffffffff7ffabddefff5dfbfe7fffeffffdbfffffffff6ff7ffffff7ffffff"
    "ffffffffffffffffffffffbfffffffffffcfeffffdef7fffefff4bfffffffdffffffffff2ffffbffdfffffaf7fffffff"
    "ffffcffffbfbffeffbffffffffffbfffffd7f3f9eeff7f77fffedfffffffbffbfffeceefef5ffffefff7ffbb77dfffff"
    "defeff7dfdb7ff7ffce6febfffffffff957ff7ffa3ff9effffee6ffe5fdeffb57f9dffcdfffffd3febdffedfbfafdffd"
    "ffbffb9f7effff6f9ef7bdb7fadfbdeff76eeb6d6ff2fdb5d7fdb7df85f9fffff7fffffffffffff7ffffbffffffbffff"
    "fdeffffdfffffffeffdfffdfffffffff7feddffff7bdfefefbefffffffffff6efdfeffafdfb7ffdbfffeff6affbfffff"
    "feffdffeffeff3fffffffdf7bfdfdfffffbfbfff3b9dfcf9ffffefebfffffff3ff9ff89febbffffdf7fffffffafff5fb"
    "efffebffeff7ffffffffffff6ffffffff7fffffffffffffffffff6ffffeffffffffffdffdbffffe3dfdffffffbdfffef"
    "3bf6ef7ffffffdfffffffffffffffffffffffffffffffffde6fffffebf7dfefffdffdfffffffffffffffefff7f77ffff"
    "bcffdffdffffffffffffff7fffffff613edf3ae7f9ffffffffffffffffffffbffffffffffffeffffffff3fb7fffeffff"
    "bfff7fbffefecffdfffdffffffeffffffffffffbffff7fffffffffbbffffffffffffffffdffbfffffffffffffffffff7"
    "fffffffffffffefbfffffffffffff6ffffafffefdffd7fffeffffbfffffffff3f7ffffeffdbfffbfffffdffffffeffff"
    "bdffff7fffffff3fefffffffdffffefefffbffffffffffff7ffff7fffffdffffffbfff1fff7fdffbaffffffbffff7ff7"
    "dfffffffffff7fdfffffffff3f7ff7fffffff6afd57dfff75fffd7ffffefffffbfffdffffbfdfff7ffdf3ffd3feff7f7"
    "fefffffffffffffffffffffffffffffffffffffffffffffff7ffffffffffffffffffffffffff7fffdf7ffddfefffffff"
    "fffffffffffffffffdfffffffffffffffffffffffffffffffffee7de5ffffffff3ff7fffbef7fffb77b7ff7fffffffff"
    "ffff7fffffff1fffeb5fffffeffffeffefdfffffd73fff3ffffefddff7feffffffbffbfff7ffee357dfaffffffeffdfa"
    "fff6ffffdf7ffeffff7fefdffefffffffffffffffbfffffffbffffbfbeffdffdefffff7effffbdeb6ffdffdf75ffffff"
    "fffffffffff1efffffffffff7fffb7f9ffff7ffdffcfd6fffff3bffffffffffcbfffffdffffffffbffff76ffffe7efff"
    "ffff7fff3fff6ffffef7ffafed7fefffffffffdffffffffffffffffffc7e7befffe7ffee5fffdffdfbffbbffbbffeffd"
    "fffffc6fbfdeddff7ffbed7fffffbfffbbaf7cfffffffff7ffffff5ffdbf3fff4efbfff4ebffffffffffbfff7dffd5ff"
    "ffff7fefdbf55effffffffffeffffdb9ffff79ffffffff6feefbfe0f087aff1f"
)
# HAN_BITS_END


def han_supported(cp):
    i = cp - NAMETAG_HAN_FIRST
    return 0 <= i < len(NAMETAG_HAN_BITS) * 8 and (NAMETAG_HAN_BITS[i >> 3] >> (i & 7)) & 1


def valid_nametag(tag):
    if not 1 <= len(tag) <= 12 or tag[0] == 32 or tag[-1] == 32:
        return False
    try:
        text = tag.decode("utf-8")
    except UnicodeDecodeError:
        return False
    for c in text:
        if c in NAMETAG_CHARS:
            continue
        cp = ord(c)
        if 0x4e00 <= cp <= 0x9fff and han_supported(cp):
            continue
        return False
    return True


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


class Forwarding:
    """Decides which INPUTs one player gets, and when.

    Every INPUT holds all inputs that are not confirmed yet, so leaving one out loses nothing: a
    later one repeats them, and its sender goes on sending until they are confirmed. If a
    player's connection carries fewer packets than the others send, they pile up in a queue on the
    way until everybody waits for inputs that are seconds old. So:

    - Normally everything is passed on at once, as it is.
    - While answers show such a queue, the latest INPUTs of all others go to this player in one
      packet, at most one per tick, then every second tick and so on. Repeats without news are
      left out more and more.
    - When answers are quick again, the way back takes the same steps.
    - A route can also become longer without any queue. Then sending less only hurts. A queue grows,
      so answers that are late by the same time from the start mean a longer way.
    """

    def __init__(self):
        self.latest = {}                # sender -> (end, ack, INPUT body)
        self.said = {}                  # sender -> [end, ack, copies, time] of the last one sent
        self.best = None                # fastest answer so far, seconds
        self.step = None                # index in STEPS while the connection is jammed
        self.back_at = NEVER            # end of the last silence
        self.sent = self.changed = self.late_at = self.late_since = NEVER
        self.calm = CALM
        self.open = {}                  # sender -> {end: time it first went out}, not confirmed yet
        self.took = []                  # the late answers in a row, seconds
        self.marks = collections.deque()    # (time, frame that all others had reached)
        self.jams = 0                   # how often, for the tests

    @property
    def ticks(self):
        return 1 if self.step is None else STEPS[self.step]

    def late(self, took):
        return self.best is not None and took > self.best + JAMMED

    def answered(self, took, now):
        """A PING came back."""
        if self.best is None or took < self.best:
            self.best = took
        if not self.late(took):
            self.took.clear()
        elif len(self.took) < MAX_PINGS:
            self.took.append(took)
        self.judge(self.late(took) and now - took >= self.back_at, took, now)
        if self.step is not None and len(self.took) > SAME_ANSWERS and self.steady():
            self.best, self.late_since = min(self.took), NEVER
            self.step, self.changed = None, now
            self.took.clear()

    def steady(self):
        """The first one may have gone one way before and one way after the change."""
        took = self.took[1:]
        return not took or max(took) - min(took) < SAME

    def slow(self, now):
        """The game has not run at full speed lately."""
        if not self.latest or not self.marks or now - self.marks[0][0] < SLOW_FOR - 0.1:
            return False
        since, frame = self.marks[0]
        return self.reached() - frame < SLOW * (now - since) / TICK

    def reached(self):
        return min(end for end, _, _ in self.latest.values())

    def judge(self, late, took, now):
        if late:
            if self.late_since == NEVER:
                self.late_since = now
            self.late_at = now
            if self.step is None:
                if now - self.changed < CALM_AGAIN:
                    self.calm = min(CALM_MAX, 2 * self.calm)
                self.step = 0 if len(self.latest) > 1 else 1
                self.changed = now
                self.jams += 1
            elif (self.step + 1 < len(STEPS)
                  and (self.step < FREE_STEPS or self.slow(now))):
                if now - self.changed >= PING_AGAIN:
                    self.step += 1
                    self.changed = now
            elif now - self.late_since >= NEW_ROUTE:
                self.best, self.late_since = took, NEVER
            return
        self.late_since = NEVER
        if self.step is None:
            if now - self.changed >= CALM_AGAIN:
                self.calm = CALM
        elif now - max(self.late_at, self.changed) >= self.calm:
            self.step = self.step - 1 if self.step else None
            self.changed = now

    def confirmed(self, sender, end, now):
        """This player has all inputs of `sender` before frame `end`."""
        ends = self.open.get(sender, {})
        if end in ends:
            took = now - ends[end]
            if self.best is not None and took > self.best + STUCK and ends[end] >= self.back_at:
                self.judge(True, took, now)
        for e in [e for e in ends if e <= end]:
            del ends[e]

    def suspicious(self, now):
        """Something takes too long. Loss does that too, so only PINGs can tell. They take up room
        themselves, so at the last step only while they can show that the way is just longer."""
        if self.step is not None:
            return (self.step + 1 < len(STEPS)
                    or (now - self.late_since < DECIDED and self.steady()))
        return any(self.late(now - next(iter(e.values()), now) + JAMMED / 2)
                   for e in self.open.values())

    def news(self, sender):
        end, ack, _ = self.latest[sender]
        last = self.said.get(sender)
        return last is None or end > last[0] or ack > last[1]

    def due(self, sender, now):
        """Whether a repeat should go out now."""
        last = self.said[sender]
        return now - last[3] >= (min(REPEAT_TICKS, 1 + last[2] // 2) - 0.5) * TICK

    def add(self, sender, end, ack, body, now):
        """An INPUT for this player came in. Returns [(sender, body)] to send now."""
        held = self.latest.get(sender)
        # One that was overtaken on the way must not replace a newer one that still waits.
        if self.step is None or held is None or (end, ack) >= held[:2]:
            self.latest[sender] = (end, ack, body)
        if not self.marks or now - self.marks[-1][0] >= 0.1:
            self.marks.append((now, self.reached()))
            while now - self.marks[0][0] > SLOW_FOR + 0.1:
                self.marks.popleft()
        if self.step is None:
            return self.send([sender], now)
        return self.pending(now)

    def pending(self, now, spare=-0.5):
        """What waits for its turn while the connection is jammed, if it is its turn now."""
        if self.step is None or now - self.sent < (self.ticks + spare) * TICK:
            return []
        return self.send([s for s in self.latest if self.news(s) or self.due(s, now)], now)

    def overdue(self, now):
        """The same if no INPUT came in that would have taken it along: others wait as well."""
        return self.pending(now, 1) if any(self.news(s) for s in self.latest) else []

    def send(self, out, now):
        if not out:
            return []
        self.sent = now
        for s in out:
            end, ack, _ = self.latest[s]
            self.said[s] = [end, ack, 0 if self.news(s) else self.said[s][2] + 1, now]
            ends = self.open.setdefault(s, {})
            if len(ends) < MAX_KEYS:
                ends.setdefault(end, now)
        return [(s, self.latest[s][2]) for s in out]

    def forget(self, sender):
        self.latest.pop(sender, None)
        self.said.pop(sender, None)
        self.open.pop(sender, None)


def is_newer(seq, than):
    """For the u16 that counts a player's choices."""
    return 0 < (seq - than & 0xFFFF) < 0x8000


class Client:
    """One occupied slot."""

    def __init__(self, slot, addr, nonce, tag, token, rom, build, max_rollback,
                 now):
        self.slot = slot
        self.addr = addr
        self.hello_addr = addr
        self.nonce = nonce
        self.tag = tag
        self.token = token              # 8 bytes, as on the wire
        self.rom, self.build = rom, build
        self.max_rollback = max_rollback    # frames; the server only passes it on
        self.joined_at = now
        self.last_rx = now
        self.progress_at = now          # when it last brought the transfer or game along
        self.probes = {}                # unproven address -> [stamp, copies left, next time]
        self.next_ping = now
        self.pings = {}                 # stamp not yet answered -> time sent
        self.ping_ms = None             # round trip, for display only
        self.colour = OWN_COLOUR        # as chosen, not checked
        self.colour_seq = 0
        self.has_treasures = 0
        self.treasures = NO_TREASURES   # of this player's save; the leader's count
        self.treasures_seq = 0
        self.told_at = NEVER            # when a choice last made the server send LOBBY
        self.choice_waits = False       # a newer one has not gone out yet
        self.clear_save()
        self.clear_game()

    @property
    def name(self):
        return "Player %d (%s)" % (self.slot + 1, self.short_name)

    @property
    def short_name(self):
        return private(self.tag.decode("utf-8"), "slot %d" % self.slot)

    def clear_save(self):
        self.loaded = False
        self.held = 0                   # bit i set: this client holds chunk i
        self.acked = 0                  # every chunk it ever acknowledged
        self.chunk_sent = {}            # chunk index -> time last sent

    def clear_game(self):
        self.started = False
        self.next_start = 0.0
        self.next_frame = 0             # "next[slot]" in the spec
        self.keys = bytearray()         # u16 inputs for frames base..next_frame-1
        self.base = 0
        self.checksums = {}             # frame -> hash, not yet compared
        self.forwarding = Forwarding()
        self.slow_logged = NEVER


class Allowance:
    """Limits how many log lines strangers can cause."""

    def __init__(self, burst):
        self.burst = self.credit = float(burst)
        self.time = None

    def take(self, now):
        if self.time is not None:
            self.credit = min(self.burst, self.credit
                              + max(0.0, now - self.time) * LOG_PER_SECOND)
        self.time = now
        if self.credit < 1.0:
            return False
        self.credit -= 1.0
        return True


class Relay:
    """The protocol. Call handle() per datagram and tick() about every 10 ms.

    send(data, addr) must not block. rand(n) returns n unpredictable bytes. An address is a
    tuple that starts with IP and port; the relay only compares it and hands it back to send.
    """

    def __init__(self, send, rand=secrets.token_bytes, log=lambda text: None):
        self.send = send
        self.rand = rand
        self.log = log
        self.slots = [None] * MAX_PLAYERS
        # Clients that have not shown yet that WELCOME arrived, oldest first. Strangers can fill
        # this up, so nothing may search through it.
        self.joining = {}               # address -> client
        self.joining_tokens = {}        # token -> the same client
        self.held_since = [NEVER] * MAX_PLAYERS     # when each slot was last given to one
        self.lobby_seq = 0
        self.next_lobby = 0.0
        self.lobby_left = NEVER         # when Start was pressed last
        self.log_allowance = Allowance(LOG_BURST)
        self.game_log_allowance = Allowance(GAME_LOG_BURST)
        self.log_hidden = 0
        self.refuse_logged = {}
        self.goodbyes = []              # [packet, address, copies left, time of the next]
        self.removed = {}               # token -> [BYE packet, not before]
        self.reset()

    def reset(self):
        self.state = IN_LOBBY
        self.rom = None
        self.build = None
        self.clear_save()
        self.game_id = 0
        self.start_body = b""
        self.colours = bytes([OWN_COLOUR]) * MAX_PLAYERS    # in START
        self.has_treasures = 0          # of whoever leads or sends the save
        self.treasures = NO_TREASURES
        self.drops = {}                 # dropped slot -> [body, waiting slots, resend time]
        self.desync_sent = None         # the frame, once DESYNC was sent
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
        return self.empty and not self.goodbyes and not self.joining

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

    def say(self, now, text, allowance=None):
        """Log a line that strangers can trigger, so it is rate limited."""
        if not (allowance or self.log_allowance).take(now):
            self.log_hidden += 1
            return
        if self.log_hidden:
            self.log("(%d messages not shown)" % self.log_hidden)
            self.log_hidden = 0
        self.log(text)

    def say_game(self, now, text):
        self.say(now, text, self.game_log_allowance)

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
            client = self.confirm(slot, data[8:16], now)
            if client is None:
                self.remind(kind, data[8:16], addr, now)
                return
        if now - client.last_rx > SILENCE:
            client.forwarding.back_at = now
        client.last_rx = now
        if addr != client.addr:
            self.on_new_address(client, addr, data, now)
        self.HANDLERS[kind](self, client, data, now)

    def on_new_address(self, client, addr, data, now):
        """Follow a player whose router remapped them, once the new address has answered.

        Source addresses can be forged, so until then everything still goes to the old one. The
        packet itself counts at once: it has the token.
        """
        probe = client.probes.get(addr)
        if probe is None:
            if len(client.probes) >= MAX_PROBES:
                del client.probes[next(iter(client.probes))]
            probe = client.probes[addr] = [self.rand(4), 0, now]
        elif data[5] == PONG and data[HEAD:] == probe[0]:
            client.addr = addr
            client.probes.clear()
            return
        probe[1] = PROBE_COPIES
        self.send_probes(client, now)

    def send_probes(self, client, now):
        for addr, probe in client.probes.items():
            if probe[1] and now >= probe[2]:
                probe[1] -= 1
                probe[2] = now + RESEND_EVERY
                self.send(MAGIC + bytes((VERSION, PING, SERVER_SLOT, 0)) + client.token
                          + probe[0], addr)

    def on_hello(self, data, addr, now):
        nonce, rom, build, tag_len, tag, max_rollback = S_HELLO.unpack_from(data, HEAD)
        if data[4] != VERSION:
            self.refuse(addr, nonce, BAD_VERSION, now, data[4])
            return
        if (data[6] != SERVER_SLOT or data[8:16] != bytes(8)
                or not 1 <= max_rollback <= MAX_ROLLBACK):
            return
        earlier = self.joining.get(addr)
        for c in self.clients + ([earlier] if earlier else []):
            if c.nonce == nonce and addr in (c.hello_addr, c.addr):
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
        # Anyone can send a HELLO with a forged source address. Until the client has used its
        # token it gets nothing but WELCOME, decides nothing, and its slot can go to another.
        if earlier:
            self.forget_joining(earlier)
        elif len(self.joining) >= MAX_JOINING:
            self.forget_joining(next(iter(self.joining.values())))
        slot = min((i for i, c in enumerate(self.slots) if c is None),
                   key=lambda i: (self.held_since[i] if now - self.held_since[i] < HOLD_SLOT
                                  else NEVER, i))
        token = self.rand(8)
        while (token == bytes(8) or token in self.joining_tokens
               or any(token == c.token for c in self.clients)):
            token = self.rand(8)
        client = Client(slot, addr, nonce, tag[:tag_len], token, rom, build,
                        max_rollback, now)
        self.joining[addr] = self.joining_tokens[token] = client
        self.held_since[slot] = now
        self.welcome(client, addr)

    def forget_joining(self, client):
        del self.joining[client.addr], self.joining_tokens[client.token]
        if self.held_since[client.slot] == client.joined_at:
            self.held_since[client.slot] = NEVER

    def confirm(self, slot, token, now):
        """The first packet with the token of a joining client makes it a player."""
        client = self.joining_tokens.get(token)
        if client is None or client.slot != slot:
            return None
        self.forget_joining(client)
        if (self.state != IN_LOBBY or self.slots[slot] is not None
                or (self.rom is not None and client.rom != self.rom)
                or (self.build is not None and client.build != self.build)):
            # Another player was faster. The next HELLO gets a REFUSE with the reason.
            self.say_goodbye(client, TOO_LATE, now)
            return None
        self.slots[slot] = client
        self.rom, self.build = client.rom, client.build
        client.last_rx = client.next_ping = now     # measure at once
        self.say(now, "%s joined%s" % (client.name, private(" from %s:%d" % client.addr[:2], "")))
        self.send_lobby(now)
        return client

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
        """Each stamp that was really sent counts once."""
        sent = client.pings.pop(data[HEAD:], None)
        if sent is None or not 0 <= now - sent <= TIMEOUT:
            return
        if self.state == IN_GAME:
            client.forwarding.answered(now - sent, now)
        rtt = round((now - sent) * 1000)
        client.ping_ms = rtt if client.ping_ms is None else (client.ping_ms * 3 + rtt + 2) // 4

    def ping(self, client, now):
        """The stamp is random, so nobody can answer it before it arrives."""
        client.next_ping = now + PING_EVERY
        if len(client.pings) >= MAX_PINGS:
            del client.pings[next(iter(client.pings))]
        stamp = self.rand(4)
        client.pings[stamp] = now
        self.send_to(client, PING, stamp)

    def on_bye(self, client, data, now):
        self.remove(client, LEFT_TEXT.get(data[HEAD], "left"), min(data[HEAD], GONE_ERROR), now)

    # ---- colours and treasures ---------------------------------------------

    def save_owner(self):
        """The player whose save the game is or will be about."""
        return self.uploader if self.state == SENDING_SAVE else self.leader()

    def look_at_treasures(self):
        owner = self.save_owner()
        if self.state != IN_GAME and owner in self.clients:     # else the last ones stay
            self.has_treasures, self.treasures = owner.has_treasures, owner.treasures

    def colour_of(self, slot):
        client = self.slots[slot]
        if client is None:
            return OWN_COLOUR
        if self.state == IN_GAME:
            return self.colours[slot]
        paints = int.from_bytes(self.treasures[PAINTS_AT:PAINTS_AT + 4], "little")
        if client.colour < SAVE_PAINTS:
            allowed = self.has_treasures and paints >> client.colour & 1
        else:
            allowed = client.colour < PAINTS
        return client.colour if allowed else OWN_COLOUR

    def on_colour(self, client, data, now):
        seq, colour = S_COLOUR.unpack_from(data, HEAD)
        if self.state == IN_GAME or not is_newer(seq, client.colour_seq):
            return
        client.colour_seq, client.colour = seq, colour
        self.tell_choice(client, now)

    def on_treasures(self, client, data, now):
        seq, has, treasures = S_TREASURES.unpack_from(data, HEAD)
        if self.state == IN_GAME or has > 1 or not is_newer(seq, client.treasures_seq):
            return
        client.treasures_seq, client.has_treasures = seq, has
        client.treasures = treasures if has else NO_TREASURES
        if client is self.save_owner():     # nobody sees the others'
            self.tell_choice(client, now)

    def tell_choice(self, client, now):
        """The latest choice always goes out, at once or, if this player's last one was only just
        sent, a little later."""
        if now - client.told_at < CHOICE_EVERY:
            client.choice_waits = True
            return
        client.told_at = now
        self.send_lobby(now)

    # ---- sending the save -------------------------------------------------

    def on_start_req(self, client, data, now):
        save_len, save_crc = S_START_REQ.unpack_from(data, HEAD)
        if (self.state != IN_LOBBY or client is not self.leader() or len(self.clients) < 2
                or not 1 <= save_len <= MAX_SAVE):
            return
        self.state = SENDING_SAVE
        self.lobby_left = now
        self.uploader = client
        self.save_len = save_len
        self.save_crc = save_crc
        self.chunks = [None] * chunk_count(save_len)
        self.missing = len(self.chunks)
        client.progress_at = now
        self.say(now, "%s started the game. Sending the save." % client.name)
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
            client.progress_at = now
        if self.missing == 0 and not self.save_ready:
            if zlib.crc32(b"".join(self.chunks)) & 0xFFFFFFFF != crc:
                self.back_to_lobby(now, "The save arrived damaged")
                self.send_lobby(now)
                return
            self.save_ready = True
            client.loaded = True
            for c in self.clients:
                c.progress_at = now
            self.send_lobby(now)
        held = sum(1 << i for i, chunk in enumerate(self.chunks) if chunk is not None)
        self.send_to(client, SAVE_ACK, S_SAVE_ACK.pack(crc, held.to_bytes(16, "little")))

    def on_save_ack(self, client, data, now):
        crc, bitmap = S_SAVE_ACK.unpack_from(data, HEAD)
        if (self.state != SENDING_SAVE or not self.save_ready or client.loaded
                or crc != self.save_crc):
            return
        everything = (1 << len(self.chunks)) - 1
        acked = int.from_bytes(bitmap, "little") & everything
        if acked & ~client.acked:
            client.acked |= acked
            client.progress_at = now
        if acked:
            client.held |= acked        # an older ack may arrive late: take nothing back
        else:                           # its copy was damaged and it threw everything away
            client.held = 0
            client.chunk_sent = {}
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

    def stalled(self, client, now):
        """True if everyone is waiting for this client's part of the save transfer."""
        waited_for = not client.loaded if self.save_ready else client is self.uploader
        return (self.state == SENDING_SAVE and waited_for
                and now - client.progress_at >= STALL)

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
        limits = [c.max_rollback if c else 0 for c in self.slots]
        self.look_at_treasures()
        self.colours = bytes(self.colour_of(slot) for slot in range(MAX_PLAYERS))
        self.start_body = S_START.pack(self.game_id, self.random_u32(), mask, self.save_crc,
                                       *limits, self.colours)
        self.state = IN_GAME
        self.clear_save()               # everyone has it; free the memory
        self.say_game(now, "Game started with %d players: %s"
                      % (len(players), ", ".join(c.short_name for c in players)))
        for c in players:
            c.progress_at = now
            c.next_start = now + RESEND_EVERY
            self.send_to(c, START, self.start_body)

    def holding_up(self, now):
        """The player everyone else waits for, once that has lasted too long, or None.

        The others stop at the rollback limit, so they stand still too. The one to blame is
        furthest behind.
        """
        players = self.clients
        if self.state != IN_GAME or len(players) < 2:
            return None
        last = min(players, key=lambda c: (c.next_frame, c.progress_at))
        if (now - last.progress_at < STALL
                or max(c.next_frame for c in players) == last.next_frame):
            return None
        return last

    def on_start_ack(self, client, data, now):
        if self.state == IN_GAME and S_U32.unpack_from(data, HEAD)[0] == self.game_id:
            client.started = True

    def send_inputs(self, client, inputs):
        if len(inputs) > 1:
            self.send_to(client, INPUTS, inputs[0][1][:4] + bytes((len(inputs),))
                         + b"".join(bytes((slot,)) + body[4:] for slot, body in inputs))
        elif inputs:
            slot, body = inputs[0]
            self.send(MAGIC + bytes((VERSION, INPUT, slot, 0)) + client.token + body, client.addr)

    def on_input(self, client, data, now):
        fields = S_INPUT.unpack_from(data, HEAD)
        first, count = fields[1], fields[7]
        if self.state != IN_GAME or fields[0] != self.game_id:
            return
        keys = data[INPUT_HEAD:]
        end = first + count
        if (max(keys[1::2]) > 3 or first > client.next_frame or first < client.base
                or end > 0xFFFFFFFF):
            return
        # A DROP repeats only the last 64 inputs. Whoever leaves must not be so far ahead that
        # the others miss older ones.
        others = [c.next_frame for c in self.clients if c is not client]
        if others and end > min(others) + MAX_AHEAD:
            return
        # The first value received for a frame is final.
        known = 2 * (min(end, client.next_frame) - first)
        at = 2 * (first - client.base)
        if client.keys[at:at + known] != keys[:known]:
            return
        body = data[HEAD:]
        for other in self.slots:
            if other is None or other is client:
                continue
            client.forwarding.confirmed(other.slot, fields[2 + other.slot], now)
            self.send_inputs(other, other.forwarding.add(client.slot, end, fields[2 + other.slot],
                                                         body, now))
        client.started = True
        if end > client.next_frame:
            client.keys += keys[known:]
            client.next_frame = end
            client.progress_at = now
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
        if (self.state != IN_GAME or game_id != self.game_id or self.desync_sent is not None
                or frame > client.next_frame + MAX_KEYS or frame in client.checksums):
            return
        client.checksums[frame] = value
        if len(client.checksums) > MAX_CHECKSUMS:
            del client.checksums[min(client.checksums)]
        self.compare_checksums(frame, now)

    def compare_checksums(self, frame, now):
        players = self.clients
        if (self.desync_sent is not None or len(players) < 2
                or not all(frame in c.checksums for c in players)):
            return
        hashes = [0] * MAX_PLAYERS
        for c in players:
            hashes[c.slot] = c.checksums.pop(frame)
        if len({hashes[c.slot] for c in players}) == 1:
            return
        self.desync_sent = frame
        self.say_game(now, "DESYNC at frame %d: the games no longer match. %s" % (
            frame, ", ".join("%s %016x" % (c.name, hashes[c.slot]) for c in players)))
        body = S_DESYNC.pack(self.game_id, frame, sum(1 << c.slot for c in players), *hashes)
        for c in players:
            c.checksums.clear()
            self.send_to(c, DESYNC, body)
        self.desync = [body, DESYNC_COPIES - 1, now + RESEND_EVERY]

    # ---- leaving ----------------------------------------------------------

    def remove(self, client, why, reason, now):
        slot = client.slot
        self.slots[slot] = None
        self.say(now, "%s %s" % (client.name, why))
        players = self.clients
        if not players:
            self.reset()
            self.say(now, "Everyone left. Ready for a new game.")
            return
        if self.state == SENDING_SAVE:
            if len(players) < 2:
                self.back_to_lobby(now, "Not enough players left")
            elif client is self.uploader and not self.save_ready:
                self.back_to_lobby(now, "The save was only partly received")
            else:
                self.start_if_ready(now)
        elif self.state == IN_GAME:
            for c in players:
                c.forwarding.forget(slot)
            for other in list(self.drops):
                self.drops[other][1].discard(slot)
                if not self.drops[other][1]:
                    del self.drops[other]
            keys = bytes(client.keys[-2 * MAX_KEYS:])
            count = len(keys) // 2
            body = S_DROP.pack(self.game_id, client.next_frame, client.next_frame - count,
                               slot, reason, count) + keys
            self.drops[slot] = [body, {c.slot for c in players}, now + RESEND_EVERY]
            for c in players:
                self.send_to(c, DROP, body)
            self.say_game(now, "The CPU plays %s from frame %d"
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
        while len(self.removed) >= MAX_REMOVED:
            del self.removed[next(iter(self.removed))]
        self.removed[client.token] = [packet, now + BYE_AGAIN]

    def remind(self, kind, token, addr, now):
        """A client goes on that is none: it missed every BYE, or this server was restarted. The
        answer is never longer than the packet, and only the console with the token believes it."""
        if kind == BYE or token == bytes(8):
            return
        goodbye = self.removed.get(token)
        if goodbye is None:
            self.send(MAGIC + bytes((VERSION, BYE, SERVER_SLOT, 0)) + token + bytes((UNKNOWN,)),
                      addr)
        elif now >= goodbye[1]:
            goodbye[1] = now + BYE_AGAIN
            self.send(goodbye[0], addr)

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

    def send_lobby(self, now, routine=False):
        self.next_lobby = now + LOBBY_EVERY
        self.lobby_seq = (self.lobby_seq + 1) & 0xFFFFFFFF
        self.look_at_treasures()
        present = loaded = 0
        tags = []
        colour_seq, treasures_seq = [0] * MAX_PLAYERS, [0] * MAX_PLAYERS
        pings = [PING_UNKNOWN] * MAX_PLAYERS
        for slot, c in enumerate(self.slots):
            if c is None:
                tags += (0, b"")
                continue
            present |= 1 << slot
            loaded |= c.loaded << slot
            tags += (len(c.tag), c.tag)
            if c.ping_ms is not None:
                pings[slot] = c.ping_ms
            colour_seq[slot], treasures_seq[slot] = c.colour_seq, c.treasures_seq
            c.choice_waits = False
        # For who missed every DESYNC. Not before those are out, because they say more.
        desync = max(1, self.desync_sent) if self.desync_sent is not None and not self.desync else 0
        body = S_LOBBY.pack(self.lobby_seq, self.state, present, self.leader().slot,
                            loaded, *tags, *pings, desync,
                            bytes(self.colour_of(slot) for slot in range(MAX_PLAYERS)),
                            *colour_seq, *treasures_seq, self.has_treasures, self.treasures)
        for c in self.clients:
            if not routine or c.forwarding.step is None or self.lobby_seq % 4 == 0:
                self.send_to(c, LOBBY, body)

    def tick(self, now):
        for c in self.clients:
            in_lobby = self.state == IN_LOBBY or c.last_rx < self.lobby_left
            limit = LOBBY_TIMEOUT if in_lobby else TIMEOUT
            if now - c.last_rx >= limit:
                self.remove(c, "dropped out (nothing heard for %d seconds)" % limit,
                            GONE_TIMED_OUT, now)
                self.say_goodbye(c, TIMED_OUT, now)
            elif self.stalled(c, now):
                self.remove(c, "dropped out (too slow: no progress with the save for %d seconds)"
                            % STALL, GONE_BEHIND, now)
                self.say_goodbye(c, SAVE_STALLED, now)
        stuck = self.holding_up(now)
        if stuck:
            for c in self.clients:      # they could not go on, so they get a new chance
                c.progress_at = now
            self.remove(stuck, "dropped out (too slow: no new inputs for %d seconds)" % STALL,
                        GONE_BEHIND, now)
            self.say_goodbye(stuck, BEHIND, now)
        while self.joining:
            oldest = next(iter(self.joining.values()))
            if now - oldest.joined_at < LOBBY_TIMEOUT:
                break
            self.forget_joining(oldest)
        if self.goodbyes:
            self.repeat_goodbyes(now)
        if self.empty:
            return
        if now >= self.next_lobby:
            self.send_lobby(now, routine=True)
        for c in self.clients:
            if c.choice_waits:
                self.tell_choice(c, now)
            if now >= c.next_ping or (self.state == IN_GAME and c.forwarding.suspicious(now)
                                      and now >= c.next_ping - PING_EVERY + PING_AGAIN):
                self.ping(c, now)
            if c.probes:
                self.send_probes(c, now)
            self.send_inputs(c, c.forwarding.overdue(now))
            if c.forwarding.step is not None and now - c.slow_logged >= SLOW_LOG_EVERY:
                c.slow_logged = now
                self.say_game(now, "%s has a slow connection" % c.name)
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
        DROP_ACK: on_drop_ack, CHECKSUM: on_checksum, BYE: on_bye, COLOUR: on_colour,
        TREASURES: on_treasures,
    }


# ---- the real network -----------------------------------------------------

PACKET_INFO = 8 if sys.platform.startswith("linux") else 26     # IP_PKTINFO on Linux, macOS
S_PACKET_INFO = struct.Struct("@I4s4s")     # interface, our address, destination in the packet


def ask_for_packet_info(sock):
    """Have the socket report which of our addresses each packet was sent to.

    A computer with several addresses must answer from that one: players ignore answers from
    another address. Returns False if this system cannot do it.
    """
    try:
        sock.setsockopt(socket.IPPROTO_IP, PACKET_INFO, 1)
        return hasattr(sock, "recvmsg")
    except OSError:
        return False


def make_receiver(sock, packet_info=False):
    """A function that returns (data, address). With packet_info the address is
    (IP, port, our own IP as 4 bytes)."""
    if not packet_info:
        return lambda: sock.recvfrom(2048)

    def receive():
        data, extra, _, addr = sock.recvmsg(2048, 64)
        for level, kind, info in extra:
            if level == socket.IPPROTO_IP and kind == PACKET_INFO and len(info) == 12:
                _, ours, destination = S_PACKET_INFO.unpack(info)
                if ours == bytes(4):    # macOS leaves this one empty
                    ours = destination
                if ours[0] < 224:       # not a broadcast or multicast address
                    return data, addr + (ours,)
        return data, addr
    return receive


def make_sender(sock):
    def send(data, addr):
        try:
            if len(addr) == 3:
                try:
                    sock.sendmsg([data], [(socket.IPPROTO_IP, PACKET_INFO,
                                           S_PACKET_INFO.pack(0, addr[2], bytes(4)))], 0,
                                 addr[:2])
                    return
                except BlockingIOError:
                    return
                except OSError:
                    addr = addr[:2]     # we no longer have that address
            sock.sendto(data, addr)
        except OSError:
            pass    # like a lost packet: whatever matters is sent again
    return send


def serve(sock, relay, clock=time.monotonic, stopped=lambda: False, side=None,
          packet_info=False):
    """Relay packets until stopped() is true. Packets always go before anything else.

    side is an optional (file number, function), called when there is something to read. The
    function returns False when it wants no more.
    """
    sock.setblocking(False)
    receive = make_receiver(sock, packet_info)
    watched = [sock] + ([side[0]] if side else [])
    next_tick = 0.0
    while not stopped():
        wait = 0.5 if relay.idle else max(0.0, next_tick - clock())
        ready = select.select(watched, [], [], wait)[0]
        if sock in ready:
            for _ in range(64):         # a flood must not keep timers from running
                try:
                    data, addr = receive()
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
    for packet, addr, copies, _ in relay.goodbyes:      # a busy computer: no time to space them
        for _ in range(copies):
            relay.send(packet, addr)
    relay.goodbyes = []


def interrupt_once():
    """A signal handler that stops the program, once.

    An impatient second Ctrl-C can arrive at any moment, also right after the first. It must
    not cut the goodbye to the players short.
    """
    stopping = False

    def interrupt(signum, frame):
        nonlocal stopping
        if not stopping:
            stopping = True
            raise KeyboardInterrupt

    return interrupt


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
            s.connect(("192.0.2.1", 9))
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
MAX_LEASE = 86400               # a router may choose a longer time, but not an endless one
RETRY_AFTER = 60                # when a port that was open could not be renewed
AGAIN_AFTER = 300               # when it could not be opened; the router may only be restarting
OUR_LABEL = "katam-3ds"
MAX_REPLY = 100000              # bytes of one router reply over HTTP
HTTP_TIMEOUT = 3.0
SSDP_WAIT = 2.5
ASK_WAITS = (0.25, 0.5, 1.0)    # a request is repeated after these
UPNP_SERVICES = ("urn:schemas-upnp-org:service:WANIPConnection:2",
                 "urn:schemas-upnp-org:service:WANIPConnection:1",
                 "urn:schemas-upnp-org:service:WANPPPConnection:1")
NO_SUCH_MAPPING = 714
ONLY_PERMANENT = ("it only makes permanent openings, which would stay after the server has "
                  "stopped")


class NotSupported(Exception):
    """The router does not offer this way of opening a port."""


class Stopped(Exception):
    """The server is stopping."""


class Refused(Exception):
    """The router understood and said no. The text is ours, never the router's."""


class UpnpError(Exception):
    def __init__(self, code):
        super().__init__(code)
        self.code = code


def ask(sock, request, understand, strange=lambda: None):
    """Send a request a few times. understand(reply) returns None to ignore a reply, and then
    strange() is called."""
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
                strange()
        except socket.timeout:
            pass
        except OSError:                 # nothing listens there
            break
    raise NotSupported


class PortMethod:
    """One way to open the port. open() returns (public address, seconds it lasts). If it raises
    before anything was open, undo() makes sure that nothing is."""

    def __init__(self, gateway, local, port, pmp_port, ssdp, ended=lambda seconds: False):
        self.gateway, self.local, self.port = gateway, local, port
        self.pmp_port, self.ssdp, self.ended = pmp_port, ssdp, ended
        self.added = False              # the router may have a rule that we asked for

    def check_running(self):
        if self.ended(0):
            raise Stopped

    def undo(self):
        """False if the port may still be open."""
        if not self.added:
            return True
        try:
            return self.close()
        except Exception:
            return False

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

        def strange():                  # it may have opened the port all the same
            self.added = True
        with self.udp() as sock:
            return ask(sock, packet, understand, strange)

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
        self.added = True
        lifetime, = struct.unpack("!I", reply[4:8])
        if struct.unpack("!H", reply[42:44])[0] != self.port:
            raise Refused("the port is already used by something else")
        if not lifetime:
            raise NotSupported
        if lifetime > MAX_LEASE:
            raise Refused(ONLY_PERMANENT)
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

        def strange():                  # it may have opened the port all the same
            self.added = self.added or opcode == 1
        with self.udp() as sock:
            return ask(sock, bytes((0, opcode)) + body, understand, strange)

    def change(self, outside, lifetime):
        reply = self.request(1, struct.pack("!HHHI", 0, self.port, outside, lifetime), 16)
        return struct.unpack("!HI", reply[10:16])

    def open(self):
        ip = socket.inet_ntoa(self.request(0, b"", 12)[8:12])
        self.check_running()
        outside, lifetime = self.change(self.port, LEASE)
        self.added = True
        if outside != self.port:        # the router gives another port if ours is taken
            raise Refused("the port is already used by something else")
        if not lifetime:
            raise NotSupported
        if lifetime > MAX_LEASE:
            raise Refused(ONLY_PERMANENT)
        return ip, lifetime

    def close(self):
        self.change(0, 0)
        return True


class Upnp(PortMethod):
    """UPnP Internet Gateway Device. The device must be the router itself."""

    service = None                      # (port, path, service type)
    keep = False                        # the rule was made by hand: leave it alone
    lease = None                        # of the rule that current() saw; 0 is permanent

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
        lease = rule.get("NewLeaseDuration", "")
        self.lease = int(lease) if re.match(r"[0-9]{1,10}\Z", lease) else None
        if rule.get("NewPortMappingDescription") == OUR_LABEL:
            return "ours"
        return "same" if rule.get("NewInternalPort") == str(self.port) else "other"

    def open(self):
        if self.service is None:
            self.service = self.find_service()
        self.check_running()
        try:
            rule = self.current()
            if rule == "other":
                raise Refused("the port is already forwarded to another computer or program")
            # Some routers forget the label, so remember which rule is ours.
            self.keep = rule == "same" and not self.added
            if self.keep:
                lasts = min(self.lease or LEASE, LEASE)     # if it ends, ours replaces it
            else:
                self.check_running()
                self.add()
                lasts = LEASE
        except UpnpError as error:
            if error.code == 718:
                raise Refused("the port is already forwarded to another computer or program")
            if error.code == 725:
                raise Refused(ONLY_PERMANENT)
            raise Refused("it does not allow this computer to open ports (error %d)"
                          % error.code)
        try:
            ip = self.call("GetExternalIPAddress").get("NewExternalIPAddress", "")
            ip = ip if len(ip) <= 15 else None
        except Exception:               # the port is open; only the address is missing
            ip = None
        return ip, lasts

    def add(self):
        had = self.added
        self.added = True               # even without an answer, the router may have done it
        try:
            self.call("AddPortMapping", ("NewRemoteHost", ""),
                      ("NewExternalPort", self.port), ("NewProtocol", "UDP"),
                      ("NewInternalPort", self.port), ("NewInternalClient", self.local),
                      ("NewEnabled", 1), ("NewPortMappingDescription", OUR_LABEL),
                      ("NewLeaseDuration", LEASE))
        except UpnpError:
            self.added = had            # a clear no
            raise
        if self.current() not in ("ours", "same"):
            raise NotSupported          # it said yes and did nothing
        if self.lease == 0:
            raise Refused(ONLY_PERMANENT)

    def close(self):
        """Delete our rule. True if it is gone."""
        if self.keep:
            return True
        if self.service is None:        # a restarted router may have moved it
            self.service = self.find_service()
        try:
            rule = self.current()
        except UpnpError:               # it cannot look rules up, but it may still delete ours
            rule = "ours" if self.added else None
        if rule is None or rule == "other" or (rule == "same" and not self.added):
            return True
        try:
            self.call("DeletePortMapping", ("NewRemoteHost", ""),
                      ("NewExternalPort", self.port), ("NewProtocol", "UDP"))
        except UpnpError as error:
            return error.code == NO_SUCH_MAPPING
        try:
            return self.current() not in ("ours", "same")
        except Exception:
            return True                 # it did confirm the deletion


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
        return ["Your router didn't give its public address. Look it up on the router's status page."]
    shown = private(address, "(address)")
    if address.is_global and not address.is_multicast:
        return ["Friends outside your home enter this address: %s" % shown]
    if in_network(ip, "100.64.0.0/10"):
        why = "Your internet provider shares one public address between customers."
    else:
        why = "Another router sits between this one and the internet."
    return ["WARNING: friends outside your home CAN'T connect. " + why,
            "Ask your provider for a public IPv4 address, or let a friend host. (Your router has %s.)"
            % shown]


def default_gateway():
    """The router's address from this machine's own tables. Sends nothing.

    None if there is none, or if a VPN takes over all traffic with two half-internet routes.
    """
    try:
        if sys.platform.startswith("linux"):
            routes = []
            with open("/proc/net/route") as f:
                for line in f.readlines()[1:]:
                    field = line.split()
                    target, flags, mask = field[1], int(field[3], 16), field[7]
                    if target in ("00000000", "00000080") and mask == "00000080" and flags & 1:
                        return None     # 0.0.0.0/1 or 128.0.0.0/1
                    if target == mask == "00000000" and flags & 2:
                        routes.append((int(field[6]),
                                       socket.inet_ntoa(struct.pack("<I", int(field[2], 16)))))
            return min(routes)[1] if routes else None
        # An address in each half of the internet must take the default route too.
        ways = [mac_gateway(target) for target in ("default", "1.0.0.1", "129.0.0.1")]
        return ways[0] if ways.count(ways[0]) == 3 else None
    except (OSError, ValueError, IndexError, subprocess.SubprocessError):
        return None


def mac_gateway(target):
    text = subprocess.run(["/sbin/route", "-n", "get", target], timeout=3,
                          stdout=subprocess.PIPE, stderr=subprocess.DEVNULL).stdout
    found = re.search(rb"gateway: (\d+\.\d+\.\d+\.\d+)\s", text)
    return found.group(1).decode("ascii") if found else None


def way_out(bind):
    """((router, this computer), None), or (None, why the port cannot be opened)."""
    gateway = default_gateway()
    if gateway is None or not is_home_address(gateway):
        return None, ("no home router between this computer and the internet (is a VPN on?)")
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.connect((gateway, 9))  # picks our address; nothing is sent
            local = sock.getsockname()[0]
    except OSError:
        return None, "the network is not connected"
    if bind not in ("0.0.0.0", local):
        return None, ("the server listens on %s only, and the router is reached from %s"
                      % (private(bind, "one address"), private(local, "another")))
    return (gateway, local), None


MAY_STAY_OPEN = "The port may stay open for up to an hour. Check your router's settings page."


class PortOpener:
    """Opens the port, keeps it open and closes it. say(line) gets plain text.

    ended(seconds) waits up to that long and returns True when the server is stopping. place is
    (gateway, local), or None if only locate() knows it. locate(), if given, returns the current
    place and None, or None and the problem, like way_out().
    """

    def __init__(self, place, port, say, pmp_port=5351, ssdp=None,
                 ended=lambda seconds: False, locate=None):
        self.place = place
        self.port, self.say = port, say
        self.pmp_port, self.ssdp = pmp_port, ssdp
        self.ended, self.locate = ended, locate
        self.method = None
        self.outside = None
        self.troubles = set()           # what was said since the port was last known to be open

    def complain(self, text):
        """Say what is wrong, but not again at every attempt."""
        if text not in self.troubles:
            self.troubles.add(text)
            self.say(text)

    def not_open(self, why):
        self.complain(why)
        self.complain("For friends outside your home, forward UDP port %d by hand." % self.port)

    def try_later(self, why):
        self.not_open(why)
        self.complain("Trying again every %d minutes." % (AGAIN_AFTER // 60))
        return AGAIN_AFTER

    def open(self):
        """Try every way. Returns seconds until renew(), or None if there is no hope."""
        refused, clean = None, True
        gateway, local = self.place
        for way in (Pcp, NatPmp, Upnp):
            if self.ended(0):
                break
            method = way(gateway, local, self.port, self.pmp_port,
                         self.ssdp or (("239.255.255.250", 1900), (gateway, 1900)), self.ended)
            try:
                outside, lifetime = method.open()
            except Exception as error:  # not offered, or the reply made no sense
                clean = method.undo() and clean
                if isinstance(error, Refused):
                    refused = error
            else:
                self.method, self.outside = method, outside
                self.troubles.clear()
                self.say("Your router has %s UDP port %d." % (
                    "a rule for" if getattr(method, "keep", False) else "opened", self.port))
                for line in describe_outside(outside):
                    self.say(line)
                return self.pause(lifetime)
        if not clean:
            self.complain(MAY_STAY_OPEN)
        if self.ended(0):
            return None
        if refused is None:
            return self.try_later("Your router can't open ports by itself, or this is switched "
                                  "off.")
        why = "Your router didn't open the port: %s." % refused
        if str(refused) != ONLY_PERMANENT:
            return self.try_later(why)
        self.not_open(why)              # each attempt could leave the port open for good
        return None

    @staticmethod
    def pause(lifetime):
        return max(30, min(lifetime, LEASE) / 2)

    def renew(self):
        """Keep the port open, or open it if it is not. Returns the same as open()."""
        place, problem = self.locate() if self.locate else (self.place, None)
        if problem and self.method is None:
            return self.try_later("Can't open the port: %s." % problem)
        if problem:
            self.complain("No connection to the router. Trying again every %d seconds."
                          % RETRY_AFTER)
            return RETRY_AFTER
        if place != self.place:
            self.move(place)
        if self.method is None:
            return self.open()
        try:
            outside, lifetime = self.method.open()
        except Stopped:
            return RETRY_AFTER
        except Exception as error:
            if isinstance(self.method, Upnp):
                self.method.service = None      # a restarted router may have moved it
            why = " (%s)" % error if isinstance(error, Refused) else ""
            self.complain("The router didn't keep the port open%s. Trying again every %d "
                          "seconds." % (why, RETRY_AFTER))
            return RETRY_AFTER
        if self.troubles:
            self.troubles.clear()
            self.say("The port is open again.")
        if outside != self.outside:
            self.outside = outside
            for line in describe_outside(outside):
                self.say(line)
        return self.pause(lifetime)

    def move(self, place):
        """This computer has another address now, and an open port still leads to the old one."""
        if self.place is not None:
            self.say("At home, enter this new address on the 3DS: %s"
                     % private(place[1], "(address)"))
        self.close()
        self.method = None
        self.place = place

    def close(self):
        if self.method is None or getattr(self.method, "keep", False):
            return                      # nothing of ours to close
        self.say("The router closed the port again." if self.method.undo() else MAY_STAY_OPEN)


def port_helper(port, bind, test_router):
    """The second process. It ends, and closes the port, when its input is closed."""
    # systemd signals every process of the service. The port must be closed first, though.
    for name in ("SIGTERM", "SIGHUP"):
        if hasattr(signal, name):
            signal.signal(getattr(signal, name), signal.SIG_IGN)
    write = Writer.to_descriptor(1)

    def say(text):
        try:
            write(text)
        except OSError:
            pass                        # the server is gone; the port must still be closed

    def ended(seconds):
        return bool(select.select([sys.stdin], [], [], seconds)[0])

    if test_router:                     # simulated router; can only be this machine
        pmp_port, ssdp_port = map(int, test_router.split(":"))
        opener = PortOpener(("127.0.0.1", "127.0.0.1"), port, say, pmp_port,
                            [("127.0.0.1", ssdp_port)], ended)
    else:
        opener = PortOpener(None, port, say, ended=ended, locate=lambda: way_out(bind))
    pause = opener.renew()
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

    def stop(self, patience=12):
        """End the helper and return its last lines. Closing takes a slow router a while."""
        killed = False
        try:
            rest, _ = self.process.communicate(timeout=patience)
        except subprocess.TimeoutExpired:
            self.process.kill()
            rest, _ = self.process.communicate()
            killed = True
        lines = (self.partial + rest).decode("utf-8", "replace").splitlines()
        # A negative code: something else killed it, so nothing was closed.
        return lines + ([MAY_STAY_OPEN] if killed or self.process.returncode < 0 else [])


# ---- the program ----------------------------------------------------------

class Writer:
    """Writes lines in a thread of its own, so that a paused terminal or a slow disk never delays
    the game. When too much is waiting, new lines are dropped and counted."""

    def __init__(self, write, limit=1000):
        self.write = write
        self.lost = 0
        self.queue = queue.Queue(limit)
        self.thread = threading.Thread(target=self.work, daemon=True)
        self.thread.start()

    def __call__(self, text=""):
        try:
            self.queue.put_nowait((text, time.time()))
        except queue.Full:
            self.lost += 1

    def work(self):
        while True:
            item = self.queue.get()
            if item is None:
                return
            try:
                self.write(*item)
                if self.lost:
                    lost, self.lost = self.lost, 0
                    self.write("(%d messages not shown)" % lost, time.time())
            except Exception:
                pass                    # the terminal is gone; the game goes on

    def close(self, patience=2.0):
        """Wait until everything is written, but not forever."""
        try:
            self.queue.put(None, timeout=patience)
        except queue.Full:
            return
        self.thread.join(patience)

    @staticmethod
    def to_descriptor(number):
        """Unlike print(), this leaves no lock behind if the program ends during a write."""
        def write(text="", when=None):
            data = (text + "\n").encode("utf-8", "replace")
            while data:
                data = data[os.write(number, data):]
        return write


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

    def write(self, text, now=None):
        now = time.time() if now is None else now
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
    if args.open_port and sys.platform == "win32":      # select() takes only sockets there
        parser.error("--open-port works on a Mac and on Linux only. Forward the port by hand.")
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


def banner(show, bind, port, open_port=False):
    show("Amazing Mirror co-op server")
    show("Listening on UDP port %d" % port)
    show()
    addresses = lan_addresses() if bind == "0.0.0.0" else [bind]
    if addresses:
        show("At home, enter this address on the 3DS:")
        for i, address in enumerate(addresses):
            show("    %s%s" % (address, "" if i == 0 else "   (if the first one doesn't work)"))
    else:
        show("No network. Is this computer connected?")
    show()
    if open_port:
        show("Asking your router to open UDP port %d..." % port)
    else:
        show("Everyone else enters your public IP address. Your router has to forward")
        show("UDP port %d to this computer." % port)
    show()
    show("Press Ctrl-C to stop.")
    show()


def main(argv=None):
    args = parse_args(argv)
    if args.port_helper:
        return port_helper(args.port, args.bind, args.test_router)

    stop_signals = [signal.SIGINT, signal.SIGTERM]
    # Sent when the terminal is closed. nohup sets it to be ignored, and then it stays so.
    if hasattr(signal, "SIGHUP") and signal.getsignal(signal.SIGHUP) != signal.SIG_IGN:
        stop_signals.append(signal.SIGHUP)
    interrupt = interrupt_once()
    show = Writer(Writer.to_descriptor(1))
    note = None
    try:
        for number in stop_signals:
            signal.signal(number, interrupt)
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
                reason = "Can't open UDP port %d: %s" % (args.port, error.strerror)
            print("Can't start: " + reason, file=sys.stderr)
            return 1
        with sock:
            if args.log:
                try:
                    note = Writer(file_writer(LogFile(args.log), show))
                except OSError as error:
                    print("Can't start: the log file %s can't be used: %s"
                          % (args.log, error.strerror or error), file=sys.stderr)
                    return 1

            def log(text):
                show(time.strftime("%H:%M:%S  ") + for_console(text))
                if note:
                    note(for_file(text))

            port = sock.getsockname()[1]
            banner(show, args.bind, port, args.open_port)
            if note:
                note("Server started on UDP port %d" % port)
            relay = Relay(make_sender(sock), log=log)
            helper = side = None
            no_helper = "Couldn't ask the router to open the port."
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
                serve(sock, relay, side=side,
                      packet_info=args.bind == "0.0.0.0" and ask_for_packet_info(sock))
            except KeyboardInterrupt:
                close(relay)
                show()
                if helper:
                    for line in helper.stop():
                        log(line)
                show("Server stopped.")
                if note:
                    note("Server stopped")
    except KeyboardInterrupt:           # stopped before it was running
        show("\nServer stopped.")
    finally:
        if note:
            note.close()
        show.close()
    return 0


def file_writer(log_file, show):
    """Writes to the log file until that fails once."""
    working = True

    def write(text, when):
        nonlocal working
        if not working:
            return
        try:
            log_file.write(text, when)
        except OSError as error:
            working = False
            show("The log file stopped working: %s" % (error.strerror or error))
    return write


if __name__ == "__main__":
    sys.exit(main())
