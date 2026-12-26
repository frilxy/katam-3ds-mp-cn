#!/usr/bin/env python3
"""The real server for a test with emulators: always the same seed, and a proxy that delays and loses packets.

usage: play_server.py <port> <seed> [delay ms, player to player, one way] [jitter ms] [loss %]
Only on 127.0.0.1. Stops on SIGINT or SIGTERM.
"""
import pathlib, signal, sys

HERE = pathlib.Path(__file__).resolve().parent
port, seed, *net = [float(x) if "." in x else int(x) for x in sys.argv[1:]]
sys.path[:0] = [str(HERE), str(HERE.parent.parent / "server")]
import katam_server

katam_server.Relay.random_u32 = lambda self: seed
signal.signal(signal.SIGTERM, lambda *_: signal.raise_signal(signal.SIGINT))
inner = port + 1 if net and any(net) else port
if inner != port:
    from net_proxy import Proxy
    Proxy(inner, *(net + [0, 0, 0])[:3], port=port).start()
sys.exit(katam_server.main(["--bind", "127.0.0.1", "--port", str(inner)]))
