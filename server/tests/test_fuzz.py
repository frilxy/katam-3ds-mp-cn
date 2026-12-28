"""Seeded random and mutated packets. Nothing may raise, grow or answer strangers at length."""
import random
import struct
import unittest

from helpers import *
from helpers import ks

PACKETS = 150000


class Fuzz(unittest.TestCase):
    def setUp(self):
        self.rng = random.Random(20240607)
        self.b = Bench(seed=5)
        self.b.relay.send = self.collect
        self.out = []
        self.players = {}               # slot -> Player, learned from WELCOMEs
        self.counts = {}
        self.states = [0, 0, 0]
        self.choices = 0
        self.starts = {}                # game -> START
        self.painted = 0

    def collect(self, data, addr):
        p = Packet(data)                # asserts that it is well formed
        self.out.append((p, addr, len(data)))
        self.counts[p.type] = self.counts.get(p.type, 0) + 1
        if p.type == LOBBY:             # Packet has checked them
            self.painted += p.colours != [OWN] * 4
        if p.type == START:
            self.assertEqual(self.starts.setdefault(p.game_id, p.body), p.body)
        if p.type == WELCOME:
            self.players[p.assigned] = Player(addr, p.nonce, p.assigned, p.token)

    def valid_packet(self):
        """A packet that a real client could send now, or something close to it."""
        r, relay = self.rng, self.b.relay
        if not self.players or r.random() < 0.04:
            addr = ("10.0.%d.%d" % (r.randrange(3), r.randrange(4)), r.randrange(1, 65536))
            return hello(r.randrange(6), rom=ROM if r.random() < 0.97 else bytes(20),
                         tag=r.choice([b"Kirby", b"A b", b" x", b"abcdefghijkl"]),
                         version=VERSION if r.random() < 0.97 else 1,
                         size=r.choice([128, 128, 128, 127, 200])), addr
        p = r.choice(list(self.players.values()))
        game, c = relay.game_id, relay.slots[p.slot]
        kind = r.choice([PING, PONG, START_REQ, SAVE_CHUNK, SAVE_CHUNK, SAVE_ACK, SAVE_ACK,
                         START_ACK, INPUT, INPUT, INPUT, INPUT, INPUT, INPUTS, DROP_ACK, CHECKSUM,
                         COLOUR, TREASURES])
        if r.random() < 0.0015:
            kind = BYE
        save = b"fuzz" * 600
        if kind in (PING, PONG):
            body = bytes(4)
        elif kind == START_REQ:
            body = start_req_body(save)
        elif kind == SAVE_CHUNK:
            body = chunk_body(save, r.randrange(3))
        elif kind == SAVE_ACK:
            body = save_ack_body(zlib_crc(save), r.randrange(8))
        elif kind == START_ACK:
            body = struct.pack("<I", game)
        elif kind == INPUT:
            next_frame = c.next_frame if c else 0
            first = max(0, next_frame - r.randrange(10) + r.randrange(2))
            count = r.randrange(1, 65) if r.random() < 0.2 else r.randrange(1, 12)
            body = input_body(game, first, [(f * 7) & 0x3FF for f in range(first, first + count)])
        elif kind == INPUTS:                # only the server sends these
            body = struct.pack("<IB", game, 1) + bytes((p.slot,)) + input_body(game, 0, [1])[4:]
        elif kind == DROP_ACK:
            body = struct.pack("<IB", game, r.randrange(4))
        elif kind == COLOUR:
            body = colour_body(self.count_up(), r.randrange(27))
        elif kind == TREASURES:
            body = treasures_body(self.count_up(), r.choice(
                [None, bytes(r.getrandbits(8) for _ in range(36))]))
        elif kind == CHECKSUM:
            frame = r.randrange(0, 4000, 60)
            body = checksum_body(game, frame, frame + (r.random() < 0.01))
        else:
            body = b"\0"
        return pack(kind, p.slot, p.token, body), p.addr

    def count_up(self):
        """For the choices of all players together: nearly always newer."""
        self.choices = self.choices + 1 & 0xFFFF
        return self.choices

    def mutate(self, data):
        r = self.rng
        data = bytearray(data)
        for _ in range(r.randrange(1, 4)):
            how = r.randrange(5)
            if how == 0 and data:
                data[r.randrange(len(data))] = r.getrandbits(8)
            elif how == 1:
                del data[r.randrange(len(data) + 1):]
            elif how == 2:
                data += bytes(r.randrange(40))
            elif how == 3 and len(data) > 16:
                # Edge values in the body, leaving slot and token valid.
                at = r.randrange(16, len(data))
                edge = r.choice([b"\0", b"\xff", b"\xff\xff", b"\xff\xff\xff\xff", bytes(4)])
                data[at:at + len(edge)] = edge
            elif len(data) > 5:
                data[5] = r.randrange(22)
        return bytes(data)

    def check(self):
        relay = self.b.relay
        present = {c.slot for c in relay.clients}
        self.assertEqual(relay.empty, not present)
        if not present:
            self.assertEqual((relay.state, relay.rom, relay.chunks, relay.drops, relay.desync),
                             (0, None, [], {}, None))
        for c in relay.clients:
            self.assertIs(relay.slots[c.slot], c)
            self.assertLessEqual(len(c.keys), 8 * ks.KEEP_FRAMES)
            self.assertEqual(c.base + len(c.keys) // 2, c.next_frame)
            self.assertLessEqual(len(c.checksums), ks.MAX_CHECKSUMS)
            self.assertLessEqual(len(c.chunk_sent), 128)
        for slot, (_, waiting, _) in relay.drops.items():
            self.assertNotIn(slot, present)
            self.assertTrue(waiting and waiting <= present)
        self.assertLessEqual(len(relay.joining), ks.MAX_JOINING)
        self.assertEqual({c.token: c.addr for c in relay.joining.values()},
                         {token: c.addr for token, c in relay.joining_tokens.items()})
        self.assertLessEqual(len(relay.chunks), 128)
        self.assertLessEqual(len(relay.goodbyes), 4)
        self.assertLessEqual(len(relay.refuse_logged), ks.REFUSE_LOG_MAX)
        if relay.state == 1:
            self.assertGreaterEqual(len(present), 2)
        frames = sorted(c.next_frame for c in relay.clients)
        if len(frames) > 1:
            self.assertLessEqual(frames[-1] - frames[0], ks.MAX_AHEAD)

    def test_fuzz(self):
        r, relay = self.rng, self.b.relay
        for _ in range(PACKETS):
            self.out.clear()
            roll = r.random()
            if roll < 0.15:
                data = bytes(r.getrandbits(8) for _ in range(r.randrange(0, 60)))
                if r.random() < 0.7:
                    data = b"KAMP\3" + data
                addr = ("192.0.2.%d" % r.randrange(256), r.randrange(65536))
            else:
                data, addr = self.valid_packet()
                if roll < 0.55:
                    data = self.mutate(data)
            relay.handle(data, addr, self.b.now)
            self.assertLessEqual(len(self.out), 12)
            known = {c.addr for c in relay.clients}
            for p, to, size in self.out:
                if to not in known:     # a stranger never gets more than it sent
                    self.assertLessEqual(size, len(data))
            self.b.now += r.random() * 0.004
            if r.random() < 0.2:
                relay.tick(self.b.now)
            if r.random() < 0.00005:
                self.b.now += 13        # everyone times out
                relay.tick(self.b.now)
            self.states[relay.state] += 1
            self.check()
        # The run is only worth something if it really went through whole games.
        for kind in (WELCOME, REFUSE, LOBBY, PING, PONG, SAVE_CHUNK, SAVE_ACK, START, INPUT,
                     DROP, DESYNC, BYE):
            self.assertGreater(self.counts.get(kind, 0), 0, "type %d never sent" % kind)
        self.assertGreater(self.painted, 1000)
        for state, seen in enumerate(self.states):
            self.assertGreater(seen, 1000, "state %d hardly reached" % state)
        self.assertGreater(sum("Game started" in x for x in self.b.lines), 5)


def zlib_crc(data):
    import zlib
    return zlib.crc32(data)


if __name__ == "__main__":
    unittest.main()
