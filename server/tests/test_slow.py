"""Players whose connection carries fewer packets than the game sends: they must not stop everyone,
and all must be well again soon. Good connections must not notice any of it."""
import unittest

import stress
import test_host
from helpers import *
from helpers import ks
from stress import Console, Game, during, others


def full_speed(game):
    return [c.forwarding.step for c in game.relay.slots if c] == [None] * len(game.relay.clients)


@unittest.skipUnless(stress.COMPILER, "needs a C compiler and net/")
class Links(unittest.TestCase):
    """Whole games of real clients."""

    def check(self, game):
        for c in game.consoles:
            self.assertFalse(c.info[stress.DESYNCED] or c.info[stress.BAD_INPUTS])

    def test_everyone_goes_on_and_all_is_well_again_afterwards(self):
        for players, rate, least in ((2, 90, 50), (2, 40, 30), (3, 90, 42), (3, 60, 33),
                                     (4, 120, 45), (4, 60, 30)):
            with self.subTest(players=players, rate=rate):
                slow = Console(delay=1, radio=during(5, 15, rate, 75 * players))
                g = Game([slow] + others(players - 1, 70)).play(30)
                self.check(g)
                self.assertGreaterEqual(g.fps(8, 20), least)
                self.assertLessEqual(g.recovered(20), 6)
                self.assertGreater(g.packets["down", 0], 0)
                self.assertTrue(full_speed(g))

    def test_the_same_with_a_console_as_host(self):
        """It passes everything on, so only the clients' part helps: no speed, but all heals."""
        test_host.HostRelay.lib = test_host.HostRelay.lib or test_host.load_library()
        self.addCleanup(setattr, ks, "Relay", ks.Relay)
        ks.Relay = test_host.HostRelay
        for players, rate in ((2, 60), (3, 90), (4, 120)):
            with self.subTest(players=players):
                slow = Console(delay=1, radio=during(5, 15, rate, 75 * players))
                g = Game([slow] + others(players - 1, 70)).play(35)
                self.check(g)
                self.assertLessEqual(g.recovered(20), 8)

    def test_with_loss_while_it_changes(self):
        """Into the combined packets and back again and again, with every tenth packet lost."""
        speeds = []                     # single runs differ by up to 9 fps
        for seed in range(6):
            slow = Console(delay=5, loss=.1, radio=lambda t: 70 if t % 8 < 4 else None)
            g = Game([slow] + others(3, 40, loss=.1, jitter=20), seed).play(60)
            self.check(g)
            self.assertGreaterEqual(g.jams, 3)
            speeds.append(g.fps(5))
        self.assertGreaterEqual(sum(speeds) / len(speeds), 39)

    def test_someone_leaves_meanwhile(self):
        for leaves in (6, 6.5, 7, 8, 12):
            for who in (0, 1):
                with self.subTest(leaves=leaves, who=who):
                    players = [Console(delay=1, radio=during(5, 6, 70))] + others(2, 70, loss=.05)
                    players[who].leaves = leaves
                    g = Game(players).play(20)
                    self.check(g)
                    left = [c for c in players if c is not players[who]]
                    self.assertEqual({c.info[stress.DROPPED] for c in left}, {1 << who})
                    self.assertLessEqual(abs(left[0].info[stress.FRAME]
                                             - left[1].info[stress.FRAME]), 13)
                    self.assertLessEqual(g.recovered(14), 3)

    def test_good_links_are_left_alone(self):
        for players in (2, 3, 4):
            for delay, jitter, loss in ((10, 0, 0), (25, 20, .02), (50, 30, .05), (90, 20, .02)):
                with self.subTest(players=players, delay=delay):
                    g = Game([Console(delay=delay, jitter=jitter, loss=loss)
                              for _ in range(players)]).play(20)
                    self.check(g)
                    self.assertEqual(g.jams, 0)
                    self.assertEqual({s["every"] for s in g.seconds}, {1})

    def test_an_outage_is_no_jam(self):
        for seconds in (.3, 1, 3, 5, 8, 11):
            for way in (True, "up", "down"):
                with self.subTest(seconds=seconds, way=way):
                    g = Game([Console(gone=during(5, seconds, way, False))] + others(2))
                    g.play(round(9 + seconds))
                    self.check(g)
                    # With one way open the server sees late answers, not a silence.
                    self.assertLessEqual(g.jams, 1 if way == "down" else 0)
                    self.assertGreater(g.fps(round(7 + seconds)), 58)          # everybody plays on
                    self.assertFalse(any(c.info[stress.DROPPED] for c in g.consoles))

    def test_a_longer_route_is_no_jam(self):
        """130 ms more each way, without any queue. Holding inputs back would only cost speed."""
        for players in (2, 3):
            with self.subTest(players=players):
                g = Game([Console(delay=15, jitter=4, way=lambda t: 130 if t > 5 else 0)]
                         + others(players - 1, 20, jitter=4)).play(20)
                self.check(g)
                self.assertGreater(g.fps(5), 58.5)
                self.assertEqual({s["step"] for s in g.seconds[8:]}, {0})


class Forwarding(unittest.TestCase):
    """What the server sends, packet by packet. Player d has the slow connection."""

    def setUp(self):
        self.b = Bench()
        (self.a, self.b2, self.c, self.d), start = self.b.begin(4)
        self.game = start.game_id
        self.b.relay.slots[3].forwarding.answered(.02, self.b.now)
        self.frame = 0

    def inputs(self, player, count=1, first=None, ack=0):
        """The next `count` inputs of this player."""
        first = self.frame if first is None else first
        return self.b.send(player, INPUT, input_body(self.game, first, [1] * count,
                                                     ack=(ack,) * 4))

    def jam(self, step=0):
        f = self.b.relay.slots[3].forwarding
        f.answered(1.0, self.b.now)
        f.step, f.changed, f.sent = step, self.b.now, self.b.now
        return f

    def to_d(self, out):
        return [p for p, addr in out if addr == self.d.addr and p.type in (INPUT, INPUTS)]

    def late(self, answers, every=.25, speed=1.0):
        """PONGs of d that take so long, while the game runs at this speed. Returns the steps."""
        f, steps, frame = self.b.relay.slots[3].forwarding, [], 0.0
        for sender in (0, 1, 2):
            f.latest[sender] = (0, 0, b"")
        f.marks.clear()
        for i in range(8):                      # the speed before
            f.marks.append((self.b.now + i * .2, int(frame)))
            frame += .2 / ks.TICK * speed
        self.b.now += 1.6
        for took in answers:
            for sender in (0, 1, 2):
                f.latest[sender] = (int(frame), 0, b"")
            while self.b.now - f.marks[0][0] > ks.SLOW_FOR + .1:
                f.marks.popleft()
            f.answered(took, self.b.now)
            steps.append(f.step)
            f.marks.append((self.b.now, int(frame)))
            self.b.now += every
            frame += every / ks.TICK * speed
        return steps

    def test_answers_late_by_the_same_time_are_a_longer_way(self):
        steps = self.late([.15] + [.30, .32, .29, .31, .30, .32, .29], speed=.5)
        self.assertIsNone(steps[-1])
        f = self.b.relay.slots[3].forwarding
        self.assertAlmostEqual(f.best, .29)             # what counts as late from now on
        self.assertFalse(f.late(.4))

    def test_growing_answers_are_a_jam(self):
        steps = self.late([.3 + .15 * i for i in range(12)], speed=.5)
        self.assertGreater(steps[-1], ks.FREE_STEPS)

    def test_the_strong_steps_need_a_slow_game(self):
        steps = self.late([.3 + .15 * i for i in range(12)], speed=.95)
        self.assertEqual(steps[-1], ks.FREE_STEPS)

    def test_normally_everything_leaves_at_once_as_it_is(self):
        for frame in range(50):
            for p in (self.a, self.b2, self.c, self.d):
                body = input_body(self.game, frame, [frame], ack=(frame,) * 4)
                for again in range(2):          # repeats too
                    out = self.b.send(p, INPUT, body)
                    self.assertEqual([(x.type, x.slot, x.body) for x, addr in out],
                                     [(INPUT, p.slot, body)] * 3)
                    self.assertEqual({addr for x, addr in out},
                                     {q.addr for q in (self.a, self.b2, self.c, self.d)} - {p.addr})

    def test_one_packet_for_all_while_jammed(self):
        for p in (self.a, self.b2, self.c):
            self.inputs(p)
        self.jam()
        self.b.now += .02
        self.frame = 1
        out = self.inputs(self.a)
        first, = self.to_d(out)         # the others' last ones ride along once more
        self.assertEqual([(p.slot, p.first) for p in first.inputs], [(0, 1), (1, 0), (2, 0)])
        self.assertEqual(len(of_type(out, INPUT)), 2)                   # the others as always
        self.assertEqual(self.to_d(self.inputs(self.b2) + self.inputs(self.c)), [])
        self.b.now += .02
        self.frame = 2
        combined, = self.to_d(self.inputs(self.a))
        self.assertEqual((combined.type, combined.game_id), (INPUTS, self.game))
        self.assertEqual({(p.slot, p.first, p.keys) for p in combined.inputs},
                         {(0, 2, (1,)), (1, 1, (1,)), (2, 1, (1,))})

    def test_what_was_left_out_goes_out_even_if_nobody_sends_any_more(self):
        for step, longest in ((0, .06), (2, .12), (4, .25)):
            self.jam(step)
            self.assertEqual(self.to_d(self.inputs(self.a)), [])
            out = []
            for _ in range(round(longest * 100)):
                out += self.to_d(self.b.tick(.01))
            self.assertEqual([(p.type, p.first) for p in out], [(INPUT, self.frame)])
            self.frame += 1

    def test_an_overtaken_packet_does_not_replace_a_newer_one(self):
        self.jam()
        self.assertEqual(self.to_d(self.inputs(self.a, 3)), [])         # waits for its turn
        self.assertEqual(self.to_d(self.inputs(self.a, 2)), [])         # sent before that one
        out = [p for _ in range(100) for p in self.to_d(self.b.tick(.01))]
        self.assertEqual([len(p.keys) for p in out], [3])

    def test_inputs_of_someone_who_left(self):
        """DROP has them. An older packet of theirs must not follow it."""
        self.inputs(self.a)
        self.jam(4)
        self.inputs(self.a, first=1)
        self.inputs(self.b2)
        out = self.b.send(self.a, BYE, b"\0")
        drop = only(out, DROP, self.d.addr)
        self.assertEqual((drop.dropped, drop.cpu_frame, drop.keys), (0, 2, (1, 1)))
        later = [p for _ in range(40) for p in self.to_d(self.b.tick(.01))]
        self.assertEqual([p.slot for p in later], [1])

    def test_lobby_is_sent_less_often_but_changes_at_once(self):
        self.jam(4)
        out = self.b.run(2, [self.a, self.b2, self.c, self.d])
        self.assertLessEqual(len(of_type(out, LOBBY, self.d.addr)), 3)
        self.assertGreaterEqual(len(of_type(out, LOBBY, self.a.addr)), 7)
        out = self.b.send(self.a, BYE, b"\0")
        self.assertEqual(only(out, LOBBY, self.d.addr).present, 0b1110)

    def test_it_ends_step_by_step(self):
        f = self.jam(4)
        steps = [f.step]
        for _ in range(100):
            self.b.now += .25
            f.answered(.02, self.b.now)
            if steps[-1] != f.step:
                steps.append(f.step)
        self.assertEqual(steps, [4, 3, 2, 1, 0, None])

    def test_a_longer_way_is_no_jam_for_ever(self):
        f = self.jam()
        for _ in range(200):                    # the answers stay slow, whatever we do
            self.b.now += .25
            f.answered(.5, self.b.now)
        self.assertIsNone(f.step)
        self.assertEqual(f.best, .5)

    def test_what_is_remembered_stays_small(self):
        for frame in range(0, 3000):
            for p in (self.a, self.b2, self.c, self.d):
                self.inputs(p, first=frame)
            self.b.now += .0167
            self.b.tick()
        f = self.b.relay.slots[3].forwarding
        self.assertLessEqual(max(len(e) for e in f.open.values()), ks.MAX_KEYS)
        self.assertLessEqual(len(self.b.relay.slots[3].pings), ks.MAX_PINGS)


class Removed(unittest.TestCase):
    def test_who_missed_the_goodbye_hears_it_again(self):
        b = Bench()
        (p, q), start = b.begin()
        b.run(13, [q])                           # nothing from p
        self.assertEqual([c.slot for c in b.relay.clients], [1])
        body = input_body(start.game_id, 0, [1])
        out = b.send(p, INPUT, body)
        self.assertEqual([(x.type, x.token, x.reason, addr) for x, addr in out],
                         [(BYE, p.token, ks.TIMED_OUT, p.addr)])
        self.assertEqual(b.send(p, INPUT, body), [])        # not for every packet
        b.now += ks.BYE_AGAIN
        self.assertEqual([x.type for x, _ in b.send(p, INPUT, body)], [BYE])
        stranger = Player(p.addr, 1, p.slot, p.token ^ 1)
        b.now += ks.BYE_AGAIN
        self.assertEqual([x.reason for x, _ in b.send(stranger, INPUT, body)], [ks.UNKNOWN])

    def test_who_left_by_themselves_is_told_nothing(self):
        b = Bench()
        (p, q), start = b.begin()
        b.send(p, BYE, b"\0")
        b.now += 1
        self.assertEqual(b.send(p, BYE, b"\0"), [])

    def test_only_a_few_are_remembered(self):
        b = Bench()
        for _ in range(3 * ks.MAX_REMOVED):
            b.join()
            b.run(5.5)
        self.assertEqual(len(b.relay.removed), ks.MAX_REMOVED)


if __name__ == "__main__":
    unittest.main()
