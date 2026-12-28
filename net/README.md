# net

Client, session and rollback code for online play: portable C without sockets, clocks or allocation in the core.
How it works is at the top of `session.h` and `rollback.h`; the protocol is in [docs/PROTOCOL.md](../docs/PROTOCOL.md).
`host.c` is the server's part for a console that hosts over [local wireless](LOCAL_WIRELESS.md); the tests here use it as their server.

| Command | Checks |
|---|---|
| `make -C net test` | the code with a small stand-in game over simulated links; `test_sim 12000 mixed`: consoles that can go back less far than others, `test_sim 12000 local`: local wireless; `test_udp`: real sockets, and the new one after a silence |
| `make -C net mutants` | that those tests catch planted bugs |
| `make -C net test-server` | headless clients against the real server on loopback |
| `make -C net test-local` | the app's `net_real.c` in 2 to 4 processes over a made-up local wireless network |
| `make -C net test-core` | the real game: 2 to 4 cores online, compared frame by frame with a run without a network, and how far things jump on the screen after a correction (also the last fights; needs `build/core`; `PLAY=300` seconds per case, `SEED=2`) |
