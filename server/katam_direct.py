#!/usr/bin/env python3
"""Connects a server and a friend without port forwarding.

Two homes whose routers let nobody in can still talk if both send to each other at the same
time. Each side runs this program, sends its code to the other and pastes the other's code.

    host:    python3 katam_direct.py host      next to a running katam_server.py
    friend:  python3 katam_direct.py join      the 3DS then connects to this computer

It asks public STUN servers which address and port the outside sees. They learn that address
and nothing else. The game's packets go straight from home to home.
One friend per pair of programs; for a second friend the host starts it again.
"""

import argparse
import base64
import ipaddress
import os
import queue
import select
import socket
import struct
import sys
import threading
import time

GAME_PORT = 27885
STUN = ["stun.cloudflare.com:3478", "stun.l.google.com:19302", "stun.nextcloud.com:3478"]
COOKIE = 0x2112A442
MAGIC = b"KDIR"             # our own packets; everything else belongs to the game
HELLO, HEARD = 1, 2         # HEARD: a HELLO of yours has arrived
KNOCK_EVERY = 0.25
ALIVE_EVERY = 3.0
STUN_EVERY = 10.0           # keeps the router's port ours while people exchange codes
LOST_AFTER = 12.0


def make_code(ip, port, token):
    raw = socket.inet_aton(ip) + struct.pack("!H", port) + token
    return base64.b32encode(raw + bytes([sum(raw) & 255])).decode().rstrip("=")


def read_code(text):
    """((ip, port), token) or None."""
    text = "".join(text.split()).upper()
    try:
        raw = base64.b32decode(text + "=" * (-len(text) % 8))
    except ValueError:
        return None
    if len(raw) != 10 or sum(raw[:9]) & 255 != raw[9]:
        return None
    port = struct.unpack("!H", raw[4:6])[0]
    return ((socket.inet_ntoa(raw[:4]), port), raw[6:9]) if port else None


def stun_request(tid):
    return struct.pack("!HHI", 1, 0, COOKIE) + tid


def stun_answer(data, tids):
    """The outside (ip, port) in an answer to one of our requests, else None."""
    if len(data) < 20 or data[:2] != b"\x01\x01" or data[8:20] not in tids:
        return None
    at = 20
    while at + 4 <= len(data):
        kind, size = struct.unpack("!HH", data[at:at + 4])
        value = data[at + 4:at + 4 + size]
        if kind == 0x20 and size == 8 and len(value) == 8 and value[1] == 1:
            port = struct.unpack("!H", value[2:4])[0] ^ (COOKIE >> 16)
            ip = struct.unpack("!I", value[4:8])[0] ^ COOKIE
            return socket.inet_ntoa(struct.pack("!I", ip)), port
        at += 4 + (size + 3 & ~3)
    return None


class Direct:
    """The logic. outside: socket to the other home. game: socket to the server or the 3DS."""

    def __init__(self, outside, game, server, stun, say, clock=time.monotonic):
        self.outside, self.game, self.stun, self.say, self.clock = outside, game, stun, say, clock
        self.server = server                # where the game's packets go; None: to whoever sent last
        self.console = server
        self.token = os.urandom(3)
        self.tids, self.seen = [], {}       # requests on their way; which outside address each server saw this time
        self.address = self.peer = self.peer_token = None
        self.heard = self.connected = False
        self.last_in = 0.0
        self.next_stun = self.next_knock = 0.0
        self.told_strict = self.said_stuck = False
        self.since = None

    def send(self, sock, data, addr):
        try:
            sock.sendto(data, addr)
        except OSError:
            pass                            # like a lost packet

    def set_peer(self, code):
        found = read_code(code)
        if not found:
            self.say("That code isn't complete. Paste the other side's code again.")
        elif found[1] == self.token:
            self.say("That's your own code. Paste the other side's.")
        else:
            self.peer, self.peer_token = found
            self.heard = self.connected = self.said_stuck = False
            self.next_knock, self.since = 0.0, self.clock()
            self.say("Connecting... The other side has to paste your code too.")

    def tick(self):
        now = self.clock()
        if not self.connected and now >= self.next_stun:
            self.next_stun = now + (STUN_EVERY if self.address else 1.0)
            self.seen = {}                  # an answer from before may be about an older address
            for server in self.stun:
                tid = os.urandom(12)
                self.tids = self.tids[-30:] + [tid]
                self.send(self.outside, stun_request(tid), server)
        if self.connected and now - self.last_in > LOST_AFTER:
            self.connected = self.heard = False
            self.since = now
            self.say("Connection lost. Trying again...")
        if self.peer and now >= self.next_knock:
            self.next_knock = now + (ALIVE_EVERY if self.connected else KNOCK_EVERY)
            self.send(self.outside, MAGIC + bytes([HEARD if self.heard else HELLO]) + self.peer_token, self.peer)
        if self.peer and not self.connected and not self.said_stuck and now - self.since > 30:
            self.said_stuck = True
            self.say("No answer for 30 seconds. Did both sides paste the newest code?\n"
                     "If so, one of the routers doesn't allow it.")

    def from_outside(self, data, addr):
        if data[:4] == MAGIC:
            # The token stands in our code, so only the other side knows it.
            if len(data) != 8 or data[4] not in (HELLO, HEARD) or data[5:] != self.token or not self.peer:
                return
            self.peer, self.last_in = addr, self.clock()    # a router may have given it another port
            if not self.heard:
                self.heard, self.next_knock = True, 0.0
            if data[4] == HEARD and not self.connected:
                self.connected = True
                self.send(self.outside, MAGIC + bytes([HEARD]) + self.peer_token, self.peer)
                self.say("CONNECTED. Keep this window open while you play.")
        elif self.connected and addr == self.peer:
            self.last_in = self.clock()
            if self.console:
                self.send(self.game, data, self.console)
        elif data[:1] == b"\x01":
            found = stun_answer(data, self.tids)
            if found:
                self.seen[addr] = found
                if len({port for _, port in self.seen.values()}) > 1 and not self.told_strict:
                    self.told_strict = True
                    self.say("Your router may not allow this.")
                if found != self.address and (not self.address or addr == self.first):
                    self.address, self.first = found, addr
                    self.say("\nYour code. Send it to the other side:\n\n    %s\n" % make_code(*found, self.token))

    def from_game(self, data, addr):
        if self.server:
            if addr != self.server:
                return
        elif not ipaddress.ip_address(addr[0]).is_private:
            return
        else:
            if not self.console:            # later ones: a new socket of the 3DS, or katam_check.py
                self.say("A 3DS is connected.")
            self.console = addr
        if self.connected:
            self.send(self.outside, data, self.peer)

    def step(self, wait):
        ready = select.select([self.outside, self.game], [], [], wait)[0]
        for sock, take in ((self.outside, self.from_outside), (self.game, self.from_game)):
            if sock in ready:
                for _ in range(64):
                    try:
                        data, addr = sock.recvfrom(2048)
                    except BlockingIOError:
                        break
                    except OSError:         # Windows reports an unreachable destination here
                        continue
                    take(data, addr)
        self.tick()


def own_address():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        try:
            s.connect(("192.0.2.1", 9))     # only picks a route; nothing is sent
            return s.getsockname()[0]
        except OSError:
            return "this computer's address"


def find(names):
    found = []
    for name in names:
        host, port = name.rsplit(":", 1)
        try:
            found.append(socket.getaddrinfo(host, int(port), socket.AF_INET, socket.SOCK_DGRAM)[0][4])
        except OSError:
            pass
    return found


def main(argv=None):
    parser = argparse.ArgumentParser(description="Connect a server and a friend without port forwarding.")
    parser.add_argument("side", choices=["host", "join"], help="host: next to the server; join: the friend")
    parser.add_argument("--port", type=int, default=GAME_PORT, help="the server's port (default %(default)s)")
    parser.add_argument("--stun", action="append", help=argparse.SUPPRESS)
    args = parser.parse_args(argv)
    if not 1 <= args.port <= 65535:
        parser.error("--port needs a number from 1 to 65535")
    host = args.side == "host"
    outside, game = (socket.socket(socket.AF_INET, socket.SOCK_DGRAM) for _ in range(2))
    try:
        outside.bind(("0.0.0.0", 0))
        game.bind(("127.0.0.1", 0) if host else ("0.0.0.0", args.port))
    except OSError:
        sys.exit("UDP port %d is in use. Close the other program first." % args.port)
    for sock in (outside, game):
        sock.setblocking(False)
    stun = find(args.stun or STUN)
    if not stun:
        sys.exit("No internet connection, or no name server.")
    typed = queue.Queue()

    def listen():
        for line in sys.stdin:
            if line.strip():
                typed.put(line)

    print("Looking up your public address...", flush=True)
    link = Direct(outside, game, ("127.0.0.1", args.port) if host else None, stun, lambda text: print(text, flush=True))
    threading.Thread(target=listen, daemon=True).start()
    asked = told = False
    try:
        while True:
            link.step(0.02 if not link.connected else 0.5)
            if link.address and not asked:
                asked = True
                print("Paste the other side's code here and press Return:", flush=True)
            while not typed.empty():
                link.set_peer(typed.get())
            if link.connected and not told:
                told = True
                print("The friend is the next player in the lobby." if host else
                      "On the 3DS, enter this address: %s" % (own_address() + ("" if args.port == GAME_PORT else ":%d" % args.port)), flush=True)
    except KeyboardInterrupt:
        print("\nStopped.")


if __name__ == "__main__":
    main()
