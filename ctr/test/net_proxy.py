"""Delay, jitter and loss on 127.0.0.1, between players and a server."""
import heapq, random, select, socket, threading, time


def udp(port=0):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", port))
    return s


class Proxy(threading.Thread):
    """Half of the player-to-player delay on each leg, as with two real routes."""

    def __init__(self, server, delay_ms, jitter_ms, loss, port=0):
        super().__init__(daemon=True)
        self.server, self.delay, self.jitter = ("127.0.0.1", server), delay_ms / 2000, jitter_ms / 2000
        self.loss, self.stop, self.rnd = loss / 2, False, random.Random(1)
        self.front = udp(port)
        self.port = self.front.getsockname()[1]

    def run(self):
        up, down, queue, n = {}, {}, [], 0
        while not self.stop:
            wait = max(0, min(0.05, queue[0][0] - time.monotonic())) if queue else 0.05
            for s in select.select([self.front, *down], [], [], wait)[0]:
                data, addr = s.recvfrom(2048)
                if s is self.front:
                    if addr not in up:
                        up[addr] = udp()
                        down[up[addr]] = addr
                    route = (up[addr], self.server)
                else:
                    route = (self.front, down[s])
                if self.rnd.random() * 100 >= self.loss:
                    n += 1
                    at = time.monotonic() + self.delay + self.rnd.uniform(-self.jitter, self.jitter)
                    heapq.heappush(queue, (at, n, route, data))
            while queue and queue[0][0] <= time.monotonic():
                _, _, (s, to), data = heapq.heappop(queue)
                s.sendto(data, to)
        for s in [self.front, *down]:
            s.close()
