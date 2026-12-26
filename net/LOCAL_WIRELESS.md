# Local wireless: design

2 to 4 New 3DS consoles in one room, without router or internet. Not built yet.
Internet play stays as it is; only the way packets travel changes.

Labels: **[header]** read in the installed libctru headers, library or its `uds` example.
**[sim]** measured in `tests/test_sim.c`. **[calc]** calculated. **[assumed]** not checked.

## In short

| Question | Decision |
|---|---|
| Service | `uds` (`nwm::UDS`), the console's own local wireless |
| Server's part | One console hosts. It runs the relay in C, next to its own game |
| Protocol | `docs/PROTOCOL.md` unchanged, one UDS node instead of one IP address |
| Finding a game | "Host" or "Join" and a list of nearby games. Nothing is typed |
| Host leaves | The game ends for everyone, with a message |
| Rollback | Same code and limits as online |

## Service and limits

- `udsCreateNetwork` / `udsScanBeacons` / `udsConnectNetwork`, then `udsSendTo` and
  `udsPullPacket`. Sending to one node or to all is possible. [header]
- Largest frame 0x5C6 = 1478 bytes. Our largest packet is 1200, so nothing is split. [header]
- Up to 16 nodes. We create the network with `max_nodes` = 4. The host is always node 1. [header]
- Received frames wait in a buffer in shared memory, by default 0x2E30 = 11,824 bytes for all
  senders together. What happens when it is full is not documented; we treat it as loss. [header]
  The simulation with a buffer of this size, read once per frame, passes every test. [sim]
- `udsSendTo` returns 0xC86113F0 when a frame could not be sent right now. That is not an error:
  count it as a lost packet. [header]
- No rate limit is documented. The limit is time on the air, see "Load".
- `udsInit` claims the wireless hardware for local communication (`NDMU_EnterExclusiveState`).
  [header] So there is no internet meanwhile: no online play and no log link to a computer.
  Logs go to the SD card. Call `socExit` before `udsInit`. [assumed]
- The installable app must list `nwm::UDS` in its service access; it does not yet. `ndm:u` is there.

## Who plays the server's part

**One console hosts.** The alternative, every console sending to all others, saves one hop but
needs new rules for who starts, who shares the save, and on which frame a player who left becomes
computer-controlled. The relay already answers all of that, and all tests cover it.

- The host runs the relay as a plain C module, `net/host.c`, without sockets or threads.
  `tests/relay.c` is the starting point. Missing there: the 15 second rules for a stuck player or
  save transfer, and saying BYE to everyone when it closes. The rules for unconfirmed players can
  stay out: a UDS node cannot be forged as easily as an IP address. [assumed]
- Before use, `server/tests` must pass against `host.c` too, through the same small adapter that
  already loads the C client into Python.
- The host's own client talks to the relay in memory, with no delay.
- The host is the first to join, so it has slot 1, is the leader and its save is used.
- **The relay runs once per frame,** right after the host has read its packets. A thread that
  forwards at once would save one frame of rollback, and there are no stalls either way, see "Delay". Not worth the
  risk in the first version.

## Transport

`transport.h` is the seam: `send`, `recv`, `close`. Two new files, used only on the 3DS:

- `uds_client`: one node to send to (the host), one bind to read from.
- `uds_host`: a mailbox for its own client, node ids as addresses for the relay.

**Several packets in one frame.** The host collects what it has for one node in a tick and sends
it as one UDS frame: `u16 length, packet, u16 length, packet, ...`, at most 1478 bytes. The client
side takes it apart in `recv`. This halves the number of frames for 4 players. Clients send at
once and do not collect: their input leaves before the frame is simulated, as online.

Changes in the app, small and later: `NifConnect` gets a kind (internet, host, join) and the
chosen network; `net_real.c` holds a `kn_transport` instead of a `kn_udp`; the error texts must
not mention an address; the shell starts `uds` instead of the socket service.

## Finding and joining

1. **Host:** creates the network with our fixed `wlancommID`, `id8` = protocol version and a fixed
   passphrase. The ID is derived from the title's unique ID, so that no other game uses it.
2. The network's application data (at most 200 bytes [header]) holds: magic, protocol version,
   first 8 bytes of ROM hash and build hash, host's nametag, players present, state.
   The host updates it on every change.
3. **Join:** scans about once a second and lists `<nametag>'s game  2/4`. A game with another ROM
   or build is shown greyed out, with the reason. One press of A joins.
   Scanning takes an unknown time and must not hold up the menu: it runs in its own thread.
4. After connecting, the normal HELLO follows. The full hashes are still compared.
5. When the game starts, the host blocks new connections (`udsSetNewConnectionsBlocked`).

## Leaving

- **A player leaves:** BYE as online. That Kirby becomes computer-controlled on the same frame.
- **A player vanishes:** `udsWaitConnectionStatusEvent` reports a lost node. The host then acts as
  if a BYE had arrived. This should avoid the 5 second stall that online play has. How fast the
  event comes is not known.
- **The host leaves:** BYE to all, then `udsDestroyNetwork`. Everyone sees "The host ended the
  game." If it vanishes, clients notice by the same event or after 5 seconds. The network itself
  ends with the host, so moving the session to another console means a new network and a new scan.
  That is possible, because every console has the full state, but not in the first version.
- **Closing the lid or the HOME Menu:** as online, the others stall and drop the player after
  5 seconds. [assumed]

## Delay

Assumed: 3 ms +-2 per hop, now and then up to 40 ms more. Players on two clients are two hops
apart. 4 players, 10 minutes per case [sim]:

| Forwarding | Loss | Average replay | Deepest | Stalls |
|---|---|---|---|---|
| At once (own thread) | 1% | 2.0 frames | 5 | 0 |
| At once | 5% | 2.1 | 5 | 0 |
| Once per frame | 1% | 3.0 | 6 | 0 |
| Once per frame | 5% | 3.1 | 10 | 0 |

About one of these frames is there because only every third frame is saved. Online play over a
distance needs far more, so local play should be the easy case if the assumptions hold.

## Load

INPUT is 42 bytes plus 2 per frame not yet acknowledged, about 50 locally. [calc]

| Players | Frames on the air per second | With several packets per frame |
|---|---|---|
| 2 | 120 | 120 |
| 3 | 360 | 240 |
| 4 | 720 | 360 |

If the hardware used only 2 Mbit/s, a small frame would take about 1 ms with everything around
it: 720 per second would fill about 70% of the time, 360 about 45%. At 11 Mbit/s it is about half
of that or less. [calc, the rate is assumed] So collecting packets is part of the first version.

**Processor:** every `udsSendTo` and `udsPullPacket` is one call into the system. [header] It
waits on the calling thread, so on core 0, at the start of the frame. With 4 players the host makes
3 sends and at least 4 pulls per frame, a client 1 and 2. The system's own work for wireless
runs on core 1. [assumed] The time of one call is not known and decides whether the calls need a
thread on core 2. The host should be the console with the most time left; all are the same model,
so nothing depends on who hosts.

## Measure first, on two consoles

One small test program, before any of the above is written. In this order:

1. Does `udsInit` work in the installed app, with the clock and L2 settings the game uses?
2. Time of one `udsSendTo` (50 and 1200 bytes) and one `udsPullPacket` (empty and full):
   average, 99%, worst. **Budget: 0.5 ms per frame in total on the host.** Above that: a thread.
3. 60 frames per second in both directions for 10 minutes: round trip (median, 99%, worst),
   loss, repeats, wrong order. 1 m and 5 m apart, and next to a busy Wi-Fi network.
4. The same with 180 and 360 frames per second from the host, and with 600 bytes. At which rate
   does loss begin?
5. Can a client reach another client directly, and is that one hop or two?
6. Time of a scan, time to connect, time until a vanished console is reported.
7. Lid closed for 3 seconds, and HOME Menu for 3 seconds: does the connection survive?

If the 99% round trip is under 30 ms and loss under 2%, the design above stands. Then add the
measured numbers as a profile in `tests/link.h`, write `host.c`, and test it on the computer before
the first game on consoles. Items 3 and 4 with 3 and 4 consoles follow later.

## Where net/ assumes UDP or an address

| Place | Assumption | For local wireless |
|---|---|---|
| `udp.c`, `udp.h` | Everything about sockets and IPv4 | Not used |
| `proto.h` `KN_DEFAULT_PORT` | A port | Not used |
| `proto.h` `KN_MAX_DATAGRAM` = 1200 | Fits an internet path | Fits a UDS frame |
| HELLO padded to 128 bytes | Protects others from forged addresses | Harmless |
| `client.c`, `rollback.c`, `session.c` | Nothing: bytes in, bytes out, a clock | Unchanged |
| `server/` | UDP and addresses throughout | Not used; `host.c` instead |

`test_sim`, `test_client` and `test_rollback` run without any socket. `test_sim ... queued` runs all
cases through a `kn_transport` that behaves like the UDS buffer; the bots use the UDP one.
