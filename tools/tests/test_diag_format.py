import contextlib
import pathlib
import sys
import io
import random
import re
import struct
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import util  # noqa: E402
from util import diag  # noqa: E402


def quiet_report(log, **kw):
    lines = []
    found = diag.report(log, out=lines.append, **kw)
    return found, "\n".join(map(str, lines))


class Format(unittest.TestCase):
    def test_times(self):
        """The clocks of two cores differ a little, and the stamps of the records wrap."""
        for uptime in (60, 3400, 100000):
            for skew in (20, 0, -20):
                with self.subTest(uptime=uptime, skew=skew):
                    d = util.console("clock", uptime, skew, program=util.PROGRAM.with_name("test_card"))
                    logs = [diag.load(p) for p in util.files(d / "diag")]
                    games = [g for g in logs if g.header["kind"] == "game"]
                    self.assertEqual(len(games), 2)
                    for g, starts in zip(games, ((0, 2400, 38400), (38401, 38401, 38401))):
                        self.assertEqual(g.problems, [])
                        times = [e.time_us / 1e6 for e in g.events if e.text == "part"]
                        self.assertEqual(len(times), 3)
                        for at, start in zip(times, starts):
                            self.assertTrue(start <= at < start + 8, times)
                        self.assertEqual([f.frame for f in g.frames], list(range(90)))
                    for g in logs:
                        self.assertLess(int(g.header["start_us"]), 38410e6)
                        for x in g.frames + g.events + g.sys + g.hashes:
                            self.assertLess(x.time_us, 38410e6)

    def test_round_trip(self):
        """Everything the console program put in comes out again."""
        d = util.console("session", 1500)
        app, game = [diag.load(p) for p in util.files(d)]
        self.assertEqual([e.text for e in app.events if e.kind == "APP_STATE"], ["menu"])
        self.assertEqual(app.end["reason"], "game started")
        self.assertEqual(game.problems, [])
        self.assertEqual(game.header["build_hash"], bytes(range(1, 17)).hex())
        self.assertEqual(game.header["rom_sha1"], "aabb" + "00" * 18)
        self.assertEqual([game.region_name(i) for i in range(3)], ["rng", "players", "enemies"])
        self.assertEqual(game.header["late_input"], "1")
        self.assertEqual(game.find_blob(diag.BLOB_SAVE).data, bytes(i * 7 & 255 for i in range(300)))
        self.assertEqual([i.frame for i in game.inputs], list(range(1500)))

        def pad(frame, salt):
            return ((frame // (7 + salt)) * 2654435761 + salt * 977 & 0xFFFFFFFF) >> 13 & 0x3FF
        self.assertEqual([i.keys[0] for i in game.inputs], [pad(f, 1) for f in range(1500)])
        self.assertEqual([(r.frame, r.keys) for r in game.remotes], [(f, pad(f, 3)) for f in range(len(game.remotes))])
        final = game.final_inputs()
        for f in range(diag.confirmed_end(game)):
            self.assertEqual(final[f], ((pad(f, 1), pad(f, 3), 0, 0), 12))
        self.assertEqual([h.frame for h in game.hashes][:3], [0, 60, 120])
        self.assertTrue(all(len(h.regions) == 3 for h in game.hashes))
        self.assertEqual([(e.a, e.b) for e in game.events if e.kind == "ROOM"], [(0, i) for i in range(1, 6)])
        self.assertTrue(any(s.kind == "rollback" for s in game.steps))
        self.assertEqual(game.reports[0]["reason"], "test report")
        self.assertEqual(game.end["reason"], "left the game")
        self.assertEqual(len(game.find_blob(diag.BLOB_STATE).data), 72)
        top = game.find_blob(diag.BLOB_TOP)
        self.assertEqual((top.w, top.h, len(top.data)), (400, 240, 192000))
        self.assertEqual(struct.unpack_from("<2H", top.data, 398), (0xF800, 1400))
        out = util.folder()
        self.assertIn("top-1.png", diag.extract(game, out))
        self.assertEqual((out / "bottom-1.png").read_bytes()[:8], b"\x89PNG\r\n\x1a\n")

    def small_file(self):
        """A short real session without the pictures."""
        d = util.console("torn")
        return util.files(d)[-1].read_bytes()

    def test_truncation_at_every_byte(self):
        data = self.small_file()
        self.assertLess(len(data), 20000)
        ends = [0] + [p + 20 + len(b) for p, _, _, _, _, b in diag.split_chunks(data, [])]
        self.assertGreater(len(ends), 3)
        last = -1
        for n in range(len(data) + 1):
            problems = []
            whole = len(list(diag.split_chunks(data[:n], problems)))
            self.assertEqual(whole, sum(1 for e in ends[1:] if e <= n))
            self.assertGreaterEqual(whole, last)
            self.assertEqual(bool(problems), n not in ends[1:] and n != 16)
            last = whole
            if n % 16 == 0 or n in ends:
                quiet_report(diag.Log(data[:n]))

    def test_damage_anywhere(self):
        data = self.small_file()
        total = len(list(diag.split_chunks(data, [])))
        r = random.Random(1)
        for _ in range(1500):
            bad = bytearray(data)
            at = r.randrange(16, len(bad))
            bad[at] ^= 1 << r.randrange(8)
            log = diag.Log(bytes(bad))
            self.assertTrue(log.problems)
            self.assertEqual(len(list(diag.split_chunks(bytes(bad), []))), total - 1)

    def test_hostile_records(self):
        """Chunks with a correct checksum but nonsense inside."""
        r = random.Random(2)
        for _ in range(4000):
            body = bytes(r.randrange(256) for _ in range(r.randrange(200)))
            log = diag.Log(util.FILE_HEADER + util.chunk(r.randrange(8), body))
            quiet_report(log)
        for body in (b"\0" + bytes([diag.R_INPUT | 16]) + b"\xff" * 8 + b"\x7f",
                     struct.pack("<BBBBHHIIIIII", 2, 1, 0, 0, 0, 0, 0, 1, 0xFFFFFFFF, 0, 65536, 0)):
            for typ in (diag.CH_RECORDS, diag.CH_BLOB):
                self.assertTrue(diag.Log(util.FILE_HEADER + util.chunk(typ, body)).problems)

    def test_small_file_cannot_fill_the_memory(self):
        many = b"\0" + bytes([diag.R_INPUT | 16]) + util.varint(1 << 20)
        log = diag.Log(util.FILE_HEADER + util.chunk(diag.CH_RECORDS, many) * 40)
        self.assertLessEqual(len(log.inputs), diag.MAX_INPUTS)
        self.assertTrue(log.problems)

    def test_words_in_place_of_numbers(self):
        log = diag.Log(util.FILE_HEADER + util.chunk(diag.CH_REPORT, b"id=1\ntime_us=soon\nframe=-\n")
                       + util.chunk(diag.CH_END, b"reason=x\ndisk_errors=some\n"))
        quiet_report(log)
        self.assertEqual(diag.reported_end(log), 1)

    def test_no_control_codes_reach_the_terminal(self):
        text = b"\x1b]0;owned\x07\n\x9b31m"
        body = b"\0" + bytes([diag.R_EVENT]) + b"\0" + bytes([15]) + b"\0\0\x01" + util.varint(len(text)) + text
        log = diag.Log(util.FILE_HEADER + util.chunk(diag.CH_HEADER, b"git_commit=\x1b[2J\nkind=game")
                       + util.chunk(diag.CH_RECORDS, body))
        out = quiet_report(log)[1]
        self.assertIn("NOTE", out)
        self.assertFalse([c for c in out if ord(c) < 32 and c != "\n" or ord(c) > 126])

    def test_newer_version_is_refused(self):
        with self.assertRaises(diag.Bad):
            diag.Log(diag.FILE_MAGIC + struct.pack("<HHI", 2, 16, 0))

    def test_ring_overflow_is_counted(self):
        d = util.console("overflow")
        log = diag.load(d)
        self.assertEqual(log.problems, [])
        lost = sum(x.essential for x in log.drops)
        kept = len(log.inputs) + sum(1 for e in log.events if e.kind == "CPU_SWITCH")
        self.assertGreater(lost, 0)
        self.assertEqual(kept + lost, 120000)
        self.assertEqual([e.text for e in log.events if e.kind == "ROOM"], ["after"])

    def test_threads(self):
        d = util.console("threads")
        log = diag.load(d)
        self.assertEqual(sum(x.essential + x.minor for x in log.drops), 0)
        seen = {}
        for e in log.events:
            if e.kind == "CPU_SWITCH":
                seen.setdefault(e.a, []).append((e.b, e.text))
        self.assertEqual(sorted(seen), list(range(12)))
        for i, rows in seen.items():
            self.assertEqual(sorted(rows), [(n, "odd" if i & 1 else "even") for n in range(4000)])
        self.assertEqual([i.frame for i in log.inputs], list(range(1200)))
        # counts made on other threads end up in the frames, apart from what came after the last frame
        total = sum(f.c.get("pkt_in", 0) for f in log.frames)
        self.assertTrue(24000 < total <= 48000, total)

    def test_threads_of_the_app_give_their_place_back(self):
        """There are places for a few threads only: one that ends has to say so if it, or what it calls in its file, logs."""
        checked = 0
        for path in sorted((util.ROOT / "ctr" / "source").rglob("*.c")):
            text = path.read_text()
            if "diag_event(" not in text:
                continue
            for name in set(re.findall(r"threadCreate\((\w+),", text)):
                body = re.search(r"^static void %s\(void \*\w+\) \{\n(.*?)^\}" % name, text, re.S | re.M).group(1)
                body = re.sub(r"//[^\n]*", "", body)
                functions = dict(re.findall(r"^[a-z][^\n;=]*?\b(\w+)\([^\n;]*\) \{[^\n]*\n(.*?)^\}", text, re.S | re.M))
                called, more = {name}, True
                while more:
                    words = set(re.findall(r"\w+", " ".join(functions[f] for f in called)))
                    more = (words & set(functions)) - called
                    called |= more
                if not any("diag_" in functions[f] for f in called):
                    continue
                checked += 1
                self.assertRegex(body, r"diag_thread_done\(\);\s*\Z", "%s: %s" % (path.name, name))
                self.assertNotRegex(body, r"\breturn\b", "%s: %s" % (path.name, name))
        self.assertGreaterEqual(checked, 2)
        # linear memory has no lock, so the log's own threads must not ask for it
        self.assertNotIn("linearSpaceFree(", (util.ROOT / "port" / "diag" / "diag_ctr.c").read_text())

    def test_other_threads_write_into_the_right_session(self):
        seen = 0
        for f in util.files(util.console("boundary")):
            log = diag.load(f)
            for e in log.events:
                self.assertLessEqual(e.a, log.number("seed"), f.name)
                seen += 1
        self.assertGreater(seen, 400)

    def test_flood_keeps_inputs(self):
        d = util.console("flood")
        log = diag.load(d)
        self.assertEqual([i.frame for i in log.inputs], list(range(200)))
        n = sum(e.a if e.more else 1 for e in log.events if e.kind == "STUB")
        self.assertEqual(n, 20000)
        self.assertLess(log.path.stat().st_size, 20000)

    def test_last_minute_survives_the_size_limit(self):
        d = util.console("long")
        log = diag.load(d)
        self.assertLessEqual(log.path.stat().st_size, 1 << 20)
        self.assertEqual(log.reports[-1]["reason"], "late")
        at = int(log.reports[-1]["time_us"])
        recent = [f.frame for f in log.frames if at - 1000000 < f.time_us < at]
        self.assertGreater(len(recent), 60)
        self.assertEqual(recent, list(range(recent[0], recent[0] + len(recent))))
        self.assertIsNotNone(log.find_blob(diag.BLOB_TOP))


class Findings(unittest.TestCase):
    def report_of(self, *args, **kw):
        return quiet_report(diag.load(util.console(*args, **kw)))

    def test_crash(self):
        found, text = self.report_of("crash", status=99)
        self.assertTrue(found[0].title.startswith("Crash at frame 60"))
        self.assertIn("running part: draw", text)
        self.assertIn("just before", text)

    def test_hang(self):
        found, text = self.report_of("hang")
        self.assertIn("stopped responding at frame 60", found[0].title)
        self.assertIn("running part when it hung: draw", text)
        self.assertIn("recovered from the hang", text)

    def test_hang_has_the_second_stack(self):
        c = diag.load(util.console("hang")).crashes
        self.assertEqual([(len(x.stack), x.second) for x in c], [(8192, b"\x77" * 8192)])

    def test_hang_is_never_called_a_crash(self):
        def record(kind):
            return util.chunk(diag.CH_CRASH, struct.pack("<12IQ", kind, 0, 0, 0, 0, 0, 0, 0, 60, 0, 0, 4, 0) + b"abcd")
        for kinds, crashes, problems in (((2, 3), [2], 0), ((3,), [2], 0), ((2, 4), [2], 1), ((4,), [], 1), ((1, 3), [1, 2], 0)):
            log = diag.Log(util.FILE_HEADER + b"".join(map(record, kinds)))
            self.assertEqual(([c.kind for c in log.crashes], len(log.problems)), (crashes, problems), kinds)
            if 1 not in kinds:
                self.assertFalse([f for f in diag.analyse(log) if f.title.startswith("Crash")])

    def test_crash_while_a_hang_is_saved(self):
        self.assertEqual([c.kind for c in diag.load(util.console("hangcrash", status=99)).crashes], [2, 1])

    def test_power_cut(self):
        found, _ = self.report_of("torn")
        self.assertIn("without a proper end", found[0].title)

    def test_slow_drawing(self):
        d = util.console("slow")
        log = diag.load(d)
        found, text = quiet_report(log)
        self.assertIn("Slow frames: 30 of", found[0].title)
        self.assertIn("biggest cause: drawing", text)
        self.assertIn("together with slow frames", text)
        self.assertEqual(log.reports[0]["automatic"], "1")
        # 100 ms each of drawing and network passed before the first frame
        self.assertLess(log.frames[0].t.get("draw", 0) + log.frames[0].t.get("net", 0), 50000)

    def test_wifi(self):
        def bars(*rows):
            out, last = b"\0", 0
            for t, a, b in rows:
                out += bytes([diag.R_EVENT]) + util.zigzag(t - last) + bytes([diag.EVENTS.index("WIFI")]) + util.zigzag(a) + util.zigzag(b) + b"\0"
                last = t
            log = diag.Log(util.FILE_HEADER + util.chunk(diag.CH_RECORDS, out))
            return [f.title for f in diag.analyse(log) if "Wi-Fi" in f.title], [diag.event_line(e) for e in log.events]
        # the app logs the bars before and after; a single frame with 0 is a bad reading
        self.assertEqual(bars((0, -1, 3), (5000000, 3, 0), (5016000, 0, 3)), (
            [], ["Wi-Fi 3 of 3 bars, at the start", "Wi-Fi lost, before 3", "Wi-Fi 3 of 3 bars, before 0"]))
        self.assertEqual(bars((0, -1, 3), (5000000, 3, 0), (9000000, 0, 2))[0], ["Wi-Fi was lost 1 times, first at 0:05.00"])
        self.assertEqual(bars((0, -1, 0), (5000000, 0, 3))[0], [])       # off until then

    def hand_made(self, rows, header=b"kind=game\n", events=b""):
        data = util.FILE_HEADER + util.chunk(diag.CH_HEADER, header)
        for i in range(0, len(rows), 60):
            data += util.chunk(diag.CH_RECORDS, util.frame_records(rows[i:i + 60], i * 16743), flags=1)
        return quiet_report(diag.Log(data + events + util.chunk(diag.CH_END, b"reason=x")))

    def test_nothing_wrong(self):
        found, text = self.hand_made([(f, 16743, {"frame": 16000, "sim": 4000, "idle": 9000}, {}) for f in range(600)])
        self.assertEqual(found, [])
        self.assertIn("Nothing unusual", text)

    def test_slow_because_of_rollback(self):
        rows = []
        for f in range(1200):
            deep = f > 600 and f % 5 == 0
            rows.append((f, 16743, {"frame": 21000 if deep else 16000, "sim": 3000, "idle": 0 if deep else 9000,
                                    "replay": 14000 if deep else 0, "draw": 3000},
                         {"rollback_depth": 10 if deep else 0, "replayed": 10 if deep else 0, "rtt_ms": 180}))
        found, text = self.hand_made(rows)
        titles = " ".join(f.title for f in found)
        self.assertIn("Slow frames", titles)
        self.assertIn("Rollback storm", titles)
        self.assertIn("biggest cause: replaying after a rollback", text)
        self.assertIn("round trip 180 ms", text)

    def test_audio_alone(self):
        rows = [(f, 16743, {"frame": 9000, "sim": 4000}, {"audio_underrun": 1} if f % 100 == 50 else {})
                for f in range(600)]
        found, text = self.hand_made(rows)
        self.assertIn("Sound broke up", found[0].title)
        self.assertIn("not together with slow frames", text)

    def test_audio_after_waiting(self):
        """The buffer runs dry a few frames after the game began to wait."""
        rows = [(f, 16743, {"frame": 9000, "sim": 4000}, {"audio_underrun": 1} if f % 100 == 50 else {"stall": 1} if f % 100 == 42 else {})
                for f in range(600)]
        found, text = self.hand_made(rows)
        self.assertIn("5 of 5 right after the game had waited for the other player: that is the cause", text)
        self.assertNotIn("likely cause", text)
        self.assertTrue(found[0].title.startswith("The game waited"))

    def test_slow_clock_and_stalls(self):
        rows = [(f, 16743, {"frame": 9000}, {"stall": 1} if f % 50 == 0 else {}) for f in range(1000)]
        found, _ = self.hand_made(rows, b"kind=game\ncpu_mhz=268\n")
        self.assertIn("268 MHz", found[0].title)
        self.assertTrue(any("waited for the other player" in f.title for f in found))

    def online(self, link, frames=1200):
        """An online game that waits 2 s from frame 600 on; link(waiting): the counters of the link."""
        rows = []
        for f in range(frames):
            waiting = 600 <= f < 720
            c = {"pkt_in": 1, "waits_for": 2, "delay_ms": 140, "send_every": 1, "unconfirmed": 9, **link(f, waiting)}
            rows.append((f, 16743, {"frame": 9000, "sim": 4000}, {**c, "stall": 1} if waiting else c))
        return self.hand_made(rows, b"kind=game\nonline=1\nlocal_slot=0\n")

    def test_waiting_for_a_player(self):
        found, text = self.online(lambda f, w: {})
        self.assertEqual(found[0].title, "The game waited for the other player 120 times, 2.0 s in all")
        self.assertIn("waited for player 3: 2.0 s", text)
        self.assertIn("longest: 2.0 s, from 0:10.0", text)
        self.assertIn("the link of this console was good (round trip to the server 140 ms during the waits, 140 ms at best), "
                      "so the delay arose on the way from player 3", text)
        self.assertIn("up to 9 own inputs not confirmed", text)
        self.assertNotIn("the slow one", text)

    def test_waiting_because_of_the_own_link(self):
        for slow in ({"delay_ms": 900}, {"send_every": 4, "left_out": 3, "net_errors": 1}):
            _, text = self.online(lambda f, w: slow if w else {})
            self.assertIn("the link of this console was the slow one", text)
            self.assertNotIn("was good", text)
        self.assertIn("360 packets left out to relieve the link, 120 network errors on this console", text)

    def test_own_link_cut(self):
        """The last round trip stays as it was, so it proves nothing when no packet comes."""
        _, text = self.online(lambda f, w: {"pkt_in": 0} if 540 <= f < 720 else {})
        self.assertIn("received nothing at all for 3.0 s", text)
        self.assertNotIn("was good", text)

    def test_little_waiting(self):
        rows = [(f, 16743, {"frame": 9000}, {"rtt_ms": 60, "stall": int(f == 300)}) for f in range(600)]
        found, text = self.hand_made(rows, b"kind=game\nonline=1\n")
        self.assertEqual(found, [])
        self.assertIn("Online: waited 0.0 s in all for other players; round trip 60 ms usual", text)

    def test_counters_of_the_future(self):
        """Unknown counters are skipped; a log of version 11 has none of the last six."""
        row = util.frame_records([(5, 16743, {}, {"stall": 2})])
        more = util.varint(0) + bytes([diag.R_FRAME]) + util.zigzag(16743) + util.zigzag(5) + util.varint(16743) + util.varint(0)
        more += util.varint(1 << 2 | 1 << 25) + util.zigzag(2) + util.zigzag(77)
        for data in (row, more):
            log = diag.Log(util.FILE_HEADER + util.chunk(diag.CH_RECORDS, data + data[1:], flags=1))
            self.assertEqual(([f.c for f in log.frames], log.problems), ([{"stall": 2}] * 2, []))

    def test_command_line(self):
        d = util.console("torn")
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(diag.main(["report", str(d)]), 0)
            self.assertEqual(diag.main(["symbolize", str(d)]), 0)
        self.assertIn("without a proper end", out.getvalue())
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(diag.main(["report", str(util.TMP / "missing.kdg")]), 2)


if __name__ == "__main__":
    unittest.main()
