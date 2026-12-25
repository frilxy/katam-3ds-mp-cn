#!/usr/bin/env python3
"""Echo UDP packets on this Mac only, to test sockets inside the emulator.
usage: udp_echo.py PORT SECONDS"""
import socket, sys, time
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("127.0.0.1", int(sys.argv[1])))
end, seen = time.monotonic() + float(sys.argv[2]), {}
while (left := end - time.monotonic()) > 0:
    s.settimeout(left)
    try:
        data, who = s.recvfrom(2048)
    except TimeoutError:
        break
    s.sendto(data, who)
    seen[who] = seen.get(who, 0) + 1
for who, n in seen.items():
    print(f"{who[0]}:{who[1]} {n} packets")
