"""Whole games over a bad network, in virtual time (no sleeping)."""
import os
import random
import unittest

from helpers import *
from helpers import ks

SAVE = bytes(random.Random(3).getrandbits(8) for _ in range(40000))


class World:
    def __init__(self, seed, count, one_way, jitter, loss, corrupt=None):
        rng = random.Random(seed)
        self.now = 50.0
        self.lines = []
        # Half of the player-to-player delay is on each side of the server.
        self.link = Link(rng, one_way / 2, jitter, loss)
        self.relay = ks.Relay(self.to_client, seeded_bytes(rng), self.lines.append)
        self.addrs = [("10.0.0.%d" % i, 1000) for i in range(count)]
        self.clients = [
            SimClient(i, lambda data, i=i: self.to_server(data, i), SAVE, count,
                      corrupt if i == count - 1 else None) for i in range(count)]
        self.order = 0

    def to_server(self, data, i):
        self.link.push(self.now, lambda: self.relay.handle(data, self.addrs[i], self.now))

    def to_client(self, data, addr):
        i = next((i for i, a in enumerate(self.addrs) if a == addr), None)
        if i is not None:               # else: an address the player no longer has
            self.link.push(self.now, self.clients[i].receive, data)

    def run_until(self, done, limit):
        end = self.now + limit
        step = 0
        while not done():
            if self.now > end:
                raise AssertionError("not finished after %d virtual seconds; server log: %s"
                                     % (limit, self.lines))
            self.now += 0.001
            step += 1
            self.link.pump(self.now)
            if step % 10 == 0:
                self.relay.tick(self.now)
            for i, c in enumerate(self.clients):
                if (step + 4 * i) % 17 == 0:
                    c.step(self.now)


def settled(world, frames):
    live = [c for c in world.clients if not c.silent]
    return lambda: all(c.start is not None and c.confirmed() >= frames for c in live)


class Games(unittest.TestCase):
    def check_same(self, clients):
        for c in clients[1:]:
            self.assertEqual(c.cpu, clients[0].cpu)
            shared = set(c.hashes) & set(clients[0].hashes)
            self.assertTrue(shared)
            for frame in shared:
                self.assertEqual(c.hashes[frame], clients[0].hashes[frame])

    def test_games_at_several_delays(self):
        for seed, (count, one_way, jitter, loss) in enumerate((
                (2, 0.050, 0.01, 0.02), (4, 0.100, 0.02, 0.02), (3, 0.150, 0.03, 0.02),
                (4, 0.200, 0.03, 0.02), (4, 0.080, 0.10, 0.20))):
            with self.subTest(players=count, one_way=one_way, loss=loss):
                w = World(seed, count, one_way, jitter, loss)
                w.run_until(settled(w, 300), 120)
                self.assertEqual({c.slot for c in w.clients}, set(range(count)))
                leader = next(c for c in w.clients if c.slot == 0)
                self.assertEqual({c.save for c in w.clients}, {leader.own_save})
                self.check_same(w.clients)
                self.assertFalse(any("DESYNC" in x for x in w.lines))

    def test_leaving_players_become_cpu_on_the_same_frame(self):
        for seed in range(6):
            with self.subTest(seed=seed):
                w = World(100 + seed, 4, 0.120, 0.04, 0.05)
                w.run_until(settled(w, 100 + 7 * seed), 120)
                w.clients[1].leave()            # BYE, which may itself be lost
                w.clients[3].silent = True      # pulled the plug
                w.run_until(lambda: all(len(c.cpu) == 2 for c in (w.clients[0], w.clients[2])),
                            30)
                w.run_until(settled(w, 500), 60)
                self.check_same([w.clients[0], w.clients[2]])
                self.assertFalse(any("DESYNC" in x for x in w.lines))
                w.clients[0].leave()
                w.run_until(lambda: len(w.clients[2].cpu) == 3, 30)
                end = w.clients[2].frame + 200  # the last player plays on alone
                w.run_until(lambda: w.clients[2].frame >= end, 30)

    def test_address_change_during_the_game(self):
        w = World(7, 3, 0.060, 0.02, 0.02)
        w.run_until(settled(w, 100), 60)
        w.addrs[1] = ("172.16.0.9", 7)
        w.run_until(settled(w, 400), 60)
        self.check_same(w.clients)
        self.assertEqual(w.clients[0].cpu, {})

    def test_a_real_desync_is_caught(self):
        w = World(8, 3, 0.060, 0.02, 0.0, corrupt=179)
        w.run_until(lambda: any("DESYNC" in x for x in w.lines), 60)
        w.run_until(lambda: all(c.desync for c in w.clients), 5)
        self.assertEqual({c.desync.frame for c in w.clients}, {179})

    def test_long_session_does_not_grow(self):
        """10 minutes by default. KATAM_SOAK_MINUTES=180 plays three hours."""
        frames = int(os.environ.get("KATAM_SOAK_MINUTES", "10")) * 3600
        b = Bench()
        players, _ = b.begin(4)
        b.relay.send = lambda data, addr: None
        relay, game_id = b.relay, b.relay.game_id
        for frame in range(frames):
            b.now += 1 / 60
            first = max(0, frame - 7)
            keys = [f & 0x3FF for f in range(first, frame + 1)]
            body = input_body(game_id, first, keys)
            for p in players:
                relay.handle(pack(INPUT, p.slot, p.token, body), p.addr, b.now)
                if frame % 60 == 0:
                    relay.handle(pack(CHECKSUM, p.slot, p.token,
                                      checksum_body(game_id, frame, frame)), p.addr, b.now)
            relay.tick(b.now)
        for c in relay.clients:
            self.assertEqual(c.next_frame, frames)
            self.assertLessEqual(len(c.keys), 8 * ks.KEEP_FRAMES)
            self.assertEqual(c.checksums, {})
        self.assertLess(len(b.lines), 20)


if __name__ == "__main__":
    unittest.main()
