# Relay protocol, version 3

"Server" below is `server/katam_server.py`, or `net/host.c` on a console that hosts over local wireless
(`net/LOCAL_WIRELESS.md`). There a node number takes the place of the address; it never changes.

UDP, one port (default 27885). All integers little-endian. Max datagram 1200 bytes.
Slots are 0..3 on the wire, shown to people as players 1..4. Frame numbers are u32, from 0.
The server is Python 3 stdlib (`server/`); the client is C (`net/`). This file is the contract:
change it first, then both sides.

## Header (16 bytes, every packet)

| off | type | field |
|---|---|---|
| 0 | u8[4] | magic `KAMP` |
| 4 | u8 | version = 3 |
| 5 | u8 | type |
| 6 | u8 | sender slot; 0xFF for the server or before a slot is assigned |
| 7 | u8 | flags = 0 |
| 8 | u64 | token; 0 in HELLO and REFUSE, otherwise the random token from WELCOME |

Drop silently: bad magic, bad length for the type, unknown type, a wrong version in anything but a HELLO, or a
HELLO with a slot other than 0xFF, a token other than 0 or a max_rollback outside 1..24. A HELLO with a wrong
version gets REFUSE. A packet whose token does not match the slot has no effect, but the server may answer it with
BYE (see Clarifications). The header, the nonce at the start of HELLO, and all of
REFUSE are the same in every version: that way a server and a client of different versions can tell each other.
A type's length must match exactly, except HELLO, which may be longer than its minimum. INPUTS is refused as a
whole if a slot appears twice or any of its parts would be refused as an INPUT.

A valid token from a new address (NAT rebinding) is accepted and forwarded at once, but source
addresses can be forged. So the server keeps sending to the old address and sends a PING with a
random stamp to the new one. It adopts the new address when a PONG with that stamp arrives from
there. Clients must therefore answer PING in every state after WELCOME.

## Messages (body follows the header)

| type | name | dir | body |
|---|---|---|---|
| 1 | HELLO | c>s | u32 nonce; u8 rom_sha1[20]; u8 build_hash[16]; u8 tag_len; u8 tag[12]; u8 max_rollback (1..24); zero padding to at least 128 bytes in total |
| 2 | WELCOME | s>c | u32 nonce; u8 slot; u8 max_players=4 (token is in the header) |
| 3 | REFUSE | s>c | u32 nonce; u8 reason; u8 text_len; u8 text[64] |
| 4 | LOBBY | s>c | u32 seq; u8 state; u8 present_mask; u8 leader_slot; u8 loaded_mask; then 4 x {u8 tag_len; u8 tag[12]}; u16 ping_ms[4]; u32 desync_frame; u8 colour[4]; u16 colour_seq[4]; u16 treasures_seq[4]; u8 has_treasures; u8 treasures[36] |
| 5 | PING | both | u32 stamp |
| 6 | PONG | both | u32 stamp (echo) |
| 7 | START_REQ | c>s | u32 save_len; u32 save_crc32 |
| 8 | SAVE_CHUNK | both | u32 save_crc32; u32 save_len; u16 index; u16 count; u16 data_len; data (1024 bytes, last may be shorter) |
| 9 | SAVE_ACK | both | u32 save_crc32; u8 bitmap[16] (bit i of byte i/8 = chunk i held) |
| 10 | START | s>c | u32 game_id; u32 seed; u8 player_mask; u8 pad[3]; u32 save_crc32; u8 max_rollback[4]; u8 colour[4] |
| 11 | START_ACK | c>s | u32 game_id |
| 12 | INPUT | c>s>c | u32 game_id; u32 first_frame; u32 ack[4]; i8 advantage; u8 count (1..64); u16 keys[count] |
| 13 | DROP | s>c | u32 game_id; u32 cpu_frame; u32 first_frame; u8 slot; u8 reason; u8 count (0..64); u16 keys[count] |
| 14 | DROP_ACK | c>s | u32 game_id; u8 slot |
| 15 | CHECKSUM | c>s | u32 game_id; u32 frame; u64 hash |
| 16 | DESYNC | s>c | u32 game_id; u32 frame; u8 present_mask; u8 pad[3]; u64 hash[4] |
| 17 | BYE | both | u8 reason |
| 18 | INPUTS | s>c | u32 game_id; u8 count (1..3); then for each player: u8 slot; and an INPUT body without its game_id |
| 19 | COLOUR | c>s | u16 seq; u8 colour |
| 20 | TREASURES | c>s | u16 seq; u8 has_treasures; u8 treasures[36] |

REFUSE reasons: 1 protocol version, 2 wrong ROM, 3 wrong build, 4 session full,
5 game already started, 6 bad nametag. LOBBY states: 0 waiting, 1 sending save, 2 in game.

## Joining

- Client repeats HELLO every 250 ms. A repeat of the same nonce from the same address gets the same
  WELCOME, not a second slot. The server never replies to a HELLO shorter than 128 bytes.
- A client is **unconfirmed** until its first valid packet with the token, so it should PING as soon
  as it has the WELCOME. Until then it gets only WELCOME, is not in LOBBY, does not fix the hashes,
  and repeated HELLOs do not extend its time. Its slot is held for 2 s. After that, or when no other
  slot is free, the slot may go to someone else. If its slot is taken, the game has started or the
  hashes no longer match when its first packet arrives, it gets BYE reason 4.
- The first confirmed client fixes the ROM and build hashes; the server resets them when it becomes
  empty.
- Nametag: 1..12 bytes of UTF-8, no leading or trailing space. Each character is either from `A-Z a-z 0-9 space - _ .` or a CJK Unified Ideograph supported by the client's bundled font (this fork: the 12px graphical font). Older servers accept only the ASCII set.
- max_rollback is the number of frames that the others are to plan with for this console. It may be lower than what the
  console can really go back. Only the pacing and the sending over slow connections use it. The server only passes it
  on, in START.
- Lowest free slot is assigned. The leader is the lowest occupied slot; only it may START_REQ, and
  only with 2 or more players present.
- LOBBY is sent on every change and every 250 ms. Clients use the newest seq.
- Both sides PING once a second, the server for the first time as soon as a client is confirmed. During the game either
  side may PING up to every 250 ms while something takes too long (see Slow connections). A client
  whose PING has no answer for 1 s, or that has heard nothing for 1 s before the game, sends one every 250 ms, so that
  the server soon learns a new address and one lost PING does not look like a dead connection.
- **Timeout** with nothing received: 12 s in the game and while the save is sent, 5 s while joining and in the lobby.
  A silence that began in the lobby still counts as one after START_REQ, so a player who is gone holds up the start for
  5 s at most.
- **New socket:** a client on the internet that has heard nothing for 2 s, or whose PINGs stay unanswered for so long,
  opens a new UDP socket, and again every 2.5 s, because the old one may be dead after the Wi-Fi was lost, perhaps in
  one direction only. It sends on the new one and reads the last one that worked as well, until a new one has received
  something. To the server this is a player with
  a new address: it follows only a packet with the right token, and only after the new address has answered its PING.

## Latency of the players

For display only: it never influences inputs, pacing, snapshots or checksums.

- The server measures the round trip to each client with its own PINGs and puts all values in LOBBY, which it also
  sends during the game. ping_ms[slot] is in milliseconds; 0xFFFF = not measured yet, or nobody in that slot.
- The stamp in the server's PING is random. A PONG counts only if its stamp was sent to that client, only once, and
  only within 12 s. Values are smoothed: (3 x old + new) / 4.
- Clients show ping_ms for the others and their own measurement, which takes the same way, for themselves.
- On a console that hosts over local wireless the host's own value is 0.

## Colours and the Collection Room

In the lobby everybody can look at the game's Collection Room with what the leader's save has unlocked, and choose a
spray paint for their own Kirby.

- treasures is `gTreasures` of the game, byte for byte. Bit n of the u32 at byte 20 is spray paint n, 0..13.
  has_treasures is 0 while the leader has not chosen a save; the 36 bytes are 0 then and mean nothing.
- colour is 0..23, or 0xFF for the slot's own colour. 0..13 are the game's spray paints. 14..23 are extra ones that
  everybody has from the start, whatever the treasures say and also while no save is chosen. Two players may have the same one.
- A client sends COLOUR and TREASURES the moment its choice changes, and repeats the latest one every 100 ms until
  LOBBY carries its seq in colour_seq[slot] or treasures_seq[slot]. New values also leave no more often than that.
  seq counts from 1 for every new choice of its kind and skips 0, which means none yet. The server takes only a newer
  seq (as a signed 16 bit difference), so copies and late packets do no harm.
- The server keeps what each player chose. LOBBY shows the treasures of the leader, and of each player the chosen colour
  if it is 14..23, or 0..13 and those treasures hold that paint, otherwise 0xFF. If the leader or the leader's save changes, so does this,
  and a colour that is allowed again comes back. Treasures from another player have no effect until that player leads.
  A slot without a player has colour 0xFF, and whoever comes after starts with 0xFF.
- A new colour, or new treasures of the leader, go out to everybody in a LOBBY at once. One player causes at most one
  such LOBBY in 100 ms; the latest choice of the time between follows after that.
- After START_REQ the treasures are those of the player who sends the save, also if that player leaves meanwhile. The
  leader sends START_REQ only when LOBBY has confirmed its own choices.
- **START** carries the colours as they are at that moment. Only these count for the game, on every console and until its
  end, also for a Kirby that becomes computer-controlled. COLOUR and TREASURES are ignored from then on. During the game
  LOBBY repeats the colours of START for the players still there.
- A change of colour with a newer colour_seq was chosen by the player. One with the same colour_seq comes from the
  treasures.

## Starting

1. Leader repeats START_REQ until state is 1, then uploads SAVE_CHUNKs. The server answers with
   SAVE_ACK. save_len is 1..131072.
2. Server checks the CRC, then sends the chunks to every other client, resending what is not acked.
   A SAVE_ACK with an empty bitmap asks for every chunk again, for example after a wrong CRC.
3. Once every client holds the save, the server picks game_id and seed and repeats the same START every
   100 ms to each client until its START_ACK or first INPUT.
   max_rollback[slot] is what that player's HELLO said, 0 for a slot without a player.
4. New HELLOs are refused with reason 5 from state 1 on. A client lost in state 1 is removed; the
   transfer continues if 2 or more remain, otherwise the state returns to 0.

## Playing

- INPUT carries every local frame not yet acked by all live peers, oldest first, newest last, and is
  sent every frame, unless the connection is slow. ack[s] is one past the highest contiguous frame held from slot s.
- The server checks token, game_id, count, and that the packet joins on to what it holds
  (first_frame <= next[slot]) and does not end more than 32 frames past the slowest other live
  player; clients stop at their own max_rollback. The last player left has no such limit. It stores the new inputs and
  forwards the packet at once, with the token replaced by each recipient's own token.
  A frame's first received value is final; a packet that contradicts it is dropped.
- keys uses only the low 10 bits (GBA KEYINPUT order, 1 = pressed). Other bits set: drop the packet.
- advantage is (local frame - newest frame known from the furthest-ahead peer), clamped; used for
  gentle speed correction.
- **Planned lead:** a console that can go back further runs ahead of one that can do less, by half the
  difference of the two limits, but by no more than the delay between them. Each client works this out from
  START and the acks. Local input is never delayed for it. Consoles with equal limits stay level.

## Slow connections

A connection can carry fewer packets than the game sends (about 125 a second for a console with 2 players, 185 with
3, 245 with 4). They pile up in a queue on the way, everybody waits for inputs that are seconds old, and the repeats
of the waiting consoles keep the queue full. So, on every connection:

- A client without news (no new input, no changed ack) repeats its last INPUT less and less often, at least every
  6 frames.
- A client that stalls and whose own round trip to the server is more than 100 ms above the best one sends an INPUT only
  every 2nd, 4th, 8th, 12th frame, at most as rarely as the lowest max_rollback in the game. Nothing is missing, since
  each INPUT carries all unacked inputs. When the round trip is normal again, it goes back the same way. If 4 round
  trips in a row differ by less than 40 ms meanwhile, the route is just longer: it sends every frame again at once.
- The server may do the same for a player whose connection is **jammed**: PONGs come more than 200 ms later than
  the best one, or acks of forwarded inputs more than 500 ms later, and the client was not silent in between. That player then
  gets the latest INPUT of all others in one INPUTS packet, at most every frame, then every 2nd, 4th, 8th, 12th,
  and LOBBY once a second unless something in it changed. A client treats each part of INPUTS exactly like
  an INPUT from that slot. The server never holds back anything for the others, and nothing for anyone without a jam.
- A route can also become **longer without a jam**, and holding back would only cost speed. The server therefore goes
  further than every 4th frame only if the game ran below 85 % of full speed during the last 1.5 s. And a queue
  grows, while a longer route adds the same time from the start: if 4 or more late PONGs, not counting the first,
  differ by less than 80 ms, or if holding back has not helped for 10 s, the new round trip counts as the best one.
- `net/host.c` never does this; it forwards every INPUT as it is.

Round trips decide only how often packets are sent, never anything about the simulation, pacing or the rollback limit.

## Leaving

- On BYE or timeout the server sets cpu_frame = next[slot] and sends DROP, repeated every 100 ms
  until acked, with the last 64 inputs before cpu_frame. No client can hold a later input from that
  slot, because everything passed through the server, so every client switches that Kirby to CPU
  control on the same frame. With one player left, the game goes on.
- When the last client leaves, the server returns to state 0 with everything cleared.

## Desync

Clients send CHECKSUM for confirmed frames only, every 60 frames. The server compares when all live
slots have reported a frame; on a mismatch it prints and sends DESYNC once per game. After the last copy every
LOBBY of that game carries the frame as desync_frame (0 = none, frame 0 as 1), for a player who was in a gap and missed
them all. A client treats it like a DESYNC whose hashes it does not know. The game goes on, but the host's console writes no
more saves: its last one stays, and the players start again from it.

## Versions

| Version | Change |
|---|---|
| 1 | first one |
| 2 | HELLO and START carry each console's rollback limit; LOBBY carries every player's latency and a DESYNC; DROP and BYE say why a player was removed, also BYE 5 after a restart; INPUTS; timeout in the game 12 s |
| 3 | COLOUR and TREASURES; LOBBY carries both for everybody, START the colours |

## Clarifications

- **Nothing unacked:** INPUT always has count >= 1. A client with nothing unacked, or stalled, keeps
  sending its newest frame, because its acks must keep flowing: at once when an ack changed, else less and less
  often (see Slow connections). The advantage alone is no news.
- **ack[]:** entries for the sender's own slot, empty slots and dropped slots are 0 and are ignored.
  Clients clamp every ack to frames they have actually sent.
- **State 1 back to 0:** happens when the leader is lost before its upload finishes, the CRC is wrong,
  or fewer than 2 players remain. Clients discard partial saves and upload progress; the leader may
  press Start again.
- **Stalled in state 1:** the server removes a client that acks no new chunk for 25 s, or a leader that
  delivers none, with BYE reason 3. The clock starts when the server can expect chunks from that client.
- **Stuck in state 2:** the server removes the player furthest behind, with BYE reason 2 and the usual
  DROP, when its inputs have not advanced for 25 s and another player is ahead of it. This is
  well above the timeout, so that a player who was away for 11 s has time to catch up.
  **Known:** a connection that is gone for 11 s again and again, or that carries only a few packets a second, stops
  neither clock for long. Such a player is not removed, however slow the game becomes; everyone sees who is waited for.
- **DROP before START:** ignored without an ack when game_id is unknown; the server repeats it.
  START keeps the original player_mask.
- **CHECKSUM frame N:** hash of the state after frame N has been simulated with confirmed inputs.
  Sent for N = 59, 119, 179 and so on.
- **DESYNC:** sent 10 times, 100 ms apart. Clients act on the first one per game_id, or on desync_frame in LOBBY.
- **BYE:** sent 3 times, 20 ms apart, in both directions. The server answers a removed client that still sends
  with BYE again, at most twice a second; it remembers the last ones. Any other well-formed packet with a token that it
  does not know gets BYE reason 5, with that token: after a restart of the server the players learn at once that their
  game is over. Client reasons: 0 left, 1 app closed,
  2 error. Server reasons: 0 server closed, 1 nothing heard for too long, 2 no new inputs, 3 no progress with the
  save, 4 first packet too late, join again,
  5 unknown client: the server was restarted. A client accepts BYE only with its token.
- **DROP reason:** why the player is gone. 0..2 are the client's own BYE reasons (a higher one counts as 2),
  3 nothing heard for too long, 4 no new inputs, 5 out of reach (local wireless). Only for showing it. A client treats a
  reason that it does not know like a lost connection.
- **Order of refusal checks:** version, ROM, build, nametag, started, full.
- **Version 0** is reserved for connection checks: a HELLO with version 0 always gets REFUSE with reason 1.
- HELLO has slot 0xFF and token 0. Receivers ignore flags. loaded_mask includes the leader once its
  upload has passed the CRC. LOBBY seq never restarts while the server runs.
