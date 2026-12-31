# Local wireless

2 to 4 consoles in one room, New and Old 3DS mixed, without router or internet. Tested on the computer
and played between two consoles; the times are in "Measured on two consoles". Three and four consoles have not been tried.
Internet play stays as it is; only the way packets travel changes.

| Where | What |
|---|---|
| `host.c` | the server's part, for the console that hosts. No sockets, clock, threads or allocation |
| `ctr/source/console/uds_link.c`, `uds_frame.c` | finding a game, the network, several packets in one frame |
| `ctr/source/net_real.c` | puts them together behind `net_if.h` |

Labels: **[header]** read in the installed libctru headers, library or its `uds` example.
**[console]** measured on two consoles. **[sim]** measured on the computer in `tests/test_sim.c`,
`test_sim 12000 local`. **[calc]** calculated. **[assumed]** not checked.

## In short

| Question | Decision |
|---|---|
| Service | `uds` (`nwm::UDS`), the console's own local wireless |
| Server's part | One console hosts. It runs the relay in C, next to its own game |
| Protocol | `docs/PROTOCOL.md` as online (version 3), one UDS node instead of one IP address |
| Finding a game | "Host" or "Join" and a list of nearby games. Nothing is typed |
| Host leaves | The game ends for everyone, with a message |
| Rollback | Same code as online. Each console has its own limit: a New 3DS 12 frames, an Old one 8. It tells the others 4, so that they run ahead of it and it has little to correct |
| Who hosts | Anyone. A New 3DS has more time left for it |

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
- The installable app must list `nwm::UDS` in its service access, and does. It works in the installed app. [console]

## Who plays the server's part

**One console hosts.** The alternative, every console sending to all others, saves one hop but
needs new rules for who starts, who shares the save, and on which frame a player who left becomes
computer-controlled. The relay already answers all of that, and all tests cover it.

- The host runs `host.c`. `server/tests/test_host.py` runs the server's own tests against it. Left out are only
  those about addresses that change or are forged, about the log, and two that look inside the server.
  `test_sim`, `test_client` and `test-core` play all their games through it as well.
- The host is the first to join, so it has slot 1, is the leader and its save is used.
- **The host's own packets do not wait.** Its client hands them straight to the relay, and the input is on the
  air before its frame is simulated. What the relay has for this client goes through a mailbox in memory.
- **For everybody else the relay runs once per frame,** on the main thread, right after the console has
  fetched its packets, and again every millisecond while the host itself waits for somebody's buttons. Passing on at once would need a thread, on an Old 3DS on the same core as the game, and
  saves at most one replayed frame, see "Delay".
- **Latency on the screen:** the host shows 0. The others' values include the wait for the next frame on both sides,
  so up to about 35 ms are normal here.
- The relay stands still when the host does. More than 12 seconds without a frame, for example while something
  loads, and the others drop out.

## Transport

`transport.h` is the seam: `send`, `recv`, `close`. `uds_link.h` offers it twice: `uds_client()`, one node to
send to (the host), and `uds_host()`, the mailbox for the host's own client. The relay uses node numbers as addresses.

**Several packets in one frame.** What the host has for one node is collected until the relay's turn ends, or
until its own input goes out right after that, and sent as one UDS frame: `u16 length, packet, u16 length, packet, ...`, at most
1478 bytes. The other side takes it apart in `recv`. Clients send at once and do not collect: their input leaves
before the frame is simulated, as online.

## Finding and joining

1. **Host:** creates the network with our fixed `wlancommID`, `id8` = protocol version and a fixed
   passphrase. The ID is derived from the title's unique ID, so that no other game uses it.
2. The network's application data (at most 200 bytes [header]) holds: magic, protocol version,
   first 8 bytes of ROM hash and build hash, host's nametag, players present, state.
   The host updates it on every change.
3. **Join:** scans about once a second and lists `<nametag>'s game  2/4`. A game with another ROM
   or build is shown greyed out, with the reason. One press of A joins.
   One look takes 350 to 393 ms [console] and must not hold up the menu: it runs in its own thread.
4. After connecting, the normal HELLO follows. The full hashes are still compared.
5. When the game starts, the host blocks new connections (`udsSetNewConnectionsBlocked`).

## Leaving

- **A player leaves:** BYE as online. That Kirby becomes computer-controlled on the same frame.
- **A player vanishes:** `udsWaitConnectionStatusEvent` reports a lost node. The host then acts as
  if a BYE had arrived (`kn_host_lost`). This avoids the 12 second stall that online play has: after a
  goodbye the other side knows it within 19 ms, after HOME or sleep within 0.1 s. [console] How long it takes when a
  console is switched off or carried away has not been measured. There is no second chance: to the firmware the connection is over, new ones are
  blocked during the game, and a node that is only quiet for a moment is not reported. [assumed]
- **The host leaves:** BYE to all, then `udsDestroyNetwork`. Everyone sees "The host ended the
  game." If it vanishes, clients notice by the same event or after 12 seconds. The network itself
  ends with the host, so moving the session to another console means a new network and a new scan.
  That is possible, because every console has the full state, but not in the first version.
- **Closing the lid or the HOME Menu:** as online, the console says goodbye at once. The system ends the network
  then in any case, even if the program holds on to it. [console]

## Delay

Simulated with 3 ms +-2 per hop, now and then up to 40 ms more, chosen before anything was measured. The consoles
need about 1.6 ms per hop, and about one frame in 100 comes a refresh late, so the simulation is the harder case.
Players on two clients are two hops apart. New: limit 12, Old: limit 8, told as 4. Every game below runs at full speed (59.7) with practically no stalls,
also with 5% loss. Average frames replayed per correction, at 1% loss [sim]:

| Host | Others | Passed on at once: New, Old | Once per frame: New, Old | Twice per frame: New, Old |
|---|---|---|---|---|
| New | New | 2.0 | 2.0 | 2.0 |
| New | 3 New | 2.0 | 2.0 | 2.0 |
| New | Old | 3.0, 1.2 | 4.0, 1.2 | 3.0, 1.3 |
| Old | New | 2.9, 1.3 | 4.0, 1.4 | 3.0, 1.2 |
| New | 2 New, Old | 2.4, 1.5 | 2.8, 1.5 | 2.6, 1.3 |
| Old | 3 New | 2.3, 1.5 | 3.2, 1.6 | 2.4, 1.5 |
| New | New, 2 Old | 2.7, 2.0 | 3.4, 2.9 | 2.9, 2.0 |
| Old | 3 Old | 2.0 | 2.0 | 2.0 |

- One of these frames is there because only every third frame is saved.
- The New ones correct deeper beside an Old one, because they run a little ahead of it (planned lead).
- An Old one alone among New ones corrects 0.1 to 1.2 times a second. Two or more Old ones wait for each other's
  buttons like any others: 6 corrections a second with two, 16 with four, 2 to 3 frames each. That many pictures
  a second an Old one leaves out if it does not draw in a tick with a correction.
- Deepest correction of an Old one: 5 frames, 8 with 5% loss. The limit of 8 allows 10 (`rollback.h`).

## Load

INPUT is 42 bytes plus 2 per frame not yet acknowledged, about 50 locally. [calc]

| Players | Frames on the air per second | With several packets per frame |
|---|---|---|
| 2 | 120 | 120 |
| 3 | 360 | 240 |
| 4 | 720 | 360 |

If the hardware used only 2 Mbit/s, a small frame would take about 1 ms with everything around
it: 720 per second would fill about 70% of the time, 360 about 45%. At 11 Mbit/s it is about half
of that or less. [calc, the rate is assumed] So packets are collected. `test-local` checks these numbers.

**Processor:** every `udsSendTo` and `udsPullPacket` is one call into the system, [header] and the thread that makes it
waits. With 4 players the host makes 3 sends and at least 4 pulls per frame, a client 1 and 2. For an Old one as a
client that was 2.0 ms per frame on average, up to 5.3. [console] The time does not depend on the size, so it is work
inside the system and not the radio; that work runs on core 1. [assumed] So the calls have a thread of their own on
core 0, more urgent than the game: the frame leaves at the same moment, and the game goes on during the call. On the
computer, with calls as slow as measured, the game then waits less than 0.6 ms per frame. How much it gains on a
console has not been measured. As a host for three others an Old one would make the most calls, so a New 3DS
should host whenever one takes part. [assumed]

## Measured on two consoles

A New one hosting, an Old one as the client, next to each other, with the page "wireless test" (`uds_measure.c`).
All of this is [console].

| What | Result |
|---|---|
| There and back, with the calls on both sides | half under 3.3 ms; 99% under about 20 ms: one in 100 comes a refresh late |
| Lost, host to client | 1.0 to 2.4%, the same from 60 to 360 frames a second and from 50 to 1200 bytes |
| Lost, client to host | none of 2875 |
| Twice, out of order, refused or "not now" | never |
| One send, 50 or 1200 bytes | New 0.23 to 0.32 ms, Old 0.85 to 1.66 ms |
| One fetch / nothing there | New 0.07 / 0.03 ms, Old 0.15 to 0.58 / 0.10 to 0.19 ms |
| Open a network / look / connect / free the hardware | 1000 / 350 to 393 / 197 to 234 / 116 ms |
| The other side learns that one leaves | after 18 to 19 ms |
| HOME or sleep | the system ends the network at once; the host learns it within 0.1 s |

In a whole game between the same two, still without the thread for the calls: 17 to 20 ms of latency on the screen, no
corrections on the Old one, few on the New one, which is what the simulation says for one Old and one New.

**Not measured yet:**

- What the thread for the calls gains: the page has a step for it.
- Three and four consoles: loss, and whether the air has room for them. The rates of up to 360 frames a second above
  came from one host to one client.
- An Old one as the host, distance, and a busy Wi-Fi network nearby.
- Whether a client reaches another client directly. Nothing needs it.
- Whether the connection survives a closed lid if the program refuses to sleep.

## Where net/ assumes UDP or an address

| Place | Assumption | For local wireless |
|---|---|---|
| `udp.c`, `udp.h` | Everything about sockets and IPv4 | Not used |
| `proto.h` `KN_DEFAULT_PORT` | A port | Not used |
| `proto.h` `KN_MAX_DATAGRAM` = 1200 | Fits an internet path | Fits a UDS frame |
| HELLO padded to 128 bytes | Protects others from forged addresses | Harmless |
| `client.c`, `rollback.c`, `session.c` | Nothing: bytes in, bytes out, a clock | Unchanged |
| `server/` | UDP and addresses throughout | Not used; `host.c` instead |

`make -C net test-local` plays whole games of `net_real.c` in 2 to 4 processes over a made-up wireless network.
`test_sim`, `test_client` and `test_rollback` run without any socket. `test_sim ... queued` runs all
cases through a `kn_transport` that behaves like the UDS buffer; the bots use the UDP one.
