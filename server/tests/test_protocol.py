"""Every message and rule in docs/PROTOCOL.md, with a hand-moved clock."""
import struct
import unittest
import zlib

from helpers import *
from helpers import ks

STRANGER = ("203.0.113.9", 999)


class Case(unittest.TestCase):
    def setUp(self):
        self.b = Bench()

    def logged(self, text):
        return sum(text in line for line in self.b.lines)


class Choices(Case):
    """Colours, and what the leader's save has unlocked."""

    def setUp(self):
        super().setUp()
        self.players = [self.b.join() for _ in range(3)]
        self.a, self.b1, self.c = self.players
        self.b.run(.3, self.players)

    def colour(self, player, seq, colour):
        return self.b.send(player, COLOUR, colour_body(seq, colour))

    def save(self, player, seq, treasures):
        return self.b.send(player, TREASURES, treasures_body(seq, treasures))

    def lobby(self, wait=.3):
        """What everybody sees by now."""
        alive = [p for p in self.players if self.b.relay.slots[p.slot]]
        out = self.b.run(wait, alive)
        last = [of_type(out, LOBBY, p.addr)[-1] for p in alive]
        self.assertEqual(len({p.body for p in last}), 1)
        return last[0]

    def test_no_save_chosen_is_not_a_save_with_nothing(self):
        self.colour(self.a, 1, 2)
        seen = self.lobby()
        self.assertEqual((seen.treasures, seen.colours, seen.colour_seq), (None, [OWN] * 4, (1, 0, 0, 0)))
        self.save(self.a, 1, bytes(36))
        seen = self.lobby()
        self.assertEqual((seen.treasures, seen.colours, seen.treasures_seq), (bytes(36), [OWN] * 4, (1, 0, 0, 0)))
        self.save(self.a, 2, None)
        self.assertIsNone(self.lobby().treasures)

    def test_everybody_hears_of_a_change_at_once(self):
        t = treasures(1, 5)
        for change in (lambda: self.save(self.a, 1, t), lambda: self.colour(self.b1, 1, 5)):
            self.b.run(.17, self.players)
            out = change()
            self.assertEqual({p.type for p, _ in out}, {LOBBY})
            self.assertEqual({a for _, a in out}, {p.addr for p in self.players})
            self.assertEqual({p.treasures for p, _ in out}, {t})
        self.assertEqual({tuple(p.colours) for p, _ in out}, {(OWN, 5, OWN, OWN)})

    def test_only_paints_that_the_save_holds(self):
        for n, held in enumerate(((), (0,), (13,), (0, 4, 13), tuple(range(14))), 1):
            t = bytearray(treasures(*held))
            t[22:24] = b"\xff\xff"          # bits that are no paint
            t[21] |= 0xC0
            self.save(self.a, n, bytes(t))
            for colour in range(256):
                self.b.now += .11
                out = self.colour(self.b1, n * 256 + colour, colour)
                self.assertEqual(out[0][0].colours, [OWN, colour if colour in held or 14 <= colour <= 23 else OWN, OWN, OWN])

    def test_extra_paints_need_no_save(self):
        for n, treasures_ in enumerate((None, bytes(36), None, treasures(1)), 1):
            self.save(self.a, n, treasures_)
            for colour in (13, 14, 23, 24, 254, 255):
                self.b.now += .11
                out = self.colour(self.b1, n * 256 + colour, colour)
                self.assertEqual(out[0][0].colours, [OWN, colour if colour in (14, 23) else OWN, OWN, OWN])
        self.colour(self.b1, 2000, 23)
        self.colour(self.c, 2000, 1)
        self.assertEqual(self.lobby().colours, [OWN, 23, 1, OWN])
        self.save(self.a, 9, None)
        self.assertEqual(self.lobby().colours, [OWN, 23, OWN, OWN])
        self.assertEqual({tuple(p.colours) for p in self.start()}, {(OWN, 23, OWN, OWN)})

    def test_equal_colours_are_allowed(self):
        self.save(self.a, 1, treasures(7))
        for p in self.players:
            self.colour(p, 1, 7)
        self.assertEqual(self.lobby().colours, [7, 7, 7, OWN])

    def test_another_save(self):
        self.save(self.a, 1, treasures(7, 8))
        self.colour(self.b1, 1, 7)
        self.colour(self.c, 1, 8)
        self.assertEqual(self.lobby().colours, [OWN, 7, 8, OWN])
        self.save(self.a, 2, treasures(8))
        seen = self.lobby()
        self.assertEqual((seen.colours, seen.colour_seq), ([OWN, OWN, 8, OWN], (0, 1, 1, 0)))
        self.save(self.a, 3, None)
        self.assertEqual(self.lobby().colours, [OWN] * 4)
        self.save(self.a, 4, treasures(7, 8))
        self.assertEqual(self.lobby().colours, [OWN, 7, 8, OWN])

    def test_only_the_leader_decides_what_is_unlocked(self):
        self.save(self.a, 1, treasures(2))
        self.lobby()
        for p in (self.b1, self.c):
            self.assertEqual(self.save(p, 1, treasures(3)), [])     # nobody hears of it at once
        seen = self.lobby()
        self.assertEqual((seen.treasures, seen.treasures_seq), (treasures(2), (1, 1, 1, 0)))
        out = self.b.send(self.a, BYE, b"\0")                       # now B leads
        self.assertEqual({p.treasures for p in of_type(out, LOBBY)}, {treasures(3)})
        new = self.b.join()
        self.assertEqual(new.slot, 0)
        self.players = [new, self.b1, self.c]
        self.assertIsNone(self.lobby().treasures)
        self.save(new, 1, treasures(4))
        self.assertEqual(self.lobby().treasures, treasures(4))

    def test_who_leaves_takes_the_colour_along(self):
        self.save(self.a, 1, treasures(1, 2, 3))
        self.colour(self.b1, 9, 3)
        self.assertEqual(self.lobby().colours, [OWN, 3, OWN, OWN])
        out = self.b.send(self.b1, BYE, b"\0")
        self.assertEqual({tuple(p.colours) for p in of_type(out, LOBBY)}, {(OWN,) * 4})
        new = self.b.join()
        self.assertEqual(new.slot, 1)
        self.players[1] = new
        seen = self.lobby()
        self.assertEqual((seen.colours, seen.colour_seq), ([OWN] * 4, (0,) * 4))
        self.colour(new, 1, 2)                                      # counts from 1 again
        self.assertEqual(self.lobby().colours, [OWN, 2, OWN, OWN])

    def test_late_joiner_sees_everything(self):
        self.save(self.a, 1, treasures(6))
        self.colour(self.c, 1, 6)
        late = self.b.knock()
        lobby = only(self.b.send(late, PING, bytes(4)), LOBBY, late.addr)
        self.assertEqual((lobby.treasures, lobby.colours), (treasures(6), [OWN, OWN, 6, OWN]))

    def test_may_be_the_first_packet_after_welcome(self):
        self.save(self.a, 1, treasures(6))
        late = self.b.knock()
        out = self.colour(late, 1, 6)
        self.assertEqual(of_type(out, LOBBY, late.addr)[-1].colours, [OWN, OWN, OWN, 6])

    def test_copies_and_late_packets_change_nothing(self):
        self.save(self.a, 5, treasures(1, 2, 3))
        self.colour(self.b1, 5, 1)
        for seq, colour in ((5, 2), (4, 2), (0, 2), (5 - 0x7FFF & 0xFFFF, 2)):
            self.b.now += .2
            self.assertEqual(self.colour(self.b1, seq, colour), [])
            self.assertEqual(self.save(self.a, seq, treasures(9)), [])
        seen = self.lobby()
        self.assertEqual((seen.colours, seen.treasures), ([OWN, 1, OWN, OWN], treasures(1, 2, 3)))
        for seq in (0x7000, 0xE000, 0xFFFF, 1):                     # goes round
            self.b.now += .2
            self.colour(self.b1, seq, 1 + seq % 3)
            self.assertEqual(self.lobby().colours[1], 1 + seq % 3)

    def test_malformed(self):
        self.save(self.a, 1, treasures(1))
        before = self.lobby()
        for has in (2, 255):
            self.assertEqual(self.b.send(self.a, TREASURES, struct.pack("<HB36s", 9, has, treasures(2))), [])
        out = self.b.raw(pack(COLOUR, 1, self.a.token, colour_body(9, 1)), self.a.addr)
        self.assertEqual({p.type for p, _ in out} - {BYE}, set())   # a token for another slot
        after = self.lobby()
        self.assertEqual((after.body[4:60], after.colours, after.treasures),
                         (before.body[4:60], before.colours, before.treasures))
        self.save(self.a, 2, None)                                  # bytes without a save are not passed on
        self.b.send(self.a, TREASURES, struct.pack("<HB36s", 3, 0, treasures(2)))
        self.assertIsNone(self.lobby().treasures)

    def test_quick_changes_cost_little_and_the_last_one_wins(self):
        self.save(self.a, 1, treasures(*range(14)))
        self.b.run(.3, self.players)
        for player in (self.a, self.b1):
            count = 0
            for i in range(1000):                                   # 1 s
                self.b.now += .001
                got = self.b.send(player, COLOUR, colour_body(i + 1, i % 14))
                got += self.b.send(player, TREASURES, treasures_body(i + 2, treasures(*range(i % 2, 14))))
                got += self.b.tick()
                count += len(of_type(got, LOBBY, self.c.addr))
            self.assertLessEqual(count, 15)
            self.assertGreaterEqual(count, 9)
            out = self.b.run(.11, self.players)                     # not only with the next regular one
            self.assertEqual(of_type(out, LOBBY, self.c.addr)[0].colours[player.slot], 999 % 14)

    def start(self, change=lambda: None):
        save = b"x" * 1500
        self.b.send(self.a, START_REQ, start_req_body(save))
        change()
        for i in range(2):
            self.b.send(self.a, SAVE_CHUNK, chunk_body(save, i))
        out = []
        for p in self.players[1:]:
            if self.b.relay.slots[p.slot]:
                out += self.b.send(p, SAVE_ACK, save_ack_body(zlib.crc32(save), 3))
        return of_type(out, START)

    def test_start_fixes_the_colours(self):
        self.save(self.a, 1, treasures(1, 2, 3))
        self.colour(self.a, 1, 1)
        self.colour(self.b1, 1, 9)                                  # not unlocked
        self.colour(self.c, 1, 2)
        first = self.start(lambda: self.colour(self.c, 2, 3))       # changed in the last moment
        self.assertEqual({tuple(p.colours) for p in first}, {(1, OWN, 3, OWN)})
        self.assertEqual(len(first), 3)
        for seq, colour in ((3, 1), (4, 2)):
            self.assertEqual(self.colour(self.c, seq, colour), [])
            self.assertEqual(self.save(self.a, seq, treasures()), [])
        out = self.b.run(1, self.players)
        again = of_type(out, START)
        self.assertGreaterEqual(len(again), 24)                     # nobody has acknowledged it
        self.assertEqual({p.body for p in again}, {first[0].body})
        seen = of_type(out, LOBBY)[-1]
        self.assertEqual((seen.state, seen.colours, seen.treasures), (2, [1, OWN, 3, OWN], treasures(1, 2, 3)))
        self.b.send(self.c, BYE, b"\0")
        self.assertEqual(self.lobby().colours, [1, OWN, OWN, OWN])
        for p in (self.a, self.b1):
            self.b.send(p, BYE, b"\0")
        self.players = [self.b.join(), self.b.join()]               # the next session knows nothing of it
        seen = self.lobby()
        self.assertEqual((seen.colours, seen.treasures), ([OWN] * 4, None))

    def test_the_save_that_is_played_decides(self):
        """Its owner leaves once it is here: the others start with it, not with the next one's."""
        self.save(self.a, 1, treasures(1))
        self.save(self.b1, 1, treasures(2))
        self.colour(self.b1, 1, 1)
        self.colour(self.c, 1, 2)
        save = b"x" * 1500
        self.b.send(self.a, START_REQ, start_req_body(save))
        for i in range(2):
            self.b.send(self.a, SAVE_CHUNK, chunk_body(save, i))
        out = self.b.send(self.a, BYE, b"\0")
        seen = of_type(out, LOBBY)[-1]
        self.assertEqual((seen.state, seen.treasures, seen.colours), (1, treasures(1), [OWN, 1, OWN, OWN]))
        for p in (self.b1, self.c):
            out = self.b.send(p, SAVE_ACK, save_ack_body(zlib.crc32(save), 3))
        self.assertEqual({tuple(p.colours) for p in of_type(out, START)}, {(OWN, 1, OWN, OWN)})

    def test_abandoned_start(self):
        """Back in the lobby the leader's treasures count again."""
        self.save(self.a, 1, treasures(1))
        self.save(self.b1, 1, treasures(2))
        self.b.send(self.a, START_REQ, start_req_body(b"x" * 1500))
        out = self.b.send(self.a, BYE, b"\0")
        seen = of_type(out, LOBBY)[-1]
        self.assertEqual((seen.state, seen.leader, seen.treasures), (0, 1, treasures(2)))


class Header(Case):
    def test_malformed_packets_are_dropped_silently(self):
        p = self.b.join()
        good = pack(PING, p.slot, p.token, bytes(4))
        self.assertTrue(self.b.raw(good, p.addr))
        bad = {
            "empty": b"", "short header": good[:15], "no body": good[:16],
            "too short": good[:-1], "too long": good + b"\0",
            "magic": b"KAMQ" + good[4:],
            "version": good[:4] + b"\2" + good[5:],
            "type 0": pack(0, p.slot, p.token), "type 18": pack(18, p.slot, p.token),
            "type 255": pack(255, p.slot, p.token, bytes(4)),
            "slot 4": pack(PING, 4, p.token, bytes(4)),
            "slot 255": pack(PING, 255, p.token, bytes(4)),
            "vacant slot, zero token": pack(PING, 1, 0, bytes(4)),
            "zero token": pack(PING, p.slot, 0, bytes(4)),
            "oversize": good.ljust(1201, b"\0"),
        }
        for name, data in bad.items():
            with self.subTest(name):
                self.assertEqual(self.b.raw(data, STRANGER), [])
                self.assertEqual(self.b.relay.slots[0].addr, p.addr)

    def test_unknown_clients_are_told_so(self):
        """After a restart the players learn at once that their game is gone. The answer is never
        longer than the packet, so it cannot be used to flood somebody."""
        p = self.b.join()
        for name, slot, token in (("vacant slot", 1, p.token), ("wrong token", 0, p.token ^ 1),
                                  ("wrong token, high bit", 0, p.token ^ 1 << 63)):
            for kind, body in ((PING, bytes(4)), (INPUT, input_body(1, 0, [1])),
                               (SAVE_ACK, save_ack_body(1, 0)), (DROP_ACK, bytes(5))):
                with self.subTest(name, kind=kind):
                    data = pack(kind, slot, token, body)
                    out = self.b.raw(data, STRANGER)
                    self.assertEqual([(x.type, x.token, x.reason, to) for x, to in out],
                                     [(BYE, token, 5, STRANGER)])
                    self.assertTrue(all(len(d) <= len(data) for d, _ in self.b.sent[-1:]))
                    self.assertEqual(self.b.relay.slots[0].addr, p.addr)
            self.assertEqual(self.b.raw(pack(BYE, slot, token, b"\0"), STRANGER), [])

    def test_server_only_types_are_dropped(self):
        p = self.b.join()
        for kind in (WELCOME, REFUSE, LOBBY, START, DROP, DESYNC):
            for size in range(0, 80):
                self.assertEqual(self.b.send(p, kind, bytes(size)), [])

    def test_exact_length_for_every_client_type(self):
        p = self.b.join()
        for kind, size in {PING: 4, PONG: 4, START_REQ: 8, SAVE_ACK: 20, START_ACK: 4,
                           DROP_ACK: 5, CHECKSUM: 16, BYE: 1, COLOUR: 3,
                           TREASURES: 39}.items():
            for wrong in (size - 1, size + 1):
                self.b.now += 0.001
                self.b.send(p, kind, bytes(wrong))
                self.assertLess(self.b.relay.slots[0].last_rx, self.b.now)

    def test_malformed_packets_do_not_keep_a_client_alive(self):
        p = self.b.join()
        self.b.now += 4
        self.b.raw(pack(PING, p.slot, p.token), p.addr)
        self.b.raw(pack(PING, p.slot, p.token ^ 1, bytes(4)), p.addr)
        self.b.tick(1.0)
        self.assertTrue(self.b.relay.empty)


class Joining(Case):
    def test_welcome(self):
        out = self.b.raw(hello(0xDEADBEEF, tag=b"Meta Knight"), ("1.2.3.4", 5))
        w = only(out, WELCOME)
        self.assertEqual((w.nonce, w.assigned, w.max_players), (0xDEADBEEF, 0, 4))
        self.assertNotEqual(w.token, 0)
        self.assertEqual(len(out), 1)       # no more until the client has shown it got this
        self.assertEqual(self.b.lines, [])
        out = self.b.raw(pack(PING, 0, w.token, bytes(4)), ("1.2.3.4", 5))
        lobby = only(out, LOBBY)
        self.assertEqual((lobby.state, lobby.present, lobby.leader, lobby.loaded), (0, 1, 0, 0))
        self.assertEqual(lobby.tags, [b"Meta Knight", b"", b"", b""])
        self.assertEqual(lobby.token, w.token)
        self.assertEqual(self.logged("Meta Knight"), 1)

    def test_repeated_hello_gets_the_same_welcome(self):
        a = self.b.raw(hello(5), STRANGER)
        for _ in range(3):
            again = self.b.raw(hello(5), STRANGER)
            self.assertEqual([p.body for p, _ in again], [only(a, WELCOME).body])
            self.assertEqual(only(again, WELCOME).token, only(a, WELCOME).token)
        self.assertEqual(len(self.b.relay.joining), 1)

    def test_same_nonce_elsewhere_or_new_nonce_is_a_new_player(self):
        w = only(self.b.raw(hello(5), STRANGER), WELCOME)
        self.b.raw(pack(PING, 0, w.token, bytes(4)), STRANGER)
        self.assertEqual(only(self.b.raw(hello(5), ("9.9.9.9", 1)), WELCOME).assigned, 1)
        self.assertEqual(only(self.b.raw(hello(6), STRANGER), WELCOME).assigned, 2)

    def test_repeated_hello_during_a_game_is_not_refused(self):
        players, _ = self.b.begin()
        out = self.b.raw(hello(players[1].nonce), players[1].addr)
        self.assertEqual(only(out, WELCOME).token, players[1].token)

    def test_short_hello_gets_no_reply(self):
        for size in (69, 127):
            self.assertEqual(self.b.raw(hello(size=size), STRANGER), [])
            self.assertEqual(self.b.raw(hello(size=size, version=9), STRANGER), [])
        self.assertTrue(self.b.raw(hello(size=1200), STRANGER))
        self.assertEqual(self.b.raw(hello(size=1201), ("9.9.9.9", 1)), [])

    def test_hello_with_slot_or_token_is_dropped(self):
        self.assertEqual(self.b.raw(hello(token=1), STRANGER), [])
        self.assertEqual(self.b.raw(hello(slot=0), STRANGER), [])

    def refused(self, reason, data, addr=STRANGER):
        out = self.b.raw(data, addr)
        self.assertEqual(len(out), 1)
        p, to = out[0]
        self.assertEqual((p.type, p.reason, p.token, to), (REFUSE, reason, 0, addr))
        self.assertTrue(p.text)
        self.assertLess(len(p.body) + 16, len(data))    # no amplification
        return p

    def test_refuse_version(self):
        for old_or_new in (1, 2, 4, 255):
            p = self.refused(1, hello(42, version=old_or_new))
        self.refused(1, hello(42, version=1, max_rollback=0))   # as version 1 sends it
        self.assertEqual(p.nonce, 42)
        self.refused(1, hello(42, version=0))

    def test_connection_check_changes_nothing(self):
        """katam_check.py sends a HELLO with version 0. Try it in every state."""
        def snapshot():
            r = self.b.relay
            return ([dict(vars(c)) if c else None for c in r.slots], r.state, r.rom, r.build,
                    r.save_len, r.missing, r.game_id, dict(r.drops), r.lobby_seq, r.desync,
                    list(r.goodbyes))

        def check():
            before = repr(snapshot())
            for player in self.b.relay.clients:
                self.refused(1, hello(7, version=0), player.addr)
            for size in (128, 1054, 1200):
                self.refused(1, hello(7, version=0, size=size))
            self.assertEqual(repr(snapshot()), before)
        check()
        players = [self.b.join() for _ in range(4)]             # full
        check()
        self.b.send(players[0], START_REQ, start_req_body(b"x"))
        check()
        self.b.send(players[0], SAVE_CHUNK, chunk_body(b"x", 0))
        for p in players[1:]:
            self.b.send(p, SAVE_ACK, save_ack_body(zlib.crc32(b"x"), 1))
        self.assertEqual(self.b.relay.state, 2)
        self.b.play(players[0], self.b.relay.game_id, 0, [1, 2])
        check()
        self.assertEqual(self.logged("Connection check from 203.0.113.9"), 1)
        self.assertEqual(self.logged("Refused"), 0)

    def test_refuse_rom_and_build(self):
        self.b.join()
        self.refused(2, hello(9, rom=bytes(20)))
        self.refused(3, hello(9, build=bytes(16)))
        self.refused(2, hello(9, rom=bytes(20), build=bytes(16)))

    def test_refuse_full(self):
        for _ in range(4):
            self.b.join()
        self.refused(4, hello(9))

    def test_refuse_started_from_state_1_on(self):
        a, _ = self.b.join(), self.b.join()
        self.b.send(a, START_REQ, start_req_body(b"x"))
        self.refused(5, hello(9))
        b = Bench()
        b.begin()
        self.b = b
        self.refused(5, hello(9))

    def test_refuse_nametags(self):
        for tag in (b"", b" a", b"a ", b" ", b"a\0b", b"a\n", b"caf\xe9", b"a/b", b"\x1b[2J",
                    "伱".encode(), "\U00020BB7".encode(), b"\xe5\xb0"):
            with self.subTest(tag):
                self.refused(6, hello(9, tag=tag))
        self.refused(6, hello(9, tag=b"abcdefghijkl", tag_len=13))
        self.refused(6, hello(9, tag=b"abcdefghijkl", tag_len=255))
        self.refused(6, hello(9, tag="星之卡比大".encode()))
        self.assertTrue(self.b.relay.empty)
        self.assertFalse(any("\x1b" in line for line in self.b.lines))

    def test_good_nametags(self):
        for tag in (b"a", b"A b-c_d.e", b"abcdefghijkl", b"Zz 09"):
            self.assertEqual(self.b.join(tag).slot, len(self.b.relay.clients) - 1)

    def test_good_chinese_nametags(self):
        for tag in ("星之卡比".encode(), "小卡比".encode(), "A星b".encode(), "龘玥".encode()):
            self.assertEqual(self.b.join(tag).slot, len(self.b.relay.clients) - 1)

    def test_hello_needs_a_sensible_rollback_limit(self):
        for limit in (0, 25, 255):
            self.assertEqual(self.b.raw(hello(max_rollback=limit), STRANGER), [])
        for limit in (1, 24):
            self.assertTrue(self.b.raw(hello(max_rollback=limit), STRANGER))

    def test_junk_after_the_nametag_is_not_passed_on(self):
        p = self.b.join(b"ab\xffjunk", tag_len=2)
        self.assertEqual(of_type(self.b.run(.3, [p]), LOBBY)[0].body[8:21], b"\2ab" + bytes(10))

    def test_refusals_are_logged_once(self):
        self.b.join()
        for _ in range(100):
            self.b.now += 0.25
            self.b.raw(hello(9, rom=bytes(20)), STRANGER)
        self.assertEqual(self.logged("Refused 203.0.113.9"), 1)

    def test_lowest_free_slot_and_leader_change(self):
        a, b, c = self.b.join(b"a"), self.b.join(b"b"), self.b.join(b"c")
        self.assertEqual([p.slot for p in (a, b, c)], [0, 1, 2])
        out = self.b.send(a, BYE, b"\0")
        for p in (b, c):
            lobby = only(out, LOBBY, p.addr)
            self.assertEqual((lobby.leader, lobby.present), (1, 0b110))
            self.assertEqual(lobby.tags, [b"", b"b", b"c", b""])
        self.assertEqual(self.b.send(c, START_REQ, start_req_body(b"x")), [])
        self.assertEqual(self.b.join().slot, 0)
        self.assertEqual(self.b.send(b, START_REQ, start_req_body(b"x")), [])   # 0 leads again

    def test_lobby_repeats_with_rising_seq(self):
        p = self.b.join()
        lobbies = of_type(self.b.run(3, [p]), LOBBY)
        self.assertIn(len(lobbies), range(11, 14))
        seqs = [x.seq for x in lobbies]
        self.assertEqual(seqs, sorted(set(seqs)))

    def test_seq_does_not_restart_when_the_server_empties(self):
        p = self.b.join()
        last = of_type(self.b.run(1, [p]), LOBBY)[-1].seq
        self.b.send(p, BYE, b"\0")
        p = self.b.knock()
        self.assertGreater(only(self.b.send(p, PING, bytes(4)), LOBBY).seq, last)

    def test_ping_both_ways(self):
        p = self.b.join()
        self.assertEqual(only(self.b.send(p, PING, b"abcd"), PONG).body, b"abcd")
        self.assertEqual(self.b.send(p, PONG, b"abcd"), [])
        self.assertIn(len(of_type(self.b.run(5, [p]), PING)), (5, 6))

    def test_timeout_is_five_seconds(self):
        self.b.join()
        self.b.tick(4.99)
        self.assertFalse(self.b.relay.empty)
        self.b.tick(0.01)
        self.assertTrue(self.b.relay.empty)
        self.assertEqual(self.logged("nothing heard"), 1)

    def test_empty_server_forgets_the_hashes(self):
        p = self.b.join(rom=bytes(20), build=bytes(16))
        self.refused(2, hello(9))
        self.b.send(p, BYE, b"\0")
        self.assertEqual(self.b.join().slot, 0)
        self.refused(2, hello(9, rom=bytes(20)))

    def test_old_token_is_useless_after_leaving(self):
        p = self.b.join()
        self.b.send(p, BYE, b"\0")
        q = self.b.join()
        self.assertEqual(p.slot, q.slot)
        self.assertEqual(self.b.send(p, BYE, b"\0"), [])
        self.assertFalse(self.b.relay.empty)

    def test_tokens_are_never_zero_or_shared(self):
        values = [bytes(8), b"A" * 8, b"A" * 8, bytes(8), b"B" * 8]
        relay = ks.Relay(lambda d, a: None, lambda n: values.pop(0))
        relay.handle(hello(1), ("1.1.1.1", 1), 0)
        relay.handle(hello(2), ("1.1.1.2", 1), 0)
        self.assertEqual([c.token for c in relay.joining.values()], [b"A" * 8, b"B" * 8])

    def test_default_randomness_is_the_secure_one(self):
        import secrets
        self.assertIs(ks.Relay(None).rand, secrets.token_bytes)



class Latency(Case):
    """LOBBY tells everybody's round trip to the server. For display only."""
    UNKNOWN = 0xFFFF

    def play(self, players, ways, seconds):
        """Every PING is answered after that player's delay. Returns everything sent."""
        waiting, out = [], []
        for _ in range(round(seconds * 200)):
            self.b.now += .005
            now = self.b.now
            for item in [w for w in waiting if w[0] <= now]:
                waiting.remove(item)
                _, p, body = item
                out += self.b.send(p, PONG, body)
            for packet, addr in self.b.tick():
                out.append((packet, addr))
                for p, way in zip(players, ways):
                    if packet.type == PING and addr == p.addr:
                        waiting.append((now + way, p, packet.body))
        return out

    def assert_pings(self, out, players, expected):
        for p in players:
            lobby = of_type(out, LOBBY, p.addr)[-1]
            for ping, value in zip(lobby.pings, expected + [self.UNKNOWN] * 4):
                self.assertLessEqual(abs(ping - value), 6, lobby.pings)

    def test_everybody_gets_all_values_in_the_lobby_and_in_the_game(self):
        for ways in ([.03, .28], [.0, .14, .045, .4]):
            self.b = Bench()
            players = [self.b.join() for _ in ways]
            expected = [round(1000 * w) for w in ways]
            self.assert_pings(self.play(players, ways, 2), players, expected)
            self.b = Bench()
            players, start = self.b.begin(len(ways))
            out = self.play(players, ways, 2)
            self.assertEqual(of_type(out, LOBBY)[-1].state, 2)
            self.assert_pings(out, players, expected)

    def test_unknown_until_measured_and_after_leaving(self):
        out = self.b.send(self.b.knock(), PING, bytes(4))
        self.assertEqual(only(out, LOBBY).pings, (self.UNKNOWN,) * 4)
        b = self.b.join()
        self.assert_pings(self.play([b], [.05], 1), [b], [self.UNKNOWN, 50])
        self.b.send(b, BYE, b"\0")
        c = self.b.knock()
        self.assertEqual(c.slot, 1)
        self.assertEqual(only(self.b.send(c, PING, bytes(4)), LOBBY, c.addr).pings,
                         (self.UNKNOWN,) * 4)

    def test_the_first_ping_comes_at_once_and_then_one_a_second(self):
        a = self.b.join()
        self.assertEqual(len(of_type(self.b.tick(.01), PING, a.addr)), 1)
        self.assertEqual(len(of_type(self.b.run(4.5, [a]), PING)), 4)

    def test_only_stamps_that_were_sent_count_and_only_once(self):
        a, b = self.b.join(), self.b.join()
        out = self.b.tick(.01)
        first = only(out, PING, a.addr).body
        others = only(out, PING, b.addr).body
        self.assertNotEqual(first, others)
        self.b.now += .1
        clock = [struct.pack("<I", (round(self.b.now * 1000) - i) & 0xFFFFFFFF) for i in range(200)]
        for stamp in [others, bytes(4), b"\xff" * 4] + clock:
            self.b.send(a, PONG, stamp)
        self.assertEqual(of_type(self.b.tick(.3), LOBBY, a.addr)[-1].pings[0], self.UNKNOWN)
        self.b.send(a, PONG, first)
        self.assertEqual(of_type(self.b.tick(.3), LOBBY, a.addr)[-1].pings[0], 400)
        for _ in range(20):
            self.b.send(a, PONG, first)
        self.assertEqual(of_type(self.b.tick(.3), LOBBY, a.addr)[-1].pings[0], 400)

    def test_late_answers(self):
        a = self.b.join()
        stamp = only(self.b.tick(.01), PING).body
        self.b.run(12.2, [a])            # longer than the timeout
        self.b.send(a, PONG, stamp)
        self.assertEqual(of_type(self.b.tick(.3), LOBBY)[-1].pings[0], self.UNKNOWN)
        stamp = only(self.b.run(1, [a]), PING).body
        sent = self.b.now
        self.b.run(3, [a])              # slow, but others came since
        self.b.send(a, PONG, stamp)
        ping = of_type(self.b.tick(.3), LOBBY)[-1].pings[0]
        self.assertTrue(3000 <= ping <= 4000, ping)

    def test_the_value_is_smooth(self):
        a = self.b.join()
        self.assert_pings(self.play([a], [.1], 3), [a], [100])
        ping = of_type(self.play([a], [.3], 1.3), LOBBY)[-1].pings[0]
        self.assertTrue(140 <= ping <= 160, ping)
        self.assertTrue(280 <= of_type(self.play([a], [.3], 12), LOBBY)[-1].pings[0] <= 306)

    def test_no_packet_more_and_inputs_as_they_are(self):
        (a, b), start = self.b.begin()
        body = input_body(start.game_id, 0, [1, 2])
        out = self.b.send(a, INPUT, body)
        self.assertEqual([(p.type, p.body, to) for p, to in out], [(INPUT, body, b.addr)])
        self.b.send(b, INPUT, input_body(start.game_id, 0, [1, 2], ack=(2, 0, 0, 0)))
        self.b.send(a, INPUT, input_body(start.game_id, 0, [1, 2], ack=(0, 2, 0, 0)))
        out = self.play([a, b], [.05, .05], 4)
        self.assertEqual({p.type for p, _ in out}, {LOBBY, PING})
        self.assertLessEqual(len(of_type(out, LOBBY, a.addr)), 16)
        self.assertLessEqual(len(of_type(out, PING, a.addr)), 5)


class Rebinding(Case):
    NEW = ("198.51.100.7", 4242)

    def answer(self, player, probe, addr=NEW):
        return self.b.raw(pack(PONG, player.slot, player.token, probe.body), addr)

    def test_player_moves_once_the_new_address_has_answered(self):
        (a, b), start = self.b.begin()
        body = input_body(start.game_id, 0, [1])
        out = self.b.raw(pack(INPUT, 1, b.token, body), self.NEW)
        self.assertEqual(only(out, INPUT, a.addr).keys, (1,))       # forwarded without delay
        probe = only(out, PING, self.NEW)
        self.assertEqual(probe.token, b.token)
        out = self.b.play(a, start.game_id, 0, [1])
        self.assertEqual([to for _, to in out], [b.addr])           # still the old one
        self.answer(b, probe)
        out = self.b.play(a, start.game_id, 1, [1])
        self.assertEqual([to for _, to in out], [self.NEW])
        self.assertEqual(self.b.relay.slots[1].probes, {})
        self.assertEqual(of_type(self.b.run(1, [a]), PING, b.addr), [])

    def test_only_the_right_stamp_from_the_right_place_counts(self):
        (a, b), start = self.b.begin()
        ping = pack(PING, 1, b.token, bytes(4))
        probe = only(self.b.raw(ping, self.NEW), PING)
        self.assertNotEqual(probe.body, only(self.b.raw(ping, STRANGER), PING).body)
        wrong = bytes((probe.body[0] ^ 1,)) + probe.body[1:]
        self.b.raw(pack(PONG, 1, b.token, wrong), self.NEW)
        self.b.raw(pack(PING, 1, b.token, probe.body), self.NEW)
        self.answer(b, probe, STRANGER)
        self.answer(b, probe, b.addr)
        self.answer(a, probe)                                       # another player's token
        self.assertEqual(self.b.relay.slots[1].addr, b.addr)
        self.answer(b, probe)                                       # late, but right
        self.assertEqual(self.b.relay.slots[1].addr, self.NEW)

    def test_probes_are_few_and_repeated(self):
        a = self.b.join()
        out = self.b.raw(pack(PING, 0, a.token, bytes(4)), self.NEW)
        for i in range(400):
            out += self.b.tick(0.01)
        self.assertEqual(len({p.body for p in of_type(out, PING, self.NEW)}), 1)
        self.assertEqual(len(of_type(out, PING, self.NEW)), 3)
        self.assertEqual({p.type for p, to in out if to == self.NEW}, {PING})
        for i in range(200):                                        # as fast as in a game
            self.b.raw(pack(PING, 0, a.token, bytes(4)), self.NEW)
            out += self.b.tick(0.01)
        self.assertLess(len(of_type(out, PING, self.NEW)), 3 + 22)
        for i in range(1000):                                       # many forged addresses
            self.b.raw(pack(PING, 0, a.token, bytes(4)), ("198.51.100.7", i))
        self.assertLessEqual(len(self.b.relay.slots[0].probes), 4)

    def test_a_late_packet_from_the_old_address_changes_nothing(self):
        a = self.b.join()
        self.answer(a, only(self.b.raw(pack(PING, 0, a.token, bytes(4)), self.NEW), PING))
        self.assertEqual(self.b.relay.slots[0].addr, self.NEW)
        self.b.send(a, PING, bytes(4))
        self.assertEqual(self.b.relay.slots[0].addr, self.NEW)

    def test_packets_from_the_new_address_keep_the_player_alive(self):
        (a, b), start = self.b.begin()
        for _ in range(20):
            self.b.raw(pack(PING, 1, b.token, bytes(4)), self.NEW)
            self.b.run(0.5, [a])
        self.assertEqual(len(self.b.relay.clients), 2)

    def test_new_address_after_a_long_silence(self):
        """A console opens a new socket when it hears nothing. The slot goes to nobody else."""
        (a, b), start = self.b.begin()
        for first in range(0, 100, 10):
            self.b.play_all((a, b), start.game_id, first, range(first, first + 10))
        self.b.run(11, [a])
        for token in (a.token, b.token ^ 1, 1):
            self.b.raw(pack(PING, 1, token, bytes(4)), STRANGER)
        self.assertEqual(self.b.relay.slots[1].addr, b.addr)
        out = self.b.raw(pack(PING, 1, b.token, bytes(4)), self.NEW)
        # Even with the token it has to answer from there first.
        self.assertEqual(self.b.relay.slots[1].addr, b.addr)
        probe = of_type(out + self.b.run(.1, [a]), PING, self.NEW)[0]
        self.b.raw(pack(PONG, 1, b.token, probe.body), STRANGER)
        self.assertEqual(self.b.relay.slots[1].addr, b.addr)
        self.b.raw(pack(PONG, 1, b.token, probe.body), self.NEW)
        self.assertEqual(self.b.relay.slots[1].addr, self.NEW)
        self.assertEqual(len(self.b.relay.clients), 2)

    def test_spoofed_token_moves_nobody_and_drops_nobody(self):
        players, start = self.b.begin()
        for kind, body in ((BYE, b"\0"), (PING, bytes(4)),
                           (INPUT, input_body(start.game_id, 0, [1]))):
            for token in (0, 1, players[0].token, players[1].token ^ 1 << 40):
                out = self.b.raw(pack(kind, 1, token, body), STRANGER)
                self.assertEqual({(p.type, p.reason, to) for p, to in out},
                                 set() if kind == BYE or not token else {(BYE, 5, STRANGER)})
        self.assertEqual(self.b.relay.slots[1].addr, players[1].addr)
        self.assertEqual(self.b.relay.slots[1].next_frame, 0)


class SaveTransfer(Case):
    def setUp(self):
        super().setUp()
        self.save = bytes(range(256)) * 10 + b"end"         # 3 chunks, the last one short
        self.crc = zlib.crc32(self.save)

    def request(self, count=2):
        players = [self.b.join() for _ in range(count)]
        out = self.b.send(players[0], START_REQ, start_req_body(self.save))
        self.assertEqual({p.state for p in of_type(out, LOBBY)}, {1})
        return players

    def upload(self, leader, order=(0, 1, 2)):
        for i in order:
            out = self.b.send(leader, SAVE_CHUNK, chunk_body(self.save, i))
        return out

    def test_start_req_rules(self):
        a = self.b.join()
        self.assertEqual(self.b.send(a, START_REQ, start_req_body(self.save)), [])  # alone
        b = self.b.join()
        self.assertEqual(self.b.send(b, START_REQ, start_req_body(self.save)), [])  # not leader
        for n in (0, 131073, 0xFFFFFFFF):
            self.assertEqual(self.b.send(a, START_REQ, struct.pack("<II", n, 1)), [])
        self.assertEqual(self.b.relay.state, 0)
        self.assertTrue(self.b.send(a, START_REQ, struct.pack("<II", 131072, 1)))
        self.assertEqual(self.b.send(a, START_REQ, struct.pack("<II", 5, 5)), [])   # already on
        self.assertEqual(self.b.relay.save_len, 131072)

    def test_acks_report_what_the_server_holds(self):
        a, _ = self.request()
        held = 0
        for i in (2, 0, 0, 1):
            ack = only(self.b.send(a, SAVE_CHUNK, chunk_body(self.save, i)), SAVE_ACK)
            held |= 1 << i
            self.assertEqual((ack.crc, ack.held), (self.crc, held))
        # A repeat after the server has everything is still answered.
        self.assertEqual(only(self.upload(a, [1]), SAVE_ACK).held, 7)

    def test_bad_chunks_are_ignored(self):
        a, b = self.request()
        good = chunk_body(self.save, 0)
        crc, size, data = self.crc, len(self.save), self.save[:1024]
        for body in (
                struct.pack("<IIHHH", crc ^ 1, size, 0, 3, 1024) + data,
                struct.pack("<IIHHH", crc, size + 1, 0, 3, 1024) + data,
                struct.pack("<IIHHH", crc, size, 3, 3, 1024) + data,
                struct.pack("<IIHHH", crc, size, 0, 4, 1024) + data,
                struct.pack("<IIHHH", crc, size, 0, 3, 1023) + data[:-1],
                struct.pack("<IIHHH", crc, size, 2, 3, 1024) + data,
                struct.pack("<IIHHH", crc, size, 0, 3, 1023) + data,
                struct.pack("<IIHHH", crc, size, 0, 3, 0),
                good[:13], b""):
            self.assertEqual(self.b.send(a, SAVE_CHUNK, body), [])
        self.assertEqual(self.b.send(b, SAVE_CHUNK, good), [])      # not the leader
        self.assertEqual(self.b.relay.missing, 3)

    def test_wrong_crc_returns_to_the_lobby(self):
        a, b = self.b.join(), self.b.join()
        self.b.send(a, START_REQ, struct.pack("<II", 3, 12345))
        out = self.b.send(a, SAVE_CHUNK, struct.pack("<IIHHH", 12345, 3, 0, 1, 3) + b"abc")
        self.assertEqual(only(out, LOBBY, b.addr).state, 0)
        self.assertEqual(self.logged("damaged"), 1)
        self.assertTrue(self.b.send(a, START_REQ, start_req_body(self.save)))   # can try again

    def test_full_transfer_with_resends(self):
        a, b, c = self.request(3)
        self.assertEqual(of_type(self.b.run(0.3, [a, b, c]), SAVE_CHUNK), [])
        lobby = of_type(self.upload(a), LOBBY)[0]
        self.assertEqual(lobby.loaded, 0b001)
        out = self.b.run(0.2, [a, b, c])
        for p in (b, c):
            got = of_type(out, SAVE_CHUNK, p.addr)
            self.assertEqual([x.index for x in got], [0, 1, 2])
            self.assertEqual(b"".join(x.data for x in got), self.save)
            self.assertEqual({(x.crc, x.save_len, x.count) for x in got}, {(self.crc, 2563, 3)})
            self.assertEqual({x.token for x in got}, {p.token})
        self.assertEqual(of_type(out, SAVE_CHUNK, a.addr), [])
        # Player b holds chunk 1 only; the other two come again, and only those.
        self.b.send(b, SAVE_ACK, save_ack_body(self.crc, 0b010))
        self.b.send(b, SAVE_ACK, save_ack_body(self.crc ^ 1, 0b111))        # wrong save
        out = self.b.run(0.6, [a, b, c])
        self.assertEqual({x.index for x in of_type(out, SAVE_CHUNK, b.addr)}, {0, 2})
        # An older ack arriving late takes nothing back.
        self.b.send(b, SAVE_ACK, save_ack_body(self.crc, 0b101))
        out = self.b.send(b, SAVE_ACK, save_ack_body(self.crc, 0))
        self.assertTrue(self.b.relay.slots[1].loaded)
        self.assertEqual(self.b.relay.state, 1)
        out = self.b.send(c, SAVE_ACK, save_ack_body(self.crc, (1 << 128) - 1))  # extra bits
        self.assertEqual(len(of_type(out, START)), 3)
        self.assertEqual(only(out, LOBBY, a.addr).state, 2)

    def test_ack_before_the_server_has_the_save_counts_for_nothing(self):
        a, b = self.request()
        self.assertEqual(self.b.send(b, SAVE_ACK, save_ack_body(self.crc, 7)), [])
        self.assertEqual(self.b.relay.state, 1)

    def test_largest_save(self):
        self.save = bytes(131072)
        self.crc = zlib.crc32(self.save)
        a, b = self.request()
        self.assertEqual(only(self.upload(a, range(128)), SAVE_ACK).held, (1 << 128) - 1)
        got = of_type(self.b.run(1.4, [a, b]), SAVE_CHUNK, b.addr)
        self.assertEqual({x.index for x in got}, set(range(128)))
        out = self.b.send(b, SAVE_ACK, save_ack_body(self.crc, (1 << 128) - 1))
        self.assertEqual(len(of_type(out, START)), 2)
        self.assertEqual(self.b.relay.chunks, [])       # memory is given back

    def test_one_byte_save(self):
        self.save = b"x"
        a, b = self.request()
        self.assertEqual(only(self.upload(a, [0]), SAVE_ACK).held, 1)

    def test_losing_a_player_with_two_left_continues(self):
        a, b, c = self.request(3)
        self.upload(a)
        self.b.send(b, SAVE_ACK, save_ack_body(self.crc, 7))
        out = self.b.send(c, BYE, b"\0")                # c was the only one still missing it
        self.assertEqual(only(out, START, a.addr).mask, 0b011)
        self.assertEqual(of_type(out, DROP), [])

    def test_losing_a_player_with_one_left_returns_to_the_lobby(self):
        a, b = self.request()
        self.upload(a)
        self.b.run(11.9, [a])
        out = self.b.run(0.2, [a])
        self.assertEqual(of_type(out, LOBBY, a.addr)[-1].state, 0)
        self.assertEqual(self.b.relay.chunks, [])
        self.assertFalse(self.b.relay.slots[0].loaded)
        self.assertEqual(self.b.join().slot, 1)         # joining is open again

    def test_leader_lost_during_upload_returns_to_the_lobby(self):
        a, b, c = self.request(3)
        self.upload(a, [0, 1])
        lobby = only(self.b.send(a, BYE, b"\0"), LOBBY, b.addr)
        self.assertEqual((lobby.state, lobby.leader), (0, 1))
        self.assertTrue(self.b.send(b, START_REQ, start_req_body(b"other save")))

    def test_leader_lost_after_upload_continues(self):
        a, b, c = self.request(3)
        self.upload(a)
        lobby = only(self.b.send(a, BYE, b"\0"), LOBBY, b.addr)
        self.assertEqual((lobby.state, lobby.leader), (1, 1))
        self.b.send(b, SAVE_ACK, save_ack_body(self.crc, 7))
        out = self.b.send(c, SAVE_ACK, save_ack_body(self.crc, 7))
        self.assertEqual(only(out, START, c.addr).mask, 0b110)

    def test_receiver_without_progress_is_removed(self):
        a, b, c = self.request(3)
        self.upload(a)
        self.b.send(c, SAVE_ACK, save_ack_body(self.crc, 7))
        self.b.run(5, [a, b, c])
        self.b.send(b, SAVE_ACK, save_ack_body(self.crc, 1))
        for _ in range(49):                             # alive, but always the same ack
            out = self.b.run(0.5, [a, b, c])
            self.b.send(b, SAVE_ACK, save_ack_body(self.crc, 1))
            self.assertEqual(of_type(out, BYE), [])
        self.assertEqual(self.b.relay.state, 1)
        out = self.b.run(0.6, [a, b, c])
        self.assertEqual([p.reason for p in of_type(out, BYE, b.addr)], [3, 3, 3])
        self.assertEqual(of_type(out, START, a.addr)[0].mask, 0b101)
        self.assertEqual(self.logged("no progress with the save"), 1)

    def test_slow_receiver_with_progress_is_kept(self):
        a, b = self.request()
        self.upload(a)
        for held in (1, 3):
            out = self.b.run(14.9, [a, b])
            self.assertEqual(of_type(out, BYE), [])
            self.b.send(b, SAVE_ACK, save_ack_body(self.crc, held))
        self.b.run(14.9, [a, b])
        out = self.b.send(b, SAVE_ACK, save_ack_body(self.crc, 7))
        self.assertEqual(len(of_type(out, START)), 2)
        self.assertEqual(of_type(self.b.run(20, [a, b]), BYE), [])      # not during the game

    def test_receivers_are_not_blamed_for_a_slow_upload(self):
        a, b = self.request()
        for i in range(3):
            self.assertEqual(of_type(self.b.run(24.9, [a, b]), BYE), [])
            self.upload(a, [i])
        self.assertEqual(of_type(self.b.run(24.9, [a, b]), BYE), [])
        out = self.b.run(0.2, [a, b])                       # now they are
        self.assertEqual((len(of_type(out, BYE, a.addr)), len(of_type(out, BYE, b.addr))), (0, 3))

    def test_leader_that_uploads_nothing_new_is_removed(self):
        a, b, c = self.request(3)
        for _ in range(49):
            self.upload(a, [0])                         # the same chunk over and over
            self.assertEqual(of_type(self.b.run(0.5, [a, b, c]), BYE), [])
        out = self.b.run(1, [a, b, c])
        self.assertEqual([p.reason for p in of_type(out, BYE, a.addr)], [3, 3, 3])
        self.assertEqual((self.b.relay.state, self.b.relay.leader().slot), (0, 1))
        self.assertTrue(self.b.send(b, START_REQ, start_req_body(self.save)))

    def test_everyone_stalled_empties_the_server(self):
        a, b = self.request()
        self.upload(a)
        self.b.send(a, BYE, b"\0")                      # one left: back to the lobby
        self.assertEqual(of_type(self.b.run(30, [b]), BYE), [])         # which has no limit
        c = self.b.join()
        self.b.send(c, START_REQ, start_req_body(self.save))
        self.upload(c)
        out = self.b.run(25.2, [b, c])
        self.assertEqual(len(of_type(out, BYE, b.addr)), 3)
        self.assertEqual((self.b.relay.state, len(self.b.relay.clients)), (0, 1))

    def test_empty_ack_sends_everything_again(self):
        a, b = self.request()
        self.upload(a)
        self.b.run(0.1, [a, b])
        self.b.send(b, SAVE_ACK, save_ack_body(self.crc, 0b011))
        self.b.send(b, SAVE_ACK, save_ack_body(self.crc, 0))
        out = self.b.run(0.1, [a, b])
        self.assertEqual([x.index for x in of_type(out, SAVE_CHUNK, b.addr)], [0, 1, 2])
        # Starting over again and again is not progress.
        for _ in range(49):
            self.b.send(b, SAVE_ACK, save_ack_body(self.crc, 0b011))
            self.b.send(b, SAVE_ACK, save_ack_body(self.crc, 0))
            self.b.run(0.5, [a, b])
        self.assertEqual(len(of_type(self.b.run(1, [a, b]), BYE, b.addr)), 3)


class Starting(Case):
    def test_start_repeats_until_acked_or_first_input(self):
        (a, b, c), start = self.b.begin(3)
        self.assertEqual(start.mask, 0b111)
        self.assertEqual(start.crc, zlib.crc32(b"save" * 700))
        self.assertNotEqual(start.game_id, 0)
        out = self.b.run(1, [a, b, c])
        for p in (a, b, c):
            again = of_type(out, START, p.addr)
            self.assertIn(len(again), range(9, 12))
            self.assertEqual({x.body for x in again}, {start.body})
        self.b.send(a, START_ACK, struct.pack("<I", start.game_id))
        self.b.send(b, START_ACK, struct.pack("<I", start.game_id ^ 1))     # wrong game
        self.b.play(c, start.game_id, 0, [0])
        out = self.b.run(0.5, [a, b, c])
        self.assertEqual([len(of_type(out, START, p.addr)) > 0 for p in (a, b, c)],
                         [False, True, False])

    def test_start_tells_everyones_rollback_limit(self):
        a, b, c = (self.b.join(max_rollback=n) for n in (12, 4, 9))
        self.b.send(b, BYE, b"\0")
        self.b.send(a, START_REQ, start_req_body(b"x"))
        self.b.send(a, SAVE_CHUNK, chunk_body(b"x", 0))
        out = self.b.send(c, SAVE_ACK, save_ack_body(zlib.crc32(b"x"), 1))
        for p in (a, c):
            self.assertEqual(only(out, START, p.addr).limits, [12, 0, 9, 0])

    def test_save_messages_during_the_game_are_ignored(self):
        (a, b), _ = self.b.begin()
        self.assertEqual(self.b.send(a, SAVE_CHUNK, chunk_body(b"save" * 700, 0)), [])
        self.assertEqual(self.b.send(b, SAVE_ACK, save_ack_body(1, 7)), [])
        self.assertEqual(self.b.send(a, START_REQ, start_req_body(b"x")), [])
        self.assertEqual(self.b.relay.state, 2)


class Playing(Case):
    def setUp(self):
        super().setUp()
        self.players, self.start = self.b.begin(4)
        self.id = self.start.game_id

    def test_forwarded_at_once_with_each_recipients_token(self):
        body = input_body(self.id, 0, [1, 0x3FF], ack=(9, 8, 7, 6), advantage=-3)
        out = self.b.send(self.players[2], INPUT, body)
        self.assertEqual(len(out), 3)
        for i in (0, 1, 3):
            p = only(out, INPUT, self.players[i].addr)
            self.assertEqual((p.slot, p.token, p.body), (2, self.players[i].token, body))

    def test_repeats_are_forwarded_and_extended(self):
        a = self.players[0]
        for first, keys in ((0, [1, 2]), (0, [1, 2]), (1, [2, 3, 4]), (4, [5]), (2, [3])):
            self.assertEqual(len(self.b.play(a, self.id, first, keys)), 3)
        self.assertEqual(self.b.relay.slots[0].next_frame, 5)

    def refused(self, body):
        c = self.b.relay.slots[0]
        before = bytes(c.keys), c.next_frame
        self.assertEqual(self.b.send(self.players[0], INPUT, body), [])
        self.assertEqual((bytes(c.keys), c.next_frame), before)

    def test_input_rules(self):
        self.b.play(self.players[0], self.id, 0, [1, 2, 3])
        for first, count in ((0, 32), (32, 3)):
            self.b.play_all(self.players[1:], self.id, first, [0] * count)
        self.refused(input_body(self.id, 1, [2, 9]))                # contradicts frame 2
        self.refused(input_body(self.id, 0, [9, 2, 3, 4]))          # contradicts, then extends
        self.refused(input_body(self.id, 4, [5]))                   # gap
        self.refused(input_body(self.id, 0xFFFFFFFF, [5]))
        self.refused(input_body(self.id ^ 1, 3, [4]))               # other game
        self.refused(input_body(self.id, 3, []))
        self.refused(input_body(self.id, 0, [1, 2, 3] + [0] * 62))
        self.refused(input_body(self.id, 3, [0x400]))
        self.refused(input_body(self.id, 3, [0, 0x8000]))
        self.refused(input_body(self.id, 3, [4]) + b"\0")
        self.refused(input_body(self.id, 3, [4, 5])[:-2])
        self.assertEqual(len(self.b.play(self.players[0], self.id, 0, [1, 2, 3] + [0] * 61)), 3)

    def test_nobody_may_run_far_ahead_of_the_others(self):
        a, b, c, d = self.players
        limit = ks.MAX_AHEAD
        self.assertEqual(len(self.b.play(a, self.id, 0, [1] * limit)), 3)
        self.refused(input_body(self.id, limit, [1]))
        self.refused(input_body(self.id, 0, [1] * (limit + 1)))
        self.assertEqual(len(self.b.play(a, self.id, 0, [1] * limit)), 3)      # a repeat
        for p in (b, c):
            self.b.play(p, self.id, 0, [1] * 10)
        self.refused(input_body(self.id, limit, [1]))                   # d has sent nothing
        self.b.play(d, self.id, 0, [1])
        self.assertEqual(len(self.b.play(a, self.id, limit, [1])), 3)
        self.refused(input_body(self.id, limit + 1, [1]))
        self.b.send(d, BYE, b"\0")                                      # no longer waited for
        self.assertEqual(len(self.b.play(a, self.id, limit + 1, [1] * 9)), 2)
        self.refused(input_body(self.id, limit + 10, [1]))

    def test_the_last_player_has_no_limit(self):
        for p in self.players[1:]:
            self.b.send(p, BYE, b"\0")
        for first in range(0, 640, 64):
            self.b.play(self.players[0], self.id, first, [1] * 64)
        self.assertEqual(self.b.relay.slots[0].next_frame, 640)

    def test_input_outside_a_game_is_ignored(self):
        b = Bench()
        p, _ = b.join(), b.join()
        self.assertEqual(b.play(p, 0, 0, [1]), [])

    def test_history_is_bounded_and_older_repeats_are_dropped(self):
        a, c = self.players[0], self.b.relay.slots[0]
        for first in range(0, 64 * 200, 32):
            self.b.play_all(self.players, self.id, first, [first // 64] * 32)
            self.assertLessEqual(len(c.keys), 2 * (4 * ks.KEEP_FRAMES))
        self.assertEqual(c.base + len(c.keys) // 2, c.next_frame)
        last = c.next_frame - ks.KEEP_FRAMES
        self.assertEqual(len(self.b.play(a, self.id, last, [last // 64] * 64)), 3)
        self.refused(input_body(self.id, 0, [0]))
        self.refused(input_body(self.id, last, [1]))

    def test_repeat_older_than_the_history_is_dropped_even_if_it_looks_right(self):
        for first in range(0, 64 * 200, 32):
            self.b.play_all(self.players, self.id, first, [5] * 32)
        base = self.b.relay.slots[0].base
        for first in (0, base - 65, base - 1):
            self.refused(input_body(self.id, first, [5] * 64))
        self.assertEqual(len(self.b.play(self.players[0], self.id, base, [5] * 64)), 3)

    def test_frame_number_cannot_wrap(self):
        for c in self.b.relay.clients:
            c.next_frame = c.base = 0xFFFFFFFE
        self.refused(input_body(self.id, 0xFFFFFFFE, [1, 2]))
        self.assertEqual(len(self.b.play(self.players[0], self.id, 0xFFFFFFFE, [1])), 3)


class Leaving(Case):
    def drop_of(self, out, player):
        return only(out, DROP, player.addr)

    def test_bye_sends_drop_until_acked(self):
        (a, b, c), start = self.b.begin(3)
        for first in range(0, 100, 10):
            self.b.play_all((a, b, c), start.game_id, first, range(first, first + 10))
        out = self.b.send(a, BYE, b"\0")
        for p in (b, c):
            d = self.drop_of(out, p)
            self.assertEqual((d.game_id, d.cpu_frame, d.first, d.dropped, d.keys),
                             (start.game_id, 100, 36, 0, tuple(range(36, 100))))
        self.assertEqual(only(out, LOBBY, b.addr).present, 0b110)
        self.assertEqual([p.type for p, _ in self.b.play(a, start.game_id, 100, [1])], [BYE])  # too late
        for p, body in ((b, struct.pack("<IB", start.game_id, 0)),
                        (c, struct.pack("<IB", start.game_id ^ 1, 0)),
                        (c, struct.pack("<IB", start.game_id, 1)),
                        (c, struct.pack("<IB", start.game_id, 255))):
            self.b.send(p, DROP_ACK, body)
        out = self.b.run(1, [b, c])
        self.assertEqual(of_type(out, DROP, b.addr), [])
        self.assertIn(len(of_type(out, DROP, c.addr)), range(9, 12))
        self.b.send(c, DROP_ACK, struct.pack("<IB", start.game_id, 0))
        self.assertEqual(of_type(self.b.run(0.5, [b, c]), DROP), [])
        self.assertEqual(self.b.relay.drops, {})

    def test_drop_before_any_input(self):
        (a, b), start = self.b.begin()
        d = self.drop_of(self.b.send(b, BYE, b"\0"), a)
        self.assertEqual((d.cpu_frame, d.first, d.dropped, d.keys), (0, 0, 1, ()))
        # START still repeats, and still names both players.
        self.assertEqual(of_type(self.b.run(0.2, [a]), START)[0].mask, 0b11)

    def test_drop_with_few_inputs(self):
        (a, b), start = self.b.begin()
        self.b.play(b, start.game_id, 0, [7, 8, 9])
        d = self.drop_of(self.b.send(b, BYE, b"\0"), a)
        self.assertEqual((d.cpu_frame, d.first, d.keys), (3, 0, (7, 8, 9)))

    def test_drop_after_history_was_trimmed(self):
        (a, b), start = self.b.begin()
        for first in range(0, 64 * 100, 32):
            self.b.play_all((a, b), start.game_id, first, [first // 64] * 32)
        d = self.drop_of(self.b.send(b, BYE, b"\0"), a)
        self.assertEqual((d.cpu_frame, d.first, d.keys), (6400, 6336, (99,) * 64))

    def test_timeout_drops_and_the_last_player_plays_on(self):
        (a, b), start = self.b.begin()
        self.b.play(b, start.game_id, 0, [5])
        self.b.run(11.9, [a])
        d = of_type(self.b.run(0.3, [a]), DROP, a.addr)[0]
        self.assertEqual((d.cpu_frame, d.keys), (1, (5,)))
        self.assertEqual(self.b.relay.state, 2)
        self.assertEqual(self.b.play(a, start.game_id, 0, [1]), [])
        self.assertEqual(self.b.relay.slots[0].next_frame, 1)

    def test_two_leave_and_neither_is_waited_for(self):
        (a, b, c), start = self.b.begin(3)
        self.b.send(b, BYE, b"\0")
        out = self.b.send(c, BYE, b"\0")
        self.assertEqual(self.drop_of(out, a).dropped, 2)
        self.assertEqual({p.dropped for p in of_type(self.b.run(0.2, [a]), DROP)}, {1, 2})
        for slot in (1, 2):
            self.b.send(a, DROP_ACK, struct.pack("<IB", start.game_id, slot))
        self.assertEqual(self.b.relay.drops, {})

    def test_everyone_times_out_at_once(self):
        self.b.begin(4)
        self.b.tick(12)
        self.assertTrue(self.b.relay.empty)
        self.assertEqual((self.b.relay.state, self.b.relay.rom), (0, None))
        self.b.run(0.1)
        self.assertEqual(self.b.tick(1), [])

    def test_silence_in_the_lobby_and_in_the_game(self):
        """In the lobby a vanished player must not delay the start. Later it would lose its game."""
        a, b = self.b.join(), self.b.join()
        self.assertEqual(of_type(self.b.run(4.9, [a]), BYE), [])
        self.assertEqual([p.reason for p in of_type(self.b.run(.2, [a]), BYE, b.addr)], [1, 1, 1])
        self.b = Bench()
        (a, b), start = self.b.begin()
        self.assertEqual(of_type(self.b.run(11.9, [a]), BYE), [])
        self.assertEqual([p.reason for p in of_type(self.b.run(.2, [a]), BYE, b.addr)], [1, 1, 1])

    def test_silence_that_began_before_the_start(self):
        """Who vanished in the lobby holds up the save for 5 s, not for 12."""
        a, b, c = self.b.join(), self.b.join(), self.b.join()
        self.b.run(2, [a, c])                           # nothing from b any more
        save = bytes(2000)
        self.b.send(a, START_REQ, start_req_body(save))
        for i in range(2):
            self.b.send(a, SAVE_CHUNK, chunk_body(save, i))
        self.assertEqual(self.b.relay.state, 1)
        self.assertEqual(of_type(self.b.run(2.8, [a, c]), BYE), [])
        self.assertEqual(len(of_type(self.b.run(.4, [a, c]), BYE, b.addr)), 3)
        # Who was heard since then gets the long time.
        self.assertEqual(of_type(self.b.run(5.5, [a]), BYE), [])
        self.assertEqual({x.slot for x in self.b.relay.clients}, {0, 2})

    def test_eleven_seconds_away_and_a_queue_afterwards(self):
        """Nobody waits for new inputs so long that somebody who is back is dropped meanwhile."""
        (a, b), start = self.b.begin()
        for first in range(0, 100, 10):
            self.b.play_all((a, b), start.game_id, first, range(first, first + 10))
        self.b.play(a, start.game_id, 100, range(10))   # a is ahead and waits
        self.assertEqual(of_type(self.b.run(11.5, [a]), BYE), [])
        self.assertEqual(of_type(self.b.run(11.5, [a, b]), BYE), [])    # heard, but only old news
        self.b.play(b, start.game_id, 100, range(10))
        self.assertEqual(of_type(self.b.run(20, [a, b]), BYE), [])
        self.assertEqual([x.next_frame for x in self.b.relay.clients], [110, 110])

    def test_timed_out_client_is_told_three_times(self):
        (a, b), start = self.b.begin()
        self.b.run(11.9, [a])
        self.b.now += 0.2
        out = self.b.tick()
        times = [self.b.now] * len(of_type(out, BYE))
        for _ in range(50):
            got = self.b.tick(0.001)
            out += got
            times += [self.b.now] * len(of_type(got, BYE))
        self.assertEqual([round(100 * (t - times[0])) for t in times], [0, 2, 4])
        byes = of_type(out, BYE)
        self.assertEqual({(p.reason, p.token, p.slot) for p in byes}, {(1, b.token, 0xFF)})
        self.assertEqual(of_type(out, BYE, a.addr), [])
        self.assertEqual(self.b.relay.goodbyes, [])

    def test_last_client_is_told_too(self):
        p = self.b.join()
        out = self.b.tick(5)
        self.assertTrue(self.b.relay.empty)
        self.assertFalse(self.b.relay.idle)
        out += self.b.run(0.1)
        self.assertEqual([(x.type, x.token, x.reason) for x, _ in out], [(BYE, p.token, 1)] * 3)
        self.assertTrue(self.b.relay.idle)

    def test_the_others_are_told_why_a_player_is_gone(self):
        for said, told in ((0, 0), (1, 1), (2, 2), (77, 2)):
            self.b = Bench()
            (a, b, c), start = self.b.begin(3)
            out = self.b.send(b, BYE, bytes([said]))
            self.assertEqual([p.reason for p in of_type(out, DROP)], [told] * 2)
            repeat = of_type(self.b.run(0.3, [a, c]), DROP, a.addr)[0]
            self.assertEqual((repeat.dropped, repeat.reason), (1, told))
        self.b = Bench()
        (a, b, c), start = self.b.begin(3)
        out = self.b.run(12.2, [a, c])
        self.assertEqual({p.reason for p in of_type(out, DROP)}, {3})
        self.assertEqual({p.reason for p in of_type(out, BYE, b.addr)}, {1})

    def test_a_client_that_left_is_not_told_anything(self):
        a, b = self.b.join(), self.b.join()
        for reason, text in ((0, "left"), (1, "closed the game"), (2, "left because of an error"),
                             (77, "left")):
            p = self.b.join()
            out = self.b.send(p, BYE, bytes([reason])) + self.b.run(0.1, [a, b])
            self.assertEqual(of_type(out, BYE), [])
            self.assertTrue(self.b.lines[-1].endswith(") " + text))
            # The client sends BYE three times; the extra ones do nothing.
            self.assertEqual(self.b.send(p, BYE, bytes([reason])), [])

    def test_server_closing_tells_everyone_within_60_ms(self):
        players, _ = self.b.begin(4)
        self.b.sent.clear()
        begin = self.b.now

        def sleep(seconds):
            self.b.now += seconds
        ks.close(self.b.relay, lambda: self.b.now, sleep)
        self.assertLessEqual(self.b.now - begin, 0.060)
        out = [(Packet(d), a) for d, a in self.b.sent]
        self.assertEqual(len(out), 12)
        for p in players:
            self.assertEqual([(x.type, x.reason, x.token) for x, a in out if a == p.addr],
                             [(BYE, 0, p.token)] * 3)

    def test_closing_on_a_busy_computer_still_sends_every_copy(self):
        players, _ = self.b.begin(4)
        self.b.sent.clear()

        def sleep(seconds):
            self.b.now += 0.2
        ks.close(self.b.relay, lambda: self.b.now, sleep)
        for p in players:
            self.assertEqual([Packet(d).type for d, a in self.b.sent if a == p.addr], [BYE] * 3)

    def test_closing_an_empty_server_does_not_wait(self):
        ks.close(self.b.relay, lambda: self.b.now, lambda s: self.fail("waited"))

    def test_bye_in_the_lobby_sends_no_drop(self):
        a, b = self.b.join(), self.b.join()
        self.assertEqual({p.type for p, _ in self.b.send(b, BYE, b"\0")}, {LOBBY})

    def test_new_game_after_the_old_one(self):
        players, first = self.b.begin(3)
        self.b.play(players[0], first.game_id, 0, [1] * 10)
        for p in players:
            self.b.send(p, BYE, b"\0")
        self.assertEqual(self.b.tick(0.3), [])
        players, second = self.b.begin(2, save=b"another")
        self.assertNotEqual(first.game_id, second.game_id)
        self.assertEqual(second.mask, 0b11)
        self.assertEqual(self.b.play(players[0], first.game_id, 0, [1]), [])
        self.assertEqual(len(self.b.play(players[0], second.game_id, 0, [2])), 1)
        self.assertEqual(self.b.relay.drops, {})


class Desync(Case):
    def setUp(self):
        super().setUp()
        self.players, start = self.b.begin(3)
        self.id = start.game_id
        for first in range(0, 640, 32):
            self.b.play_all(self.players, self.id, first, [0] * 32)

    def report(self, player, frame, value, game_id=None):
        return self.b.send(self.players[player], CHECKSUM,
                           checksum_body(game_id or self.id, frame, value))

    def test_matching_checksums_are_quiet(self):
        for frame in (60, 120):
            for i in range(3):
                self.assertEqual(self.report(i, frame, 0xABCD), [])
        self.assertEqual(self.logged("DESYNC"), 0)
        self.assertEqual([c.checksums for c in self.b.relay.clients], [{}, {}, {}])

    def test_mismatch_is_reported_once_per_game(self):
        self.report(0, 60, 1)
        self.assertEqual(self.report(1, 60, 2 ** 64 - 1), [])       # waits for everyone
        out = self.report(2, 60, 1)
        self.assertEqual(len(out), 3)
        d = only(out, DESYNC, self.players[1].addr)
        self.assertEqual((d.game_id, d.frame, d.present, d.hashes),
                         (self.id, 60, 0b111, (1, 2 ** 64 - 1, 1, 0)))
        for i in range(3):
            self.assertEqual(self.report(i, 120, i), [])
        self.assertEqual(self.logged("DESYNC at frame 60"), 1)
        self.assertEqual(self.logged("DESYNC"), 1)

    def test_desync_is_sent_ten_times_100_ms_apart(self):
        self.report(0, 59, 1)
        self.report(1, 59, 2)
        out = self.report(2, 59, 1)
        first = self.b.now
        times = {p.addr: [0] for p in self.players}
        for _ in range(1500):
            got = self.b.tick(0.001)
            for p, addr in got:
                if p.type == DESYNC:
                    times[addr].append(round(100 * (self.b.now - first)))
            out += got
        for p in self.players:
            self.assertEqual(times[p.addr], list(range(0, 100, 10)))
            copies = of_type(out, DESYNC, p.addr)
            self.assertEqual({x.body for x in copies}, {copies[0].body})
            self.assertEqual({x.token for x in copies}, {p.token})
        self.assertIsNone(self.b.relay.desync)

    def test_lobby_goes_on_saying_it(self):
        """For a player who heard none of the ten. Not before they are out: they say more."""
        self.assertEqual({p.desync for p in of_type(self.b.run(1, self.players), LOBBY)}, {0})
        self.report(0, 59, 1)
        self.report(1, 59, 2)
        out = self.report(2, 59, 1) + self.b.run(.85, self.players)
        self.assertEqual({p.desync for p in of_type(out, LOBBY)}, {0})
        self.b.run(.2, self.players)
        out = self.b.run(5, self.players)
        self.assertGreaterEqual(len(of_type(out, LOBBY, self.players[1].addr)), 15)
        self.assertEqual({p.desync for p in of_type(out, LOBBY)}, {59})
        self.b.send(self.players[1], BYE, b"\0")               # still true for those who are left
        self.assertEqual({p.desync for p in of_type(self.b.run(1, [self.players[0], self.players[2]]), LOBBY)}, {59})
        for i in (0, 2):
            self.b.send(self.players[i], BYE, b"\0")
        a, b = self.b.join(), self.b.join()                     # the next game knows nothing of it
        self.assertEqual({p.desync for p in of_type(self.b.run(1, [a, b]), LOBBY)}, {0})

    def test_desync_repeats_end_with_the_game(self):
        for i in range(3):
            self.report(i, 59, i)
        out = self.b.send(self.players[0], BYE, b"\0") + self.b.run(0.2, self.players[1:])
        self.assertEqual(of_type(out, DESYNC, self.players[0].addr), [])
        self.assertTrue(of_type(out, DESYNC, self.players[1].addr))
        for p in self.players[1:]:
            self.b.send(p, BYE, b"\0")
        self.assertEqual(self.b.run(0.5), [])

    def test_out_of_order_frames_and_a_lost_report(self):
        for i, frame in ((0, 120), (1, 60), (1, 120), (0, 60), (2, 120)):
            self.assertEqual(self.report(i, frame, 5), [])
        self.assertEqual(len(self.report(2, 60, 6)), 3)

    def test_first_report_is_final(self):
        self.report(0, 60, 1)
        self.report(0, 60, 2)
        self.report(1, 60, 1)
        self.assertEqual(self.report(2, 60, 1), [])

    def test_other_game_and_impossible_frame_are_ignored(self):
        self.report(0, 60, 1, game_id=self.id ^ 1)
        self.report(0, 640 + 65, 1)
        self.report(0, 0xFFFFFFFF, 1)
        self.assertEqual(self.b.relay.slots[0].checksums, {})

    def test_leaver_no_longer_holds_up_the_comparison(self):
        self.report(0, 60, 1)
        self.report(1, 60, 2)
        out = self.b.send(self.players[2], BYE, b"\0")
        d = only(out, DESYNC, self.players[0].addr)
        self.assertEqual((d.present, d.hashes), (0b011, (1, 2, 0, 0)))

    def test_memory_is_bounded(self):
        for frame in range(640):
            self.report(0, frame, frame)
        self.assertEqual(len(self.b.relay.slots[0].checksums), ks.MAX_CHECKSUMS)
        self.assertIn(639, self.b.relay.slots[0].checksums)

    def test_next_game_can_report_again(self):
        for i in range(3):
            self.report(i, 60, i)
        for p in self.players:
            self.b.send(p, BYE, b"\0")
        players, start = self.b.begin(2)
        self.b.send(players[0], CHECKSUM, checksum_body(start.game_id, 0, 1))
        out = self.b.send(players[1], CHECKSUM, checksum_body(start.game_id, 0, 2))
        self.assertEqual(len(of_type(out, DESYNC)), 2)


class Logging(Case):
    def test_join_and_leave_floods_do_not_fill_the_log(self):
        for _ in range(5000):
            self.b.now += 0.001
            p = self.b.join()
            self.b.send(p, BYE, b"\0")
        self.assertLess(len(self.b.lines), 60)
        self.b.now += 60
        self.b.join()
        self.assertGreaterEqual(self.logged("messages not shown"), 1)

    def test_file_lines_have_slots_but_no_names_or_addresses(self):
        for i, tag in enumerate((b"Bob", b"1.2.3.4", b"Z")):
            p = self.b.join(tag, ("198.51.100.%d" % i, 40000 + i))
            self.b.raw(hello(9, rom=bytes(20)), ("203.0.113.%d" % i, 50000))
        self.b.send(p, BYE, b"\0")
        console, file = "\n".join(self.b.lines), "\n".join(map(ks.for_file, self.b.logged))
        for text in ("Bob", "1.2.3.4", "198.51.100.1:40001", "203.0.113.0"):
            self.assertIn(text, console)
            self.assertNotIn(text, file)
        self.assertNotIn("4000", file)
        self.assertFalse(set("\x02\x03\x1f") & set(console + file))
        self.assertEqual(len(self.b.lines), len(self.b.logged))
        self.assertIn("Player 1 (slot 0) joined\n", file)
        self.assertIn("Refused a console: Different ROM", file)
        self.assertIn("Player 3 (slot 2) left", file)

    def test_no_name_or_address_in_any_game_line(self):
        players, start = self.b.begin(3)
        for i, p in enumerate(players):
            self.b.send(p, CHECKSUM, checksum_body(start.game_id, 59, i))
        self.b.run(12.1, players[1:])
        file = "\n".join(map(ks.for_file, self.b.logged))
        for text in ("Game started with 3 players: slot 0, slot 1, slot 2", "DESYNC at frame 59",
                     "Player 1 (slot 0) dropped out",
                     "The CPU plays Player 1 (slot 0) from frame 0"):
            self.assertIn(text, file)
        self.assertNotIn("Kirby", file)
        self.assertNotIn("10.0.0", file)

    def test_refusal_memory_is_bounded(self):
        self.b.join()
        for i in range(2000):
            self.b.raw(hello(1, rom=bytes(20)), ("10.1.%d.%d" % divmod(i, 256), 1))
        self.assertLessEqual(len(self.b.relay.refuse_logged), ks.REFUSE_LOG_MAX)
        self.assertLess(len(self.b.lines), 60)


if __name__ == "__main__":
    unittest.main()
