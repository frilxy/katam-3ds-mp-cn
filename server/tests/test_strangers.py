"""What someone who is not a friend can do to the server, and what a silent player can."""
import unittest

from helpers import *
from helpers import Bench, ks

VICTIM = ("203.0.113.99", 53)


class Case(unittest.TestCase):
    def setUp(self):
        self.b = Bench()

    def bytes_to(self, addr):
        return sum(len(data) for data, to in self.b.sent if to == addr)


class ForgedAddresses(Case):
    def test_own_token_cannot_aim_the_save_at_a_third_party(self):
        a, c = self.b.join(), self.b.join()
        save = bytes(131072)
        self.b.send(a, START_REQ, start_req_body(save))
        for i in range(128):
            self.b.send(a, SAVE_CHUNK, chunk_body(save, i))
        self.b.raw(pack(PING, c.slot, c.token, bytes(4)), VICTIM)
        got = self.bytes_to(VICTIM)
        for _ in range(450):
            self.b.tick(0.01)
            got += self.bytes_to(VICTIM)
        self.assertLessEqual(got, 60)

    def test_own_token_cannot_aim_the_game_at_a_third_party(self):
        players, start = self.b.begin(4)
        for p in players[1:]:
            self.b.raw(pack(PING, p.slot, p.token, bytes(4)), VICTIM)
        got = 0
        for frame in range(240):
            self.b.play(players[0], start.game_id, max(0, frame - 40), [0] * min(frame + 1, 41))
            got += self.bytes_to(VICTIM)
            self.b.tick(0.016)
            got += self.bytes_to(VICTIM)
        self.assertLessEqual(got, 3 * 60)

    def test_forged_hello_gets_one_small_packet(self):
        out = self.b.raw(hello(9), VICTIM)
        got = self.bytes_to(VICTIM)
        for _ in range(1000):
            self.b.tick(0.01)
            got += self.bytes_to(VICTIM)
        self.assertEqual(len(out), 1)
        self.assertLess(got, 128)
        self.b.raw(hello(9), VICTIM)
        self.assertFalse(self.b.relay.idle)     # the timers must run to forget it
        self.b.run(5.1)
        self.assertEqual(self.b.lines, [])
        self.assertTrue(self.b.relay.idle)

    def test_forged_hellos_do_not_keep_anyone_out(self):
        for i in range(300):
            self.b.raw(hello(i, rom=bytes(20)), ("203.0.113.%d" % (i % 200), 53))
            self.b.tick(0.1)
        players = []
        for _ in range(4):                      # with a round trip of 0.2 s for each
            p = self.b.knock()
            for i in range(20):
                self.b.raw(hello(500 + i, rom=bytes(20)), ("203.0.113.%d" % i, 54))
                self.b.tick(0.01)
            self.assertTrue(of_type(self.b.send(p, PING, bytes(4)), LOBBY, p.addr))
            players.append(p)
        self.assertEqual(sorted(p.slot for p in players), [0, 1, 2, 3])

    def test_joining_clients_are_not_part_of_the_lobby(self):
        a = self.b.join()
        self.b.knock(b"Ghost")
        lobby = of_type(self.b.run(0.5, [a]), LOBBY)[-1]
        self.assertEqual((lobby.present, lobby.tags[1]), (1, b""))
        self.assertEqual(self.b.send(a, START_REQ, start_req_body(b"x")), [])   # still alone
        self.assertLessEqual(len(self.b.relay.joining), 1)
        for i in range(ks.MAX_JOINING + 500):
            self.b.raw(hello(i), ("203.0.113.%d" % (i % 250), i))
        self.assertEqual(len(self.b.relay.joining), ks.MAX_JOINING)
        self.assertEqual(len(self.b.relay.joining_tokens), ks.MAX_JOINING)
        self.b.run(5.1, [a])
        self.assertEqual((self.b.relay.joining, self.b.relay.joining_tokens), ({}, {}))

    def test_flood_during_a_round_trip_does_not_keep_a_friend_out(self):
        """5000 forged HELLOs a second, and 0.4 s until the friend's token arrives."""
        friend = self.b.knock()
        for i in range(2000):
            self.b.raw(hello(i), ("203.0.113.%d" % (i % 250), i))
            if i % 50 == 49:
                self.b.tick(0.01)
        self.assertTrue(of_type(self.b.send(friend, PING, bytes(4)), LOBBY, friend.addr))

    def test_token_of_a_joining_client_counts_for_its_own_slot_only(self):
        p = self.b.knock()
        out = self.b.raw(pack(PING, p.slot + 1, p.token, bytes(4)), p.addr)
        self.assertEqual(only(out, BYE).reason, 5)
        self.assertTrue(self.b.relay.empty)
        self.assertTrue(of_type(self.b.send(p, PING, bytes(4)), LOBBY, p.addr))

    def test_slot_is_free_again_when_its_holder_is_gone(self):
        first = self.b.knock()
        again = only(self.b.raw(hello(777), first.addr), WELCOME)       # the console restarted
        self.assertEqual(again.assigned, first.slot)
        self.assertEqual(only(self.b.send(first, PING, bytes(4)), BYE).reason, 5)        # its old token is dead
        self.assertEqual(len(self.b.relay.joining), 1)
        self.b.raw(pack(PING, again.assigned, again.token, bytes(4)), first.addr)
        self.b.raw(pack(BYE, again.assigned, again.token, b"\0"), first.addr)
        self.assertEqual(self.b.knock().slot, first.slot)

    def test_slot_is_held_for_two_seconds_and_kept_open_if_free(self):
        slow = self.b.knock()
        self.assertEqual(slow.slot, 0)
        self.assertEqual(self.b.knock().slot, 1)
        self.b.run(2.1)
        self.assertEqual(self.b.knock().slot, 0)        # held no longer
        self.assertTrue(of_type(self.b.send(slow, PING, bytes(4)), LOBBY))      # but was free
        late = self.b.knock()
        self.b.run(5.1)
        self.assertEqual(only(self.b.send(late, PING, bytes(4)), BYE).reason, 5)

    def test_slot_that_was_given_away_stays_given_away(self):
        slow = self.b.knock()
        self.b.run(2.1)
        fast = self.b.join()
        self.assertEqual(fast.slot, slow.slot)
        out = self.b.send(slow, PING, bytes(4))
        self.assertEqual([(p.type, to) for p, to in out], [(BYE, slow.addr)])
        self.assertTrue(self.b.send(fast, PING, bytes(4)))

    def test_loser_of_a_race_is_told(self):
        """Its slot, ROM or game is no longer possible. The next try gets a REFUSE."""
        a = self.b.knock()
        b = self.b.knock(rom=bytes(20))
        self.b.send(a, PING, bytes(4))
        out = self.b.send(b, PING, bytes(4))
        self.assertEqual(only(out, BYE, b.addr).reason, 4)
        self.assertEqual(self.b.relay.rom, ROM)
        late = self.b.knock()
        c = self.b.join()
        self.b.send(a, START_REQ, start_req_body(b"x"))
        self.assertEqual(self.b.relay.state, 1)
        self.assertEqual(only(self.b.send(late, PING, bytes(4)), BYE, late.addr).reason, 4)
        self.assertEqual(self.b.relay.clients, [self.b.relay.slots[a.slot],
                                                self.b.relay.slots[c.slot]])

    def test_repeated_hello_does_not_keep_a_player_alive(self):
        p = self.b.join()
        for _ in range(12):
            self.b.raw(hello(p.nonce), p.addr)
            self.b.run(0.5)
        self.assertTrue(self.b.relay.empty)


class StuckPlayers(Case):
    def play(self, frames, seconds, start, moving, pinging=()):
        """`moving` send up to 12 frames past the slowest player, like a real client."""
        out, steps = [], round(seconds * 20)
        for i in range(steps):
            low = min(c.next_frame for c in self.b.relay.clients)
            for p in moving:
                client = self.b.relay.slots[p.slot]
                if client is None:
                    continue
                n = client.next_frame
                if n < min(frames, low + 12):
                    self.b.play(p, start.game_id, n, [0])
                elif n:                         # stalled: repeats its newest frame
                    self.b.play(p, start.game_id, n - 1, [0])
            if i % 10 == 0:
                for p in pinging:
                    self.b.send(p, PING, bytes(4))
            out += self.b.tick(0.05)
        return out

    def test_player_who_never_plays_is_dropped(self):
        (a, b, c), start = self.b.begin(3)
        out = self.play(10**6, 24.5, start, [a, b], [c])
        self.assertEqual(of_type(out, BYE), [])
        out = self.play(10**6, 1.5, start, [a, b], [c])
        self.assertEqual([p.reason for p in of_type(out, BYE, c.addr)][:1], [2])
        drop = only(self.last_drops(out, a), DROP)
        self.assertEqual((drop.cpu_frame, drop.reason), (0, 4))
        before = self.b.relay.slots[0].next_frame
        self.play(10**6, 60, start, [a, b])             # the others were only waiting
        self.assertEqual(len(self.b.relay.clients), 2)
        self.assertGreater(self.b.relay.slots[0].next_frame, before + 100)

    @staticmethod
    def last_drops(out, player):
        return [x for x in out if x[0].type == DROP and x[1] == player.addr][-1:]

    def test_player_who_stops_playing_is_dropped(self):
        (a, b), start = self.b.begin()
        self.play(200, 20, start, [a, b])
        self.play(10**6, 26, start, [a], [b])
        self.assertEqual([c.slot for c in self.b.relay.clients], [0])
        self.assertIn("no new inputs for 25 seconds", "".join(self.b.lines))

    def test_only_one_at_a_time_is_dropped(self):
        """The next one may only have waited, so its 25 s start again."""
        (a, b, c), start = self.b.begin(3)
        self.play(10**6, 26, start, [a], [b, c])
        self.assertEqual(len(self.b.relay.clients), 2)
        left = next(p for p in (b, c) if self.b.relay.slots[p.slot])
        self.play(10**6, 20, start, [a], [left])
        self.play(10**6, 30, start, [a, left])
        self.assertEqual(len(self.b.relay.clients), 2)

    def test_time_before_the_start_does_not_count(self):
        a, b = self.b.join(), self.b.join()
        save = bytes(3000)
        self.b.send(a, START_REQ, start_req_body(save))
        for i in range(3):
            self.b.send(a, SAVE_CHUNK, chunk_body(save, i))
        for held in (1, 3, 7):                          # a slow transfer
            self.b.run(14, [a, b])
            self.b.send(b, SAVE_ACK, save_ack_body(zlib.crc32(save), held))
        self.b.play(b, self.b.relay.game_id, 0, [0])
        self.b.run(5, [a, b])                           # a is a little slower to start
        self.assertEqual(len(self.b.relay.clients), 2)

    def test_nobody_is_dropped_when_all_wait(self):
        players, start = self.b.begin(3)
        self.play(100, 60, start, players)              # all reach frame 100 and stop there
        self.assertEqual(len(self.b.relay.clients), 3)

    def test_slow_player_is_kept(self):
        (a, b), start = self.b.begin()
        for frame in range(6):
            self.play(10**6, 14, start, [a], [b])
            self.b.play(b, start.game_id, frame, [0])
        self.assertEqual(len(self.b.relay.clients), 2)


class LogFlood(Case):
    def test_fake_games_do_not_flood_the_log(self):
        for _ in range(100):
            (p, q), start = self.b.begin(2, save=b"x")
            for i, x in enumerate((p, q)):
                self.b.send(x, CHECKSUM, checksum_body(start.game_id, 59, i))
            self.b.send(p, BYE, b"\0")
            self.b.send(q, BYE, b"\0")
        self.assertLessEqual(len(self.b.lines), 60)

    def test_game_lines_have_their_own_allowance(self):
        for i in range(200):
            self.b.raw(hello(1, version=3), ("203.0.113.%d" % i, 1))
        self.b.begin()
        self.assertIn("Game started", self.b.lines[-1])


if __name__ == "__main__":
    unittest.main()
