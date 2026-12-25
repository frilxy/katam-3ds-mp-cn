"""Simulated home networks on 127.0.0.1, joined only through simulated routers.

Every Router is a thread that owns real UDP sockets. A real port on 127.0.0.1 stands for a
host, and `Internet.names` says which simulated address each router socket stands for.

A router has two kinds of sockets:
  face(X)     on its inside. A host sends here to reach X, and hears X from here.
  outside(P)  its public port P. Whatever comes from the internet arrives here.

So a program behind a router can only talk to faces, and a program that receives a forwarded
packet sees a face of its own router, never the real sender's socket.
"""
import collections
import random
import selectors
import socket
import threading
import time

from helpers import Link

KINDS = ("full", "address", "port", "symmetric")


class Internet:
    def __init__(self):
        self.lock = threading.RLock()
        self.names = {}                 # real port -> simulated (ip, port)
        self.routers = {}               # public ip -> Router
        self.hosts = {}                 # simulated (ip, port) -> real port
        self.sockets = []
        self.threads = []

    def socket(self, name):
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.bind(("127.0.0.1", 0))
        sock.setblocking(False)
        with self.lock:
            self.names[sock.getsockname()[1]] = name
            self.sockets.append(sock)
        return sock

    def host(self, ip, port):
        """A computer directly on the internet."""
        sock = self.socket((ip, port))
        self.hosts[ip, port] = sock.getsockname()[1]
        return sock

    def route(self, target):
        """The real port where a packet for the simulated address arrives, or None."""
        if target in self.hosts:
            return self.hosts[target]
        router = self.routers.get(target[0])
        return router.outside(target[1]).getsockname()[1] if router else None

    def close(self):
        for t in self.threads:
            t.stopping = True
        for t in self.threads:
            t.join()
        for s in self.sockets:
            s.close()


class Mapping:
    def __init__(self, inside, port, target, now):
        self.inside, self.port, self.target, self.last = inside, port, target, now
        self.contacted = set()


class Router(threading.Thread):
    def __init__(self, net, ip, kind="port", behind=None, forwards=None, hairpin=False,
                 timeout=30.0, delay=0.0, jitter=0.0, loss=0.0, duplicate=0.0, mtu=1500,
                 blocked=False, seed=0):
        super().__init__(daemon=True)
        assert kind in KINDS
        self.net, self.ip, self.kind, self.behind = net, ip, kind, behind
        self.forwards = {} if forwards is None else forwards     # public port -> inside port
        self.hairpin, self.timeout, self.mtu, self.blocked = hairpin, timeout, mtu, blocked
        rng = random.Random(seed)
        self.rng = rng
        self.up = Link(rng, delay, jitter, loss, duplicate)
        self.down = Link(rng, delay, jitter, loss, duplicate)
        self.selector = selectors.DefaultSelector()
        self.faces = {}                 # simulated address -> socket
        self.outsides = {}              # public port -> socket
        self.mappings = {}              # inside host, or (inside host, target) -> Mapping
        self.flows = {}                 # (inside host, remote) -> [public port, last used]
        self.count = collections.Counter()
        self.largest = 0
        self.stopping = False
        if behind is None:
            net.routers[ip] = self
        net.threads.append(self)
        self.start()

    # ---- sockets ----------------------------------------------------------

    def face(self, remote):
        with self.net.lock:
            if remote not in self.faces:
                sock = self.faces[remote] = self.net.socket(remote)
                self.selector.register(sock, selectors.EVENT_READ, ("face", remote))
            return self.faces[remote]

    def outside(self, port):
        with self.net.lock:
            if port not in self.outsides:
                sock = self.outsides[port] = self.net.socket((self.ip, port))
                self.selector.register(sock, selectors.EVENT_READ, ("outside", port))
            return self.outsides[port]

    def gateway(self, target):
        """The real port that a program behind this router uses to reach the target."""
        return self.face(target).getsockname()[1]

    def route(self, target):
        return self.behind.gateway(target) if self.behind else self.net.route(target)

    def remap(self, ip=None):
        """Forget all mappings, as after a restart. With ip, also get a new public address."""
        with self.net.lock:
            self.mappings.clear()
            if ip:
                del self.net.routers[self.ip]
                self.ip = ip
                self.net.routers[ip] = self
                for sock in self.outsides.values():     # the old address no longer exists
                    self.selector.unregister(sock)
                self.outsides.clear()

    # ---- traffic ----------------------------------------------------------

    def run(self):
        while not self.stopping:
            due = [link.queue[0][0] for link in (self.up, self.down) if link.queue]
            wait = min([0.05] + [t - time.monotonic() for t in due])
            for key, _ in self.selector.select(max(0, wait)):
                for _ in range(64):
                    try:
                        data, (_, sender) = key.fileobj.recvfrom(4096)
                    except OSError:
                        break
                    with self.net.lock:
                        if key.data[0] == "face":
                            self.from_inside(sender, key.data[1], data)
                        else:
                            self.from_outside(key.data[1], sender, data)
            with self.net.lock:
                self.up.pump(time.monotonic())
                self.down.pump(time.monotonic())
        self.selector.close()

    def emit(self, sock, data, port):
        if port is None:
            self.count["no such address"] += 1
            return
        try:
            sock.sendto(data, ("127.0.0.1", port))
        except OSError:
            pass

    def fits(self, data):
        """The size with IP and UDP headers. Too large is lost silently, the worst case."""
        self.largest = max(self.largest, len(data) + 28)
        if len(data) + 28 <= self.mtu:
            return True
        self.count["too large"] += 1
        return False

    def from_inside(self, host, target, data):
        now = time.monotonic()
        if self.blocked:
            self.count["firewall"] += 1
            return
        flow = self.flows.get((host, target))
        if flow and now - flow[1] <= self.timeout and self.forwards.get(flow[0]) == host:
            flow[1] = now
            port = flow[0]
        else:
            key = (host, target) if self.kind == "symmetric" else host
            m = self.mappings.get(key)
            if m is None or now - m.last > self.timeout:
                port = self.rng.randrange(20000, 60000)
                while port in self.outsides or port in self.forwards:
                    port = self.rng.randrange(20000, 60000)
                m = self.mappings[key] = Mapping(host, port, target, now)
            m.last = now
            m.contacted.add(target)
            port = m.port
        if target[0] == self.ip:        # our own public address, from inside
            if not self.hairpin:
                self.count["no hairpin"] += 1
                return
            self.emit(self.outside(port), data, self.outside(target[1]).getsockname()[1])
        elif self.fits(data):
            self.up.push(now, self.leave, self.outside(port), data, target)

    def leave(self, sock, data, target):
        self.emit(sock, data, self.route(target))

    def from_outside(self, port, sender, data):
        remote = self.net.names.get(sender)
        if remote is None:
            self.count["not from the simulation"] += 1
        elif remote[0] == self.ip:
            self.enter(port, remote, data)
        elif self.blocked:
            self.count["firewall"] += 1
        elif self.fits(data):
            self.down.push(time.monotonic(), self.enter, port, remote, data)

    def enter(self, port, remote, data):
        now = time.monotonic()
        host = self.forwards.get(port)
        if host is not None:
            self.flows[host, remote] = [port, now]
            self.count["forwarded"] += 1
            self.emit(self.face(remote), data, host)
            return
        for m in self.mappings.values():
            if m.port == port and now - m.last <= self.timeout and self.lets_in(m, remote):
                self.emit(self.face(remote), data, m.inside)
                return
        self.count["unsolicited"] += 1

    def lets_in(self, m, remote):
        if self.kind == "full":
            return True
        if self.kind == "address":
            return remote[0] in {ip for ip, _ in m.contacted}
        if self.kind == "port":
            return remote in m.contacted
        return remote == m.target
