#!/usr/bin/env python3
"""Can this computer reach the co-op server, and how good is the connection?

    python3 katam_check.py <ip>[:port]

Python 3.8+, no extra packages. Takes about 10 seconds. It does not join: it sends the
server's "hello" with a protocol version that no game uses, which the server answers with a
refusal. That takes no player slot and does not disturb a running game. It contacts the
given address and nothing else.
"""
import argparse
import ipaddress
import math
import secrets
import select
import socket
import struct
import sys
import time

DEFAULT_PORT = 27885
HELLO, REFUSE = 1, 3
SMALL = 128                 # bytes; the server ignores anything shorter
LARGE = 1054                # the largest packet the game sends: a piece of the save
REFUSE_SIZE = 86
PER_SECOND = 10             # fixed, so that this cannot be used to flood a server
LARGE_EVERY = 10            # one probe in ten is large
CONTACT_WAIT = 5.0          # how long the game itself waits, too
LAST_WAIT = 1.0
FRAME_MS = 1000 / 60


def probe(nonce, size):
    head = struct.pack("<4sBBBBQ", b"KAMP", 0, HELLO, 0xFF, 0, 0)
    return (head + struct.pack("<I", nonce)).ljust(size, b"\0")


def answered_nonce(data):
    """The nonce of a valid answer to a probe, else None."""
    if len(data) != REFUSE_SIZE or data[:4] != b"KAMP" or data[5] != REFUSE:
        return None
    return struct.unpack_from("<I", data, 16)[0]


class Line:
    """The connection to one server."""

    def __init__(self, ip, port):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.connect((ip, port))   # replies from anyone else are ignored
        self.sock.setblocking(False)
        self.waiting = {}               # nonce -> (time sent, size)
        self.answers = []               # (size, milliseconds)
        self.sent = {SMALL: 0, LARGE: 0}
        self.closed_port = 0            # "nothing listens there" messages
        self.strange = 0

    def send(self, size):
        nonce = secrets.randbits(32)
        self.sent[size] += 1
        self.waiting[nonce] = (time.perf_counter(), size)
        try:
            self.sock.send(probe(nonce, size))
        except ConnectionRefusedError:
            self.closed_port += 1
        except OSError:
            pass

    def listen(self, seconds, until_answer=False):
        end = time.perf_counter() + seconds
        while True:
            left = end - time.perf_counter()
            if left <= 0 or (until_answer and self.answers):
                return
            if not select.select([self.sock], [], [], left)[0]:
                return
            try:
                data = self.sock.recv(2048)
            except ConnectionRefusedError:
                self.closed_port += 1
                continue
            except OSError:
                continue
            now = time.perf_counter()
            sent = self.waiting.pop(answered_nonce(data), None)
            if sent:
                self.answers.append((sent[1], 1000 * (now - sent[0])))
            else:
                self.strange += 1

    def forget(self):
        self.waiting.clear()
        self.answers.clear()
        self.sent = {SMALL: 0, LARGE: 0}

    def times(self, size):
        return sorted(ms for s, ms in self.answers if s == size)


def reach(line):
    """True once the server has answered."""
    end = time.perf_counter() + CONTACT_WAIT
    while time.perf_counter() < end and line.closed_port < 2:
        line.send(SMALL)
        line.listen(0.5, until_answer=True)
        if line.answers:
            return True
    return False


def measure(line, seconds):
    line.forget()
    start = time.perf_counter()
    for i in range(int(seconds * PER_SECOND)):
        line.send(LARGE if i % LARGE_EVERY == LARGE_EVERY // 2 else SMALL)
        line.listen(max(0.0, start + (i + 1) / PER_SECOND - time.perf_counter()))
    line.listen(LAST_WAIT)


def verdict(one_way, loss):
    """(word, explanation). The limits come from the design: 12 frames of rollback at most."""
    if one_way <= 50 and loss <= 2:
        return "VERY GOOD", "The other Kirbys should look almost like in the offline game."
    if one_way <= 134 and loss <= 5:
        return "GOOD", ("Your own Kirby responds at once. The other Kirbys may shift a little when "
                        "they change direction.")
    if one_way <= 200 and loss <= 15:
        return "PLAYABLE", ("Your own Kirby responds at once. Other Kirbys and enemies they hit "
                            "will jump now and then.")
    return "POOR", "The game will often pause to wait for the other players."


def causes(ip):
    address = ipaddress.IPv4Address(ip)

    def in_net(network):
        return address in ipaddress.IPv4Network(network)

    home = any(map(in_net, ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16")))
    shared = in_net("100.64.0.0/10")
    return [
        "The server is not running. Ask the host to look at its window.",
        "The address is wrong. Compare it with the host's public address."
        + (" This one only works inside the host's own home." if home else ""),
        "The port is not forwarded. The host's router must send UDP port %d to the computer that "
        "runs the server: UDP, not TCP.",
        "A firewall blocks it, on the host's computer, on the host's router, or on this network "
        "(offices, schools and hotels often do).",
        "The host's provider shares one public address between customers (carrier-grade NAT). "
        "Then forwarding cannot work, and someone else should host."
        + (" The address you typed is of that kind." if shared else ""),
        "You are in the same home as the server but typed its public address. Many routers do not "
        "support that. Use the address the server shows for the home network.",
    ]


def report_failure(line, ip, port):
    print("RESULT: the server at %s, port %d, did not answer." % (ip, port))
    print()
    if line.closed_port:
        print("A computer at that address said that nothing is listening on this port. So the")
        print("server is probably not running, or it uses another port.")
        print()
    elif line.strange:
        print("Something answered, but it is not this game's server. Check address and port.")
        print()
    print("Likely causes, most common first:")
    for number, text in enumerate(causes(ip), 1):
        print("  %d. %s" % (number, text % port if "%d" in text else text))


def report(line):
    small, large = line.times(SMALL), line.times(LARGE)
    sent = line.sent[SMALL]
    loss = 100 * (1 - len(small) / sent)
    print("RESULT: the server can be reached from here.")
    print()
    if small:
        middle = small[len(small) // 2]
        slow = small[min(len(small) - 1, math.ceil(0.95 * len(small)) - 1)]
        print("  Round trip     %.0f ms" % middle)
        print("  Jitter         %.0f ms (how much later the slowest packets arrive)"
              % (slow - middle))
    print("  Loss           %.0f%% (%d of %d packets did not come back)"
          % (loss, sent - len(small), sent))
    if large:
        print("  Large packets  arrive (%d bytes, %d of %d)"
              % (LARGE, len(large), line.sent[LARGE]))
    else:
        print("  Large packets  DO NOT ARRIVE (%d bytes, 0 of %d)" % (LARGE, line.sent[LARGE]))
    print()
    if not small:
        print("The connection broke off during the test. Try again.")
        return 1
    if not large:
        print("Joining will work, but the game cannot start: the save is sent in large packets.")
        print("A VPN or an unusual internet line can cause this. Try without the VPN.")
        return 1
    word, text = verdict(slow / 2, loss)
    print("Estimate for playing with someone in the server's home: %s" % word)
    print("  About %.0f ms, or %.0f frames, one way. %s"
          % (slow / 2, math.ceil(slow / 2 / FRAME_MS), text))
    print("  Playing with someone in a third place? Let them run this too and add both one-way")
    print("  times. Up to 134 ms is good, up to 200 ms is playable.")
    print("  This is an estimate from this computer. Wi-Fi on the 3DS may be slower.")
    return 0


def address(text):
    ip, colon, port = text.partition(":")
    try:
        ipaddress.IPv4Address(ip)
        port = int(port) if colon else DEFAULT_PORT
        if not 1 <= port <= 65535:
            raise ValueError
    except ValueError:
        raise argparse.ArgumentTypeError(
            "%r is not an address like 203.0.113.7 or 203.0.113.7:27885" % text)
    return ip, port


def seconds(text):
    value = int(text)
    if not 3 <= value <= 30:
        raise argparse.ArgumentTypeError("choose 3 to 30 seconds")
    return value


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Checks whether the co-op server can be reached from this computer. "
                    "It does not join and does not disturb a game.")
    parser.add_argument("address", type=address, metavar="ip[:port]",
                        help="the server's address, for example 203.0.113.7")
    parser.add_argument("--seconds", type=seconds, default=10,
                        help="length of the measurement, 3 to 30 (default 10)")
    args = parser.parse_args(argv)
    ip, port = args.address
    print("Calling %s, UDP port %d..." % (ip, port), flush=True)
    try:
        line = Line(ip, port)
    except OSError as error:
        print("This computer has no way to that address: %s" % error.strerror)
        return 1
    try:
        if not reach(line):
            report_failure(line, ip, port)
            return 1
        print("It answers. Measuring for %d seconds..." % args.seconds, flush=True)
        measure(line, args.seconds)
        print()
        return report(line)
    except KeyboardInterrupt:
        print("\nStopped.")
        return 1


if __name__ == "__main__":
    sys.exit(main())
