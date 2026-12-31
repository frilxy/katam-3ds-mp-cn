#!/usr/bin/env python3
"""Reads diagnostics files (.kdg) from the console.

    diag.py report FILE              what went wrong, most likely cause first
    diag.py replay FILE              run the session again and check every state hash
    diag.py symbolize FILE           crash and stack addresses as function, file and line
    diag.py compare FILE FILE        two consoles from the same game
    diag.py extract FILE DIR         save, state, screens, log lines
    diag.py keep-symbols ELF HASH    store an ELF for later (build/symbols, newest 5)

FILE may also be a folder; the newest file in it is used. Python standard library only. The file
format is described in port/diag/FORMAT.md. Files are treated as untrusted: every size is checked.
"""
import argparse
import base64
import collections
import contextlib
import gzip
import json
import os
import pathlib
import re
import struct
import subprocess
import sys
import tempfile
import zlib

import app_version

ROOT = pathlib.Path(__file__).resolve().parent.parent
SYMBOLS = ROOT / "build" / "symbols"
TMP = ROOT / "tmp" / "diag"
RUNNER = ROOT / "port" / "diag" / "replay" / "runner.js"
ADAPTER = ROOT / "port" / "diag" / "replay" / "game.js"
TOOLCHAIN = pathlib.Path(os.environ.get("DEVKITARM", "/opt/devkitpro/devkitARM")) / "bin"

FRAME_US = 16743
VERSION = 1
FILE_MAGIC = b"KATAMDIA"
SYNC = b"KDGc"
MAX_PAYLOAD = 65536
MAX_BLOB = 64 << 20
MAX_BLOBS = 256 << 20       # of one file, unpacked: a few bytes can stand for 64 KB
MAX_INPUTS = 1 << 22        # of one file: 19 hours. A few bytes can stand for a million
CH_HEADER, CH_RECORDS, CH_BLOB, CH_CRASH, CH_REPORT, CH_END = range(1, 7)
R_FRAME, R_INPUT, R_REMOTE, R_HASH, R_EVENT, R_STEP, R_REPORT, R_DROPS, R_SYS = range(1, 10)
BLOB_SAVE, BLOB_STATE, BLOB_TOP, BLOB_BOTTOM = range(1, 5)

TIMERS = "frame sim replay snapshot restore draw mix present net idle".split()
COUNTERS = ("rollback_depth replayed stall pacing_us audio_fill audio_underrun pkt_in pkt_out "
            "pkt_late pkt_lost rtt_ms objects "
            "waits_for unconfirmed delay_ms send_every left_out net_errors").split()  # this line: from version 0.12.0 on
EVENTS = ("APP_STATE LOBBY ROOM DEATH BOSS SAVE STUB BAD_DMA ASSERT HOME SLEEP WIFI DESYNC "
          "CPU_SWITCH REPORT NOTE").split()
STEPS = "stall hold rollback cpu".split()
PICTURE_NOTE = "picture changed: before this frame, 1 = wide"  # as in ctr/source/console/main.c
REGS = ["r%d" % i for i in range(13)] + ["sp", "lr", "pc", "cpsr"]

Frame = collections.namedtuple("Frame", "time_us frame period t c")         # t, c: dicts
Input = collections.namedtuple("Input", "frame keys cpu")
Remote = collections.namedtuple("Remote", "local slot frame keys")
Step = collections.namedtuple("Step", "kind local frame value")
Hash = collections.namedtuple("Hash", "time_us frame total regions")
Event = collections.namedtuple("Event", "time_us kind a b text more")
Drops = collections.namedtuple("Drops", "time_us thread minor essential")
Sys = collections.namedtuple("Sys", "time_us wifi battery free_kb")
Crash = collections.namedtuple("Crash", "kind thread type fsr far frame active stack_addr regs stack second")
Blob = collections.namedtuple("Blob", "kind w h frame report unsafe data")


class Bad(Exception):
    """The data is damaged or not what it claims to be."""


class Bytes:
    """Bounds-checked reader."""

    def __init__(self, data):
        self.d, self.p = data, 0

    def left(self):
        return len(self.d) - self.p

    def raw(self, n):
        if n < 0 or n > self.left():
            raise Bad("record runs past its chunk")
        self.p += n
        return self.d[self.p - n:self.p]

    def u8(self):
        return self.raw(1)[0]

    def u32(self):
        return int.from_bytes(self.raw(4), "little")

    def u(self):
        v = shift = 0
        while True:
            b = self.u8()
            v |= (b & 127) << shift
            if b < 128:
                return v
            shift += 7
            if shift > 63:
                raise Bad("number too long")

    def s(self):
        v = self.u()
        return v >> 1 ^ -(v & 1)


def clean(text, limit=200):
    """Printable ASCII only, so a file cannot send control codes to the terminal."""
    return "".join(c if " " <= c <= "~" else "?" for c in text[:limit])


def number(text):
    """From a key=value line; 0 if it is not a number."""
    return int(text) if re.fullmatch("[0-9]{1,20}", text or "") else 0


def key_values(data):
    out = {}
    for line in data[:MAX_PAYLOAD].decode("ascii", "replace").split("\n"):
        k, eq, v = line.partition("=")
        if eq and k:
            out.setdefault(clean(k, 40), clean(v))
    return out


def unrle16(data, raw_len):
    b, out = Bytes(data), bytearray()
    while len(out) < raw_len:
        c = b.u()
        n = (c >> 1) * 2
        if not n or n > raw_len - len(out):
            raise Bad("bad run length")
        out += b.raw(2) * (n // 2) if c & 1 else b.raw(n)
    return bytes(out)


def split_chunks(data, problems):
    """Yields (offset, type, thread, flags, seq, payload) for every intact chunk; looks for the next
    marker after damage, so a file cut or damaged anywhere loses only the chunks touched."""
    p = 0
    if len(data) < 16:
        problems.append("the file ends inside its header")
        return
    if data[:8] != FILE_MAGIC:
        problems.append("the start of the file is damaged")
    else:
        v, size = struct.unpack_from("<HH", data, 8)
        if v > VERSION:
            raise Bad("written by a newer build (format %d): update tools/diag.py" % v)
        p = max(16, size)
    while p < len(data):
        if data[p:p + 4] == SYNC and p + 20 <= len(data):
            typ, thread, flags, seq, n, crc = struct.unpack_from("<BBHIII", data, p + 4)
            if n <= MAX_PAYLOAD and p + 20 + n <= len(data) \
                    and zlib.crc32(data[p + 20:p + 20 + n], zlib.crc32(data[p:p + 16])) == crc:
                yield p, typ, thread, flags, seq, data[p + 20:p + 20 + n]
                p += 20 + n
                continue
        q = data.find(SYNC, p + 1)
        problems.append("damaged data at byte %d" % p if q >= 0 else "the file ends in the middle of a chunk")
        if q < 0:
            return
        p = q


class Log:
    """Everything in one file."""

    def __init__(self, data=b""):
        self.problems, self.header, self.end = [], {}, None
        self.frames, self.inputs, self.remotes, self.steps = [], [], [], []
        self.trace = []     # remotes and steps together, in the order in which they happened
        self.hashes, self.events, self.reports, self.drops, self.sys = [], [], [], [], []
        self.crashes, self.blobs, self._parts, self._unpacked = [], [], {}, 0
        for _, typ, thread, _, _, body in split_chunks(data, self.problems):
            try:
                self.chunk(typ, thread, body)
            except (Bad, struct.error) as e:
                self.problems.append("unreadable chunk: %s" % e)
        self.frames.sort(key=lambda f: f.time_us)
        self.events.sort(key=lambda e: e.time_us)
        self.hashes.sort(key=lambda h: h.frame)

    def chunk(self, typ, thread, body):
        if typ == CH_HEADER:
            self.header.update(key_values(body))
        elif typ == CH_RECORDS:
            self.records(body)
        elif typ == CH_BLOB:
            self.blob(body)
        elif typ == CH_CRASH:
            self.crash(body)
        elif typ == CH_REPORT:
            self.reports.append(key_values(body))
        elif typ == CH_END:
            self.end = key_values(body)

    def records(self, body):
        b = Bytes(body)
        t = b.u()
        frame = inp = local = slocal = runs = 0
        keys, cpu, rframe, rkeys, strings = (0, 0, 0, 0), 0, [0] * 4, [0] * 4, []
        while b.left():
            tag = b.u8()
            typ, hi = tag & 15, tag >> 4
            if typ == R_FRAME:
                t += b.s()
                frame = frame + 1 + b.s() & 0xFFFFFFFF
                period, m = b.u(), b.u()
                times = {TIMERS[i]: b.u() for i in range(len(TIMERS)) if m >> i & 1}
                m = b.u()
                values = [(i, b.s()) for i in range(m.bit_length()) if m >> i & 1]
                counts = {COUNTERS[i]: v for i, v in values if i < len(COUNTERS)}
                self.frames.append(Frame(t, frame, period, times, counts))
            elif typ == R_INPUT and hi & 1:
                n = b.u()
                runs += n
                if runs > 1 << 20 or len(self.inputs) + n > MAX_INPUTS:
                    raise Bad("too many repeated inputs")
                self.inputs += [Input(inp + 1 + i & 0xFFFFFFFF, keys, cpu) for i in range(n)]
                inp += n
            elif typ == R_INPUT:
                inp = inp + 1 + b.s() & 0xFFFFFFFF
                m = b.u8()
                keys = tuple(b.u() & 0xFFFF if m >> i & 1 else keys[i] for i in range(4))
                if m & 16:
                    cpu = b.u8()
                self.inputs.append(Input(inp, keys, cpu))
            elif typ == R_REMOTE:
                s = hi & 3
                local = local + b.s() & 0xFFFFFFFF
                rframe[s] = rframe[s] + 1 + (0 if hi & 8 else b.s()) & 0xFFFFFFFF
                if not hi & 4:
                    rkeys[s] = b.u() & 0xFFFF
                self.remotes.append(Remote(local, s, rframe[s], rkeys[s]))
                self.trace.append(self.remotes[-1])
            elif typ == R_HASH:
                t += b.s()
                f = b.u()
                total = int.from_bytes(b.raw(8), "little")
                self.hashes.append(Hash(t, f, total, [b.u32() for _ in range(b.u8())]))
            elif typ == R_EVENT:
                t += b.s()
                kind, a, c, sid, text = b.u8(), b.s(), b.s(), b.u(), None
                if sid == len(strings) + 1:
                    strings.append(clean(b.raw(b.u()).decode("ascii", "replace")))
                if sid:
                    if sid > len(strings):
                        raise Bad("unknown text")
                    text = strings[sid - 1]
                name = EVENTS[kind] if kind < len(EVENTS) else "EVENT%d" % kind
                self.events.append(Event(t, name, a, c, text, hi & 1))
            elif typ == R_STEP:
                slocal = slocal + b.s() & 0xFFFFFFFF
                f, v = b.u(), b.s()
                if hi < len(STEPS):
                    self.steps.append(Step(STEPS[hi], slocal, f, v))
                    self.trace.append(self.steps[-1])
            elif typ == R_DROPS:
                t += b.s()
                self.drops.append(Drops(t, b.u8(), b.u(), b.u()))
            elif typ == R_SYS:
                t += b.s()
                self.sys.append(Sys(t, b.s(), b.s(), b.u()))
            else:
                raise Bad("unknown record %d" % typ)

    def blob(self, body):
        kind, codec, unsafe, _, w, h, frame, rid, total, at, raw, _ = struct.unpack_from("<BBBBHHIIIIII", body)
        if total > MAX_BLOB or raw > MAX_PAYLOAD or at + raw > total:
            raise Bad("bad block size")
        self._unpacked += raw
        if self._unpacked > MAX_BLOBS:
            raise Bad("too much data in blocks")
        key = (kind, rid)
        part = self._parts.setdefault(key, bytearray())
        if at != len(part):
            raise Bad("part of a block is missing")
        part += unrle16(body[32:], raw) if codec == 1 else body[32:32 + raw]
        if len(part) == total:
            self.blobs.append(Blob(kind, w, h, frame, rid, bool(unsafe), bytes(part)))

    def crash(self, body):
        f = struct.unpack_from("<12I", body)
        n, stack = f[10], f[11]
        if n > 33 or stack > 8192:
            raise Bad("bad crash record")
        addr, *regs = struct.unpack_from("<%dQ" % (n + 1), body, 48)
        at = 56 + 8 * n
        if f[0] == 3:           # belongs to the hang before it; without that one it still proves a hang
            if not self.crashes or self.crashes[-1].kind != 2:
                self.crashes.append(Crash(2, f[1], 0, 0, 0, f[8], f[9], 0, [], b"", b""))
            self.crashes[-1] = self.crashes[-1]._replace(second=body[at:at + stack])
            return
        if f[0] not in (1, 2):
            raise Bad("crash record of unknown kind %d; a newer diag.py may know it" % f[0])
        self.crashes.append(Crash(f[0], f[1], f[2], f[3], f[4], f[8], f[9], addr, regs, body[at:at + stack], b""))

    # -- derived

    def number(self, key, default=0):
        try:
            return int(str(self.header.get(key, default)), 0)
        except ValueError:
            return default

    def region_name(self, i):
        return self.header.get("region.%d" % i, "region %d" % i)

    def copied(self, report):
        """What a report copied, by kind. A copy is made a few frames after the report's own frame."""
        return {b.kind: b for b in self.blobs if str(b.report) == report.get("id") and b.kind != BLOB_SAVE}

    def find_blob(self, kind):
        return next((b for b in reversed(self.blobs) if b.kind == kind), None)

    def final_inputs(self):
        """frame -> (keys, cpu_mask) as every console finally played it: what was used at first,
        corrected by the inputs that arrived later."""
        got = {}
        for r in self.remotes:
            got.setdefault((r.frame, r.slot), r.keys)
        cpu_from = {}
        for s in self.steps:
            if s.kind == "cpu":
                cpu_from[s.value & 3] = s.frame
        out = {}
        for i in self.inputs:
            keys, cpu = list(i.keys), i.cpu
            for s in range(4):
                if (i.frame, s) in got:
                    keys[s] = got[i.frame, s]
                if i.frame >= cpu_from.get(s, 1 << 32):
                    cpu |= 1 << s
                if cpu >> s & 1:
                    keys[s] = 0
            out[i.frame] = (tuple(keys), cpu)
        return out


def load(path):
    path = pathlib.Path(path)
    if path.is_dir():
        found = sorted(path.glob("**/*.kdg"), key=lambda p: p.stat().st_mtime)
        if not found:
            raise Bad("no .kdg file in this folder")
        path = found[-1]
    if path.stat().st_size > 128 << 20:
        raise Bad("file too large")
    log = Log(path.read_bytes())
    log.path = path
    return log


# ---------------------------------------------------------------- text for people

def at_time(us):
    return "%d:%05.2f" % (us // 60000000, us % 60000000 / 1e6)


def ms(us):
    return "%.1f ms" % (us / 1000)


def median(v):
    v = sorted(v)
    return v[len(v) // 2] if v else 0


def percent(v, p):
    v = sorted(v)
    return v[min(len(v) - 1, int(len(v) * p / 100))] if v else 0


def event_line(e):
    a, b = e.a, e.b
    if e.more:
        text = "%d more of: %s %s" % (a, e.kind, e.text or "")
    elif e.kind == "ROOM":
        text = "player %d enters room %d" % (a + 1, b)
    elif e.kind == "DEATH":
        text = "player %d dies" % (a + 1)
    elif e.kind == "CPU_SWITCH":
        text = "player %d is CPU-controlled from frame %d" % (a + 1, b)
    elif e.kind == "DESYNC":
        text = "DESYNC reported at frame %d" % a
    elif e.kind in ("HOME", "SLEEP"):
        text = "%s %s" % ("HOME menu" if e.kind == "HOME" else "sleep", "entered" if a else "left")
    elif e.kind == "WIFI":      # its text only repeats this
        return "Wi-Fi %s, %s" % ("%d of 3 bars" % b if b else "lost", "before %d" % a if a >= 0 else "at the start")
    elif e.kind in ("STUB", "BAD_DMA", "ASSERT"):
        text = {"STUB": "unfinished function reached", "BAD_DMA": "refused memory transfer",
                "ASSERT": "check failed"}[e.kind] + " (0x%x, %d)" % (a & 0xFFFFFFFF, b)
    else:
        text = "%s %d %d" % (e.kind, a, b)
    return text + (": " + e.text if e.text and not e.more else "")


Finding = collections.namedtuple("Finding", "weight title lines")
WORK = ["sim", "replay", "snapshot", "restore", "draw", "mix", "present", "net"]
PARTS = {"sim": "game logic", "replay": "replaying after a rollback", "snapshot": "taking snapshots",
         "restore": "restoring a snapshot", "draw": "drawing", "mix": "sound mixing",
         "present": "sending the picture to the screen", "net": "network", "other": "untimed code"}


def work_of(f):
    return max(0, f.t.get("frame", 0) - f.t.get("idle", 0))


def parts_of(f):
    p = {k: f.t.get(k, 0) for k in WORK}
    p["other"] = max(0, work_of(f) - sum(p.values()))
    return p


def analyse(log, symbols=None):
    out = []
    add = lambda w, title, *lines: out.append(Finding(w, title, [x for x in lines if x]))
    limit = log.number("slow_frame_us", 16700)

    for c in log.crashes:
        where = symbolize_crash(log, c, symbols)
        names = ", ".join(TIMERS[i] for i in range(len(TIMERS)) if c.active >> i & 1) or "none"
        if c.kind == 2:
            add(95, "The game stopped responding at frame %d (no frame for 3 s)" % c.frame,
                "running part when it hung: %s" % names, *where[:24])
        else:
            add(100, "Crash at frame %d: %s" % (c.frame, crash_kind(c)), "running part: %s" % names, *where[:14])

    bad = [e for e in log.events if e.kind == "DESYNC"]
    if bad:
        add(90, "The consoles stopped agreeing: desync at frame %d" % bad[0].a,
            "the last state they can have shared is the check before that, 60 frames earlier",
            "to find the region and the exact frame: diag.py compare with the other console's file, "
            "then diag.py replay on both")
    for e in [e for e in log.events if e.kind == "ASSERT"][:3]:
        add(88, "A check in the game failed at %s" % at_time(e.time_us), event_line(e))

    warm = log.frames[0].time_us + 2000000 if log.frames else 0
    frames = [f for f in log.frames if f.time_us >= warm] or log.frames
    slow = [f for f in frames if work_of(f) > limit]
    if slow:
        total = collections.Counter()
        usual = {k: median([parts_of(f)[k] for f in frames[::max(1, len(frames) // 2000)]]) for k in WORK + ["other"]}
        for f in slow:
            for k, v in parts_of(f).items():
                total[k] += max(0, v - usual[k])
        top, extra = total.most_common(1)[0]
        if not extra:
            top = max(usual, key=usual.get)
        worst = max(slow, key=work_of)
        replayed = [f.c.get("replayed", 0) for f in slow]
        share = 100 * len(slow) / len(frames)
        rooms = collections.Counter(room_at(log, f.time_us) for f in slow).most_common(1)[0]
        lines = ["biggest cause: %s (usually %s, %s in the slow frames)" % (
                     PARTS[top], ms(usual[top]), ms(sum(parts_of(f)[top] for f in slow) / len(slow))),
                 "worst: frame %d at %s took %s: %s" % (worst.frame, at_time(worst.time_us), ms(work_of(worst)),
                     ", ".join("%s %s" % (k, ms(v)) for k, v in
                               sorted(parts_of(worst).items(), key=lambda x: -x[1])[:4] if v))]
        if sum(replayed):
            lines.append("%d of them replayed frames after a rollback, %.1f on average" % (
                sum(1 for r in replayed if r), sum(replayed) / max(1, sum(1 for r in replayed if r))))
        if rooms[0] is not None and rooms[1] * 2 > len(slow):
            lines.append("mostly in room %d" % rooms[0])
        add(40 + min(40, share * 4) + (10 if longest_run(slow) >= 10 else 0),
            "Slow frames: %d of %d (%.1f%%) needed more than %s" % (len(slow), len(frames), share, ms(limit)), *lines)

    missed = [f for f in frames if f.period > 25000 and work_of(f) <= limit]
    if len(missed) > max(5, len(frames) // 200):
        add(35, "The picture skipped although the game was fast enough: %d times" % len(missed),
            "longest gap %s at %s" % (ms(max(f.period for f in missed)),
                                      at_time(max(missed, key=lambda f: f.period).time_us)),
            "look at the wait for the display and at pacing")

    if any(f.c.get("rollback_depth") for f in frames):
        depth = [f.c.get("rollback_depth", 0) for f in frames]
        deep = [f for f in frames if f.c.get("rollback_depth", 0) >= 8]
        rolled = sum(1 for d in depth if d)
        if len(deep) > len(frames) // 200 or rolled * 3 > len(frames):
            add(45 + min(30, 300 * len(deep) / len(frames)),
                "Rollback storm: %.0f%% of the frames rolled back, %d of them 8 frames or more" % (
                    100 * rolled / len(frames), len(deep)),
                "deepest %d frames" % max(depth), network_line(frames))
    stalls = sum(f.c.get("stall", 0) for f in frames)
    if stalls > max(3, len(frames) // 500):
        add(55, "The game waited for the other player %d times, %s in all" % (stalls, seconds(waited_us(frames))),
            "inputs of others came later than the rollback limit allows", *waiting_lines(frames), network_line(frames))
    lost = sum(f.c.get("pkt_lost", 0) for f in frames)
    got = sum(f.c.get("pkt_in", 0) for f in frames)
    if got and lost * 20 > got:
        add(42, "Poor connection: %d of %d packets lost" % (lost, lost + got), network_line(frames), wifi_line(log))

    under = [f for f in frames if f.c.get("audio_underrun")]
    if under:
        n = sum(f.c["audio_underrun"] for f in under)
        slow_times = [f.time_us for f in slow]
        near = sum(1 for f in under if any(abs(f.time_us - s) < 200000 for s in slow_times))
        # While the game waits it makes no sound; the buffer runs dry at the end of the wait or a little later.
        waits = [f.time_us for f in frames if f.c.get("stall")]
        waited = sum(1 for f in under if any(0 <= f.time_us - s < 250000 for s in waits))
        by_wait = waited * 2 > len(under) and waited >= near
        add(min(54, 38 + n) if by_wait else 38 + min(20, n),
            "Sound broke up %d times, first at %s" % (n, at_time(under[0].time_us)),
            "%d of %d right after the game had waited for the other player: that is the cause" % (waited, len(under)) if by_wait
            else "together with slow frames, so fix those first" if near * 2 > len(under)
            else "not together with slow frames or waiting: the sound buffer or its thread is the likely cause")

    kinds = collections.OrderedDict()
    for e in log.events:
        if e.kind in ("STUB", "BAD_DMA"):
            k = kinds.setdefault((e.kind, e.text), [0, e])
            k[0] += e.a if e.more else 1
    for (kind, text), (n, e) in list(kinds.items())[:8]:
        add(60 if kind == "BAD_DMA" else 50, "%s: %s (%d times, first at %s)" % (
            "Unfinished function reached" if kind == "STUB" else "Refused memory transfer",
            text or "0x%x" % (e.a & 0xFFFFFFFF), n, at_time(e.time_us)),
            "anything missing or odd at that moment may come from this")

    gone = wifi_gaps(log)
    if gone:
        add(58, "Wi-Fi was lost %d times, first at %s" % (len(gone), at_time(gone[0][0])),
            "longest: %s" % seconds(max(t for _, t in gone)), wifi_line(log))
    for e in log.events:
        if e.kind == "NOTE" and e.text and "hang" in e.text:
            add(30, "It recovered from the hang after %s" % ms(e.a * 1000))
    if not log.end and not log.crashes and log.header:
        add(70, "The log stops without a proper end",
            "power off, a pulled card, or a crash outside the crash handler. Last frame: %s" % (
                log.frames[-1].frame if log.frames else "none"))
    clock = log.number("cpu_mhz")
    if clock and clock < 700:
        add(65, "The processor ran at %d MHz, not at 804" % clock, "the New 3DS speed-up was off")
    minor, essential = sum(d.minor for d in log.drops), sum(d.essential for d in log.drops)
    if essential:
        add(25, "%d input or hash records were lost: replay stops at the gap" % essential)
    if minor:
        add(10, "%d log records were lost (buffer full)" % minor)
    if log.end and number(log.end.get("disk_errors")):
        add(28, "The SD card reported %s write errors" % log.end["disk_errors"])
    if log.end and log.end.get("truncated", "0") != "0":
        add(12, "The session was longer than the size limit; its tail is missing")
    for p in list(collections.OrderedDict.fromkeys(log.problems))[:3]:
        add(8, "File damage: %s" % p)
    return sorted(out, key=lambda f: -f.weight)


def longest_run(slow):
    best = run = 0
    last = None
    for f in slow:
        run = run + 1 if last is not None and f.frame == last + 1 else 1
        best, last = max(best, run), f.frame
    return best


def room_at(log, us):
    local, room = log.number("local_slot"), None
    for e in log.events:
        if e.time_us > us:
            break
        if e.kind == "ROOM" and e.a == local:
            room = e.b
    return room


def network_line(frames):
    rtt = [f.c["rtt_ms"] for f in frames if "rtt_ms" in f.c]
    late = sum(f.c.get("pkt_late", 0) for f in frames)
    return "round trip %d ms usual, %d ms worst 1%%; %d late packets" % (median(rtt), percent(rtt, 99), late) if rtt else ""


SILENCE_US = 2500000    # the server answers a question each second, so by then something should have come


def seconds(us):
    return "%.1f s" % (us / 1e6)


def waited_us(frames):
    return sum(f.period for f in frames if f.c.get("stall"))


def longest_wait(frames):
    """(time, start) of the longest wait; single frames in between, as when it goes on at a crawl, do not end it."""
    best, begun, last = (0, 0), None, 0
    for f in frames:
        if not f.c.get("stall"):
            continue
        if begun is None or f.time_us - last > 250000:
            begun = f.time_us - f.period
        last = f.time_us
        best = max(best, (last - begun, begun))
    return best


def longest_silence(frames):
    """(time, start) of the longest time without any packet, once the first one was there."""
    best, last = (0, 0), None
    for f in frames:
        if f.c.get("pkt_in"):
            last = f.time_us
        elif last is not None:
            best = max(best, (f.time_us - last, last))
    return best


def own_delay(f):
    """Last round trip between this console and the server, -1 unknown. Before version 0.12.0 only a smoothed one was kept."""
    return f.c.get("delay_ms", f.c.get("rtt_ms", -1))


def waiting_lines(frames):
    """Which player an online game waited for, how long, and whether the link of this console was the slow one."""
    waits = [f for f in frames if f.c.get("stall")]
    if not waits:
        return []
    out, by = [], collections.Counter()
    for f in waits:
        if f.c.get("waits_for", -1) >= 0:
            by[f.c["waits_for"] + 1] += f.period
    if by:
        out.append("waited for " + ", ".join("player %d: %s" % (p, seconds(t)) for p, t in by.most_common()))
    length, start = longest_wait(frames)
    out.append("longest: %s, from %s on" % (seconds(length), at_time(start)))
    silent, since = longest_silence(frames)
    if silent > SILENCE_US:
        out.append("this console received nothing at all for %s, from %s on: its own link was cut, or the server's" % (
            seconds(silent), at_time(since)))
    known = [own_delay(f) for f in frames if own_delay(f) >= 0]
    then = [f for f in waits if own_delay(f) >= 0]
    if not known or not then:
        if silent <= SILENCE_US:
            out.append("the round trip of this console is not known, so neither is whose link was slow")
        return out
    best = min(known)
    total = sum(f.period for f in then)
    slow = sum(f.period for f in then if own_delay(f) > best + 100 or f.c.get("send_every", 1) > 1)
    trip = "round trip to the server %d ms during the waits, %d ms at best" % (median([own_delay(f) for f in then]), best)
    if slow * 2 > total:
        out.append("the link of this console was the slow one: " + trip)
    elif silent <= SILENCE_US:
        out.append("the link of this console was good (%s), so the delay arose on the way from %s" % (
            trip, "player %d" % by.most_common(1)[0][0] if by else "another player"))
    if 0 < slow * 2 <= total:
        out.append("its link was slow for %s of the waits" % seconds(slow))
    errors, left = (sum(f.c.get(k, 0) for f in frames) for k in ("net_errors", "left_out"))
    more, open_ = [], max(f.c.get("unconfirmed", 0) for f in frames)
    if open_:
        more.append("up to %d own inputs not confirmed by a player" % open_)
    if left:
        more.append("%d packets left out to relieve the link" % left)
    if errors:
        more.append("%d network errors on this console" % errors)
    return out + [", ".join(more)] if more else out


def wifi_gaps(log):
    """(start, length) of each time without Wi-Fi. The console often reads 0 bars for one frame of a good connection:
    that is no loss."""
    out, since = [], None
    bars = [e for e in log.events if e.kind == "WIFI"]
    for e in bars:
        if e.b and since is not None:
            out.append((since, e.time_us - since))
            since = None
        elif not e.b and e.a > 0:
            since = e.time_us
    if since is not None:
        out.append((since, max(e.time_us for e in log.events) - since))
    return [x for x in out if x[1] >= 500000]


def wifi_line(log):
    w = [s.wifi for s in log.sys if s.wifi >= 0]
    return "Wi-Fi signal: %d of 3 at the lowest, %d usually" % (min(w), median(w)) if w else ""


def report(log, symbols=None, events=20, out=print):
    h = log.header
    version = log.number("version")
    out("%s, %sbuild %s, commit %s" % (h.get("console", "unknown console"), "version %s, " % app_version.text(version) if version else "",
                                       h.get("build_hash", "?")[:8], h.get("git_commit", "?")))
    n = len(log.frames)
    span = log.frames[-1].time_us - log.frames[0].time_us if n else 0
    out("%s session, %d frames in %s" % (h.get("kind", "unknown"), n, at_time(span)) + (
        ", player %d, seed %d" % (log.number("local_slot") + 1, log.number("seed")) if h.get("kind") == "game" else ""))
    for r in log.reports:
        out("reported at %s, frame %s: %s" % (at_time(number(r.get("time_us"))), r.get("frame", "?"),
                                              r.get("reason", "?")))
        got = log.copied(r)
        if BLOB_STATE in got:
            out("  its state is the one before frame %d%s" % (got[BLOB_STATE].frame, "; copied in a crash or a hang, so it may be half a frame"
                                                              if got[BLOB_STATE].unsafe else ""))
        shots = [(n, got[k].frame) for k, n in ((BLOB_TOP, "top"), (BLOB_BOTTOM, "bottom")) if k in got]
        if shots:
            out("  its pictures: " + ", ".join("%s screen in frame %d" % x for x in shots))
    out("")
    found = analyse(log, symbols)
    if not found:
        out("Nothing unusual was recorded. Next step: diag.py replay, to check the states and see the picture.")
    if log.number("online") and n and not any(f.title.startswith("The game waited") for f in found):
        out("Online: waited %s in all for other players; %s" % (seconds(waited_us(log.frames)), network_line(log.frames) or "round trip unknown"))
    for i, f in enumerate(found):
        out("%d. %s" % (i + 1, f.title))
        for line in f.lines:
            out("     " + line)
    if n:
        out("")
        out("Times per frame       usual    worst 1%      worst")
        for k in ["work"] + TIMERS[1:]:
            v = [work_of(f) if k == "work" else f.t.get(k, 0) for f in log.frames]
            if any(v):
                out("  %-12s %12s %11s %10s" % (k, ms(median(v)), ms(percent(v, 99)), ms(max(v))))
    if log.events and events:
        out("")
        out("Last events")
        for e in log.events[-events:]:
            out("  %9s  %s" % (at_time(e.time_us), event_line(e)))
    return found


# ---------------------------------------------------------------- symbols

def crash_kind(c):
    if len(c.regs) != 17:
        return "signal %d" % c.type
    name = {0: "jump to an address without code", 1: "bad memory access", 2: "undefined instruction",
            3: "floating point exception"}.get(c.type, "exception %d" % c.type)
    if c.type == 1:
        name += " %s 0x%08x" % ("writing" if c.fsr >> 11 & 1 else "reading", c.far)
        if c.far < 0x1000:
            name += " (a null pointer)"
    return name


def read_elf(path):
    return gzip.decompress(pathlib.Path(path).read_bytes()) if str(path).endswith(".gz") else pathlib.Path(path).read_bytes()


@contextlib.contextmanager
def open_elf(path):
    """An Elf; a compressed one is unpacked for the binutils and removed afterwards."""
    if not str(path).endswith(".gz"):
        yield Elf(path)
        return
    TMP.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=TMP, suffix=".elf") as f:
        f.write(read_elf(path))
        f.flush()
        yield Elf(f.name)


class Elf:
    """Just enough of a 32-bit little-endian ELF: code sections and symbol lookup through binutils."""

    def __init__(self, path):
        self.path = str(path)
        d = read_elf(path)
        if d[:6] != b"\x7fELF\x01\x01":
            raise Bad("not a 32-bit ELF file")
        off, = struct.unpack_from("<I", d, 32)
        size, count = struct.unpack_from("<HH", d, 46)
        self.code = []
        for i in range(count):
            _, typ, flags, addr, at, n = struct.unpack_from("<6I", d, off + i * size)
            if typ == 1 and flags & 4:
                self.code.append((addr, d[at:at + n]))

    def word(self, addr):
        for base, d in self.code:
            if base <= addr and addr + 4 <= base + len(d):
                return int.from_bytes(d[addr - base:addr - base + 4], "little")
        return None

    def is_return(self, addr):
        """Does the instruction before addr call something?"""
        w = self.word(addr - 4) if addr & 3 == 0 else None
        return w is not None and (w & 0x0F000000 == 0x0B000000 or w & 0x0FFFFFF0 == 0x012FFF30
                                  or w & 0xFE000000 == 0xFA000000)

    def tool(self, name, *args, text=None):
        exe = TOOLCHAIN / ("arm-none-eabi-" + name)
        return subprocess.run([str(exe), *args], input=text, capture_output=True, text=True, check=True).stdout

    def symbol(self, name):
        for line in self.tool("nm", self.path).splitlines():
            p = line.split()
            if len(p) == 3 and p[2] == name:
                return int(p[0], 16) & ~1
        return None

    def lines(self, addrs):
        if not addrs:
            return []
        raw = self.tool("addr2line", "-f", "-C", "-e", self.path, *["0x%x" % a for a in addrs]).splitlines()
        out = []
        for i in range(0, len(raw) - 1, 2):
            where = raw[i + 1].split(" (disc")[0]
            where = re.sub(r"^.*?/(third_party|port|ctr|net|build)/", r"\1/", where)
            out.append("%s (%s)" % (raw[i], where))
        return out


def find_elf(log, symbols=None):
    p = pathlib.Path(symbols) if symbols else SYMBOLS
    if p.is_dir():
        h = log.header.get("build_hash", "")
        if not re.fullmatch("[0-9a-f]{32}", h):
            return None
        p = next((q for q in (p / (h + ".elf.gz"), p / (h + ".elf")) if q.is_file()), p / h)
    return p if p.is_file() else None


def symbolize_crash(log, c, symbols=None):
    split = lambda b: [int.from_bytes(b[i:i + 4], "little") for i in range(0, len(b) - 3, 4)]
    words = split(c.stack)
    path = find_elf(log, symbols)
    if len(c.regs) not in (0, 17):
        return ["pc 0x%x lr 0x%x" % (c.regs[32], c.regs[30])] if len(c.regs) == 33 else []
    raw = ["pc 0x%08x lr 0x%08x" % (c.regs[15], c.regs[14])] if c.regs else []
    if not path:
        return raw + ["no ELF for this build in build/symbols, so no function names"]
    try:
        with open_elf(path) as elf:
            anchor = elf.symbol("diag_init")
            if not anchor:
                return raw + ["the stored ELF is not from this build (it has no diag_init)"]
            slide = log.number("anchor_diag_init") - anchor if log.number("anchor_diag_init") else 0
            out, addrs, labels = [], [], []
            if c.regs:
                addrs += [c.regs[15] - slide, max(0, (c.regs[14] & ~1) - 4 - slide)]
                labels += ["in", "called from"]
            for w in reversed(split(c.second)):     # outermost call first: what lies deepest may be old
                a = w - slide
                if a > 0 and elf.is_return(a) and len(addrs) < 16:
                    addrs.append(a - 4)
                    labels.append("game stack, from the outside in:")
            for w in words:
                a = w - slide
                if a > 0 and elf.is_return(a) and len(addrs) < 26:
                    addrs.append(a - 4)
                    labels.append("maybe from")
            for label, line in zip(labels, elf.lines(addrs)):
                text = "%s %s" % (label, line)
                if not out or out[-1] != text:
                    out.append(text)
            return out + raw
    except (OSError, EOFError, zlib.error, subprocess.CalledProcessError, Bad) as e:
        return raw + ["cannot read symbols: %s" % e]


# ---------------------------------------------------------------- replay

def by_wide_picture(log):
    """From version 10 on, single play goes by the wide picture; 0 is a test build, 0.12.0 is 192."""
    return not log.number("online") and log.number("version") not in range(1, 10)


def picture_changes(log):
    """Frame -> 1 for the wide picture, for each time it was changed during single play. The last one before a frame counts."""
    if not by_wide_picture(log):
        return {}
    return {e.a: e.b for e in log.events if e.kind == "NOTE" and e.text == PICTURE_NOTE}


def plan(log, until=None, rollbacks=False):
    """The operations for replay/runner.js, the frame reached, and why it ends there."""
    final = log.final_inputs()
    ops, frame, why = [], 0, "end of the recording"
    hashes = {h.frame: h for h in log.hashes}
    if not rollbacks:
        changes = picture_changes(log)
        while until is None or frame < until:
            if frame in hashes:
                ops.append(["hash", frame, "%016x" % hashes[frame].total, hashes[frame].regions])
            if frame not in final:
                if any(f > frame for f in final):
                    why = "inputs of frame %d are missing" % frame
                break
            keys, cpu = final[frame]
            if frame in changes:
                ops.append(["wide", changes[frame]])
            ops.append(["run", *keys, cpu, 0])
            frame += 1
        else:
            why = "requested frame"
            if frame in hashes:
                ops.append(["hash", frame, "%016x" % hashes[frame].total, hashes[frame].regions])
        return ops, frame, why

    # As it happened: first with the inputs known at the time, then corrected. What happened before
    # frame f ran is taken strictly in order: a stalled frame can hold several rollbacks.
    first = {i.frame: i for i in log.inputs}
    before = collections.defaultdict(list)
    for x in log.trace:
        before[x.local].append(x)
    targets = {s.frame for s in log.steps if s.kind == "rollback"}
    got, cpu_from, last = {}, {}, {}

    def run(f, replay):
        if f in hashes:
            ops.append(["hash", f, None, None])
        if f in targets:
            ops.append(["save", f])
        keys, cpu = list(first[f].keys), first[f].cpu
        if replay:
            for s in range(4):
                if (f, s) in got:
                    keys[s] = got[f, s]
                elif s in last and f > last[s][0]:
                    keys[s] = last[s][1]        # the prediction made at that moment
                if f >= cpu_from.get(s, 1 << 32):
                    cpu |= 1 << s
                if cpu >> s & 1:
                    keys[s] = 0
        ops.append(["run", *keys, cpu, int(replay)])

    while until is None or frame < until:
        for x in before.get(frame, ()):
            if isinstance(x, Remote):
                got.setdefault((x.frame, x.slot), x.keys)
                if x.slot not in last or x.frame > last[x.slot][0]:
                    last[x.slot] = (x.frame, x.keys)
            elif x.kind == "cpu":
                cpu_from[x.value & 3] = x.frame
            elif x.kind == "rollback":
                if x.frame >= frame or x.frame not in first:
                    raise Bad("rollback to frame %d at frame %d makes no sense" % (x.frame, frame))
                ops.append(["load", x.frame])
                for f in range(x.frame, frame):
                    run(f, True)
        if frame not in first:
            break
        run(frame, False)
        frame += 1
    if frame in hashes:
        ops.append(["hash", frame, None, None])
    return ops, frame, why if until is None or frame < until else "requested frame"


Result = collections.namedtuple("Result", "checked mismatch regions last_good frame why output")


def colours(log):
    """Of the Kirbys in slots 0 to 3. 255 is the slot's own, which is all there was before version 0.12.1; 14 to 23 are
    not in the original."""
    try:
        found = [int(x) for x in log.header["colours"].split(",")]
    except (KeyError, ValueError):
        return [255] * 4
    return found if len(found) == 4 and all(0 <= x < 24 or x == 255 for x in found) else [255] * 4


def run_game(log, ops, game, rom=None, node="node"):
    save = log.find_blob(BLOB_SAVE)
    if log.number("save_size") and not save:
        raise Bad("the starting save is missing from the file")
    start = {"init": {"save": base64.b64encode(save.data).decode() if save else None,
                      "seed": log.number("seed"), "player_mask": log.number("player_mask", 1),
                      "local_slot": log.number("local_slot"), "online": log.number("online"), "one_file": log.number("one_file"),
                      "wide": log.header.get("picture") == "wide" and by_wide_picture(log),
                      "changes": bool(picture_changes(log)), "colours": colours(log),
                      "rom_sha1": log.header.get("rom_sha1"), "rom": str(rom) if rom else None,
                      "build_hash": log.header.get("build_hash")}}
    text = json.dumps(start) + "\n" + "\n".join(json.dumps(o) for o in ops) + "\n"
    p = subprocess.run([node, str(RUNNER), str(game)], input=text, capture_output=True, text=True)
    lines = []
    for line in p.stdout.splitlines():
        try:
            lines.append(json.loads(line))
        except ValueError:
            pass
    if p.returncode:
        raise Bad("the game could not run: " + (clean(p.stderr.strip().split("\n")[-1]) or "status %d" % p.returncode))
    return lines


def reported_end(log):
    """Where a replay stops by itself: the frame of the last report has run, and the state is the one the report holds."""
    r = log.reports[-1]
    at, state = number(r.get("frame")) + 1, log.copied(r).get(BLOB_STATE)
    return max(at, state.frame) if state and not state.unsafe else at


def replay(log, game=None, rollbacks=False, until=None, rom=None, outdir=None):
    """Runs the session again. The mismatch, if any, is the first recorded hash that differs."""
    if not log.inputs:
        raise Bad("no inputs in this file")
    if min(i.frame for i in log.inputs) != 0:
        raise Bad("the recording does not start at frame 0")
    ops, frame, why = plan(log, until, rollbacks)
    if outdir:
        pathlib.Path(outdir).mkdir(parents=True, exist_ok=True)
        ops.append(["picture", str(pathlib.Path(outdir).resolve() / "picture.ppm")])
        ops.append(["state", str(pathlib.Path(outdir).resolve() / "state.bin")])
    lines = run_game(log, ops, game or ADAPTER, rom)
    want = {h.frame: h for h in log.hashes}
    got = {x["hash"]: x for x in lines if "hash" in x}
    checked, last_good = 0, None
    for f in sorted(got):
        checked += 1
        if int(got[f]["total"], 16) != want[f].total:
            a, b = want[f].regions, got[f].get("regions") or []
            regions = [log.region_name(i) for i in range(min(len(a), len(b))) if a[i] != b[i]]
            return Result(checked, f, regions, last_good, frame, "mismatch", lines)
        last_good = f
    return Result(checked, None, [], last_good, frame, why, lines)


def print_replay(r, log, out=print):
    if r.mismatch is None:
        out("Reproduced: %d state checks agree, up to frame %d (%s)." % (r.checked, r.frame, r.why))
        if not r.checked:
            out("Nothing was checked, because the recording holds no state hashes.")
        return
    out("DIFFERENT at frame %d." % r.mismatch)
    if r.last_good is None:
        out("The very first check differs, so the start is not the same: another ROM, save, seed or build, "
            "or a state that is not the same on both machines (pointers, for example).")
    else:
        out("Frame %d was still equal, so the difference began in frames %d to %d." % (
            r.last_good, r.last_good, r.mismatch - 1))
    if r.regions:
        out("Different regions: " + ", ".join(r.regions))


# ---------------------------------------------------------------- compare

def compare(a, b, out=print):
    """Returns (first differing frame or None, regions, first differing input or None)."""
    for k, what in (("game_id", "game"), ("build_hash", "build"), ("rom_sha1", "ROM"), ("seed", "seed")):
        if a.header.get(k) != b.header.get(k):
            out("Not the same %s: %s and %s" % (what, a.header.get(k), b.header.get(k)))
    ha, hb = {h.frame: h for h in a.hashes}, {h.frame: h for h in b.hashes}
    both = sorted(set(ha) & set(hb))
    first = next((f for f in both if ha[f].total != hb[f].total), None)
    ia, ib = a.final_inputs(), b.final_inputs()
    end = min(confirmed_end(a), confirmed_end(b))
    bad_input = next((f for f in sorted(set(ia) & set(ib)) if f < end and ia[f] != ib[f]), None)
    regions = []
    if first is None:
        out("%d common state checks, all equal." % len(both))
    else:
        x, y = ha[first].regions, hb[first].regions
        regions = [a.region_name(i) for i in range(min(len(x), len(y))) if x[i] != y[i]]
        good = max([f for f in both if f < first], default=None)
        out("First difference at frame %d%s." % (first, "" if good is None else ", equal at frame %d" % good))
        if regions:
            out("Different regions: " + ", ".join(regions))
    if bad_input is not None:
        out("The inputs differ first at frame %d: %s against %s" % (bad_input, ia[bad_input], ib[bad_input]))
        out("So the network layer let them play different inputs; the game itself is not to blame.")
    elif first is not None:
        out("The inputs are the same, so the game did not behave the same with them. Next: diag.py replay on both.")
    out("")
    out("%-26s %12s %12s" % ("", "player %d" % (a.number("local_slot") + 1), "player %d" % (b.number("local_slot") + 1)))
    rows = [("frames", lambda l: len(l.frames)),
            ("usual work, ms", lambda l: "%.1f" % (median([work_of(f) for f in l.frames]) / 1000)),
            ("worst 1% work, ms", lambda l: "%.1f" % (percent([work_of(f) for f in l.frames], 99) / 1000)),
            ("frames rolled back", lambda l: sum(1 for f in l.frames if f.c.get("rollback_depth"))),
            ("deepest rollback", lambda l: max([f.c.get("rollback_depth", 0) for f in l.frames], default=0)),
            ("stalls", lambda l: sum(f.c.get("stall", 0) for f in l.frames)),
            ("round trip, ms", lambda l: median([f.c["rtt_ms"] for f in l.frames if "rtt_ms" in f.c])),
            ("packets lost", lambda l: sum(f.c.get("pkt_lost", 0) for f in l.frames)),
            ("sound breaks", lambda l: sum(f.c.get("audio_underrun", 0) for f in l.frames))]
    for name, fn in rows:
        out("%-26s %12s %12s" % (name, fn(a), fn(b)))
    return first, regions, bad_input


def confirmed_end(log):
    """Inputs below this frame are final on this console."""
    end = max([i.frame for i in log.inputs], default=-1) + 1
    me, mask = log.number("local_slot"), log.number("player_mask", 1)
    cpu = {s.value & 3 for s in log.steps if s.kind == "cpu"}
    for s in range(4):
        if mask >> s & 1 and s != me and s not in cpu:
            end = min(end, max([r.frame for r in log.remotes if r.slot == s], default=-1) + 1)
    return end


# ---------------------------------------------------------------- extract

def write_png(path, w, h, rgb565):
    rows = bytearray()
    for y in range(h):
        rows.append(0)
        for v in struct.unpack_from("<%dH" % w, rgb565, y * w * 2):
            rows += bytes(((v >> 11) * 255 // 31, (v >> 5 & 63) * 255 // 63, (v & 31) * 255 // 31))
    part = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                     + part(b"IDAT", zlib.compress(bytes(rows), 6)) + part(b"IEND", b""))


def extract(log, folder):
    folder = pathlib.Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    done = []
    for b in log.blobs:
        name = {BLOB_SAVE: "save.sav", BLOB_STATE: "state-%d.bin" % b.report, BLOB_TOP: "top-%d.png" % b.report,
                BLOB_BOTTOM: "bottom-%d.png" % b.report}.get(b.kind)
        if not name:
            continue
        if b.kind in (BLOB_TOP, BLOB_BOTTOM):
            if b.w * b.h * 2 != len(b.data) or not b.w or b.w > 400 or b.h > 240:
                continue
            write_png(folder / name, b.w, b.h, b.data)
        else:
            (folder / name).write_bytes(b.data)
        done.append(name)
    with open(folder / "log.txt", "w") as f:
        for e in log.events:
            f.write("%9s  %s\n" % (at_time(e.time_us), event_line(e)))
    with open(folder / "frames.csv", "w") as f:
        f.write(",".join(["time_us", "frame", "period"] + TIMERS + COUNTERS) + "\n")
        for x in log.frames:
            f.write(",".join(str(v) for v in [x.time_us, x.frame, x.period] + [x.t.get(k, 0) for k in TIMERS]
                             + [x.c.get(k, "") for k in COUNTERS]) + "\n")
    return done + ["log.txt", "frames.csv"]


def keep_symbols(elf, build_hash, folder=SYMBOLS, keep=5):
    if not re.fullmatch("[0-9a-f]{32}", build_hash):
        raise Bad("the build hash must be 32 hex digits")
    Elf(elf)
    folder = pathlib.Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    target = folder / (build_hash + ".elf.gz")
    new = target.with_suffix(".new")
    new.write_bytes(gzip.compress(read_elf(elf), 6))
    os.replace(new, target)
    (folder / (build_hash + ".elf")).unlink(missing_ok=True)
    old = sorted([*folder.glob("*.elf.gz"), *folder.glob("*.elf")], key=lambda p: p.stat().st_mtime)
    for p in old[:-keep]:
        p.unlink()
    return target


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("report")
    p.add_argument("file")
    p.add_argument("--symbols", help="ELF file, or folder of BUILDHASH.elf")
    p.add_argument("--events", type=int, default=20)
    p = sub.add_parser("replay")
    p.add_argument("file")
    p.add_argument("--rollbacks", action="store_true", help="repeat every rollback as it happened")
    p.add_argument("--until", type=int, help="stop before this frame (default: that of the state in the last report)")
    p.add_argument("--all", action="store_true", help="do not stop at the reported frame")
    p.add_argument("--out", help="folder for the picture and state at the end")
    p.add_argument("--rom", help="ROM file, if the game needs one")
    p.add_argument("--game", help="game module, default port/diag/replay/game.js")
    p = sub.add_parser("symbolize")
    p.add_argument("file")
    p.add_argument("--symbols")
    p = sub.add_parser("compare")
    p.add_argument("a")
    p.add_argument("b")
    p = sub.add_parser("extract")
    p.add_argument("file")
    p.add_argument("dir")
    p = sub.add_parser("keep-symbols")
    p.add_argument("elf")
    p.add_argument("hash")
    a = ap.parse_args(argv)
    try:
        if a.cmd == "report":
            report(load(a.file), a.symbols, a.events)
        elif a.cmd == "replay":
            log = load(a.file)
            until = a.until
            if until is None and not a.all and log.reports:
                until = reported_end(log)
            r = replay(log, a.game, a.rollbacks, until, a.rom, a.out)
            print_replay(r, log)
            return 1 if r.mismatch is not None else 0
        elif a.cmd == "symbolize":
            log = load(a.file)
            if not log.crashes:
                print("No crash or hang in this file.")
            for c in log.crashes:
                print("%s at frame %d" % ("hang" if c.kind == 2 else crash_kind(c), c.frame))
                for line in symbolize_crash(log, c, a.symbols):
                    print("  " + line)
                if len(c.regs) == 17:
                    print("  " + " ".join("%s=%08x" % x for x in zip(REGS, c.regs)))
        elif a.cmd == "compare":
            return 1 if compare(load(a.a), load(a.b))[0] is not None else 0
        elif a.cmd == "extract":
            print("\n".join(extract(load(a.file), a.dir)))
        elif a.cmd == "keep-symbols":
            print(os.path.relpath(keep_symbols(a.elf, a.hash)))
    except (Bad, OSError) as e:
        print("diag.py: %s" % e, file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
