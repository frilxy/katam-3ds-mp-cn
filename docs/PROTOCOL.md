# Relay protocol, version 1

UDP, one port (default 27885). All integers little-endian. Max datagram 1200 bytes.
Slots are 0..3 on the wire, shown to people as players 1..4. Frame numbers are u32, from 0.
The server is Python 3 stdlib (`server/`); the client is C (`net/`). This file is the contract:
change it first, then both sides.

## Header (16 bytes, every packet)

| off | type | field |
|---|---|---|
| 0 | u8[4] | magic `KAMP` |
| 4 | u8 | version = 1 |
| 5 | u8 | type |
| 6 | u8 | sender slot; 0xFF for the server or before a slot is assigned |
| 7 | u8 | flags = 0 |
| 8 | u64 | token; 0 in HELLO and REFUSE, otherwise the random token from WELCOME |

Drop silently: bad magic, bad length for the type, unknown type, or a token that does not match
the slot. A HELLO with a wrong version gets REFUSE.
A type's length must match exactly, except HELLO, which may be longer than its minimum.

A valid token from a new address (NAT rebinding) is accepted and forwarded at once, but source
addresses can be forged. So the server keeps sending to the old address and sends a PING with a
random stamp to the new one. It adopts the new address when a PONG with that stamp arrives from
there. Clients must therefore answer PING in every state after WELCOME.

## Messages (body follows the header)

| type | name | dir | body |
|---|---|---|---|
| 1 | HELLO | c>s | u32 nonce; u8 rom_sha1[20]; u8 build_hash[16]; u8 tag_len; u8 tag[12]; zero padding to at least 128 bytes in total |
| 2 | WELCOME | s>c | u32 nonce; u8 slot; u8 max_players=4 (token is in the header) |
| 3 | REFUSE | s>c | u32 nonce; u8 reason; u8 text_len; u8 text[64] |
| 4 | LOBBY | s>c | u32 seq; u8 state; u8 present_mask; u8 leader_slot; u8 loaded_mask; then 4 x {u8 tag_len; u8 tag[12]} |
| 5 | PING | both | u32 stamp |
| 6 | PONG | both | u32 stamp (echo) |
| 7 | START_REQ | c>s | u32 save_len; u32 save_crc32 |
| 8 | SAVE_CHUNK | both | u32 save_crc32; u32 save_len; u16 index; u16 count; u16 data_len; data (1024 bytes, last may be shorter) |
| 9 | SAVE_ACK | both | u32 save_crc32; u8 bitmap[16] (bit i of byte i/8 = chunk i held) |
| 10 | START | s>c | u32 game_id; u32 seed; u8 player_mask; u8 pad[3]; u32 save_crc32 |
| 11 | START_ACK | c>s | u32 game_id |
| 12 | INPUT | c>s>c | u32 game_id; u32 first_frame; u32 ack[4]; i8 advantage; u8 count (1..64); u16 keys[count] |
| 13 | DROP | s>c | u32 game_id; u32 cpu_frame; u32 first_frame; u8 slot; u8 count (0..64); u16 keys[count] |
| 14 | DROP_ACK | c>s | u32 game_id; u8 slot |
| 15 | CHECKSUM | c>s | u32 game_id; u32 frame; u64 hash |
| 16 | DESYNC | s>c | u32 game_id; u32 frame; u8 present_mask; u8 pad[3]; u64 hash[4] |
| 17 | BYE | both | u8 reason |

REFUSE reasons: 1 protocol version, 2 wrong ROM, 3 wrong build, 4 session full,
5 game already started, 6 bad nametag. LOBBY states: 0 waiting, 1 sending save, 2 in game.

## Joining

- Client repeats HELLO every 250 ms. A repeat of the same nonce from the same address gets the same
  WELCOME, not a second slot. The server never replies to a HELLO shorter than 128 bytes.
- A client is **unconfirmed** until its first valid packet with the token, so it should PING as soon
  as it has the WELCOME. Until then it gets only WELCOME, is not in LOBBY, does not fix the hashes,
  and repeated HELLOs do not extend its time. Its slot is held for 2 s. After that, or when no other
  slot is free, the slot may go to someone else. If its slot is taken, the game has started or the
  hashes no longer match when its first packet arrives, it gets BYE reason 1.
- The first confirmed client fixes the ROM and build hashes; the server resets them when it becomes
  empty.
- Nametag: 1..12 bytes from `A-Z a-z 0-9 space - _ .`, no leading or trailing space.
- Lowest free slot is assigned. The leader is the lowest occupied slot; only it may START_REQ, and
  only with 2 or more players present.
- LOBBY is sent on every change and every 250 ms. Clients use the newest seq.
- Both sides PING once a second. Timeout with nothing received: 5 s.

## Starting

1. Leader repeats START_REQ until state is 1, then uploads SAVE_CHUNKs. The server answers with
   SAVE_ACK. save_len is 1..131072.
2. Server checks the CRC, then sends the chunks to every other client, resending what is not acked.
   A SAVE_ACK with an empty bitmap asks for every chunk again, for example after a wrong CRC.
3. Once every client holds the save, the server picks game_id and seed and repeats START every
   100 ms to each client until its START_ACK or first INPUT.
4. New HELLOs are refused with reason 5 from state 1 on. A client lost in state 1 is removed; the
   transfer continues if 2 or more remain, otherwise the state returns to 0.

## Playing

- INPUT carries every local frame not yet acked by all live peers, oldest first, newest last, and is
  sent every frame. ack[s] is one past the highest contiguous frame held from slot s.
- The server checks token, game_id, count, and that the packet joins on to what it holds
  (first_frame <= next[slot]) and does not end more than 32 frames past the slowest other live
  player; clients stop at 12. The last player left has no such limit. It stores the new inputs and
  forwards the packet at once, with the token replaced by each recipient's own token.
  A frame's first received value is final; a packet that contradicts it is dropped.
- keys uses only the low 10 bits (GBA KEYINPUT order, 1 = pressed). Other bits set: drop the packet.
- advantage is (local frame - newest frame known from the furthest-ahead peer), clamped; used for
  gentle speed correction.

## Leaving

- On BYE or timeout the server sets cpu_frame = next[slot] and sends DROP, repeated every 100 ms
  until acked, with the last 64 inputs before cpu_frame. No client can hold a later input from that
  slot, because everything passed through the server, so every client switches that Kirby to CPU
  control on the same frame. With one player left, the game goes on.
- When the last client leaves, the server returns to state 0 with everything cleared.

## Desync

Clients send CHECKSUM for confirmed frames only, every 60 frames. The server compares when all live
slots have reported a frame; on a mismatch it prints and sends DESYNC once per game.

## Clarifications

- **Nothing unacked:** INPUT always has count >= 1. A client with nothing unacked, or stalled, keeps
  sending its newest frame every frame period, because its acks must keep flowing.
- **ack[]:** entries for the sender's own slot, empty slots and dropped slots are 0 and are ignored.
  Clients clamp every ack to frames they have actually sent.
- **State 1 back to 0:** happens when the leader is lost before its upload finishes, the CRC is wrong,
  or fewer than 2 players remain. Clients discard partial saves and upload progress; the leader may
  press Start again.
- **Stalled in state 1:** the server removes a client that acks no new chunk for 15 s, or a leader that
  delivers none, with BYE reason 1. The clock starts when the server can expect chunks from that client.
- **Stuck in state 2:** the server removes the player furthest behind, with BYE reason 1 and the usual
  DROP, when its inputs have not advanced for 15 s and another player is ahead of it.
- **DROP before START:** ignored without an ack when game_id is unknown; the server repeats it.
  START keeps the original player_mask.
- **CHECKSUM frame N:** hash of the state after frame N has been simulated with confirmed inputs.
  Sent for N = 59, 119, 179 and so on.
- **DESYNC:** sent 10 times, 100 ms apart. Clients act on the first one per game_id.
- **BYE:** sent 3 times, 20 ms apart, in both directions. Client reasons: 0 left, 1 app closed,
  2 error. Server reasons: 0 server closed, 1 timed out. A client accepts BYE only with its token.
- **Order of refusal checks:** version, ROM, build, nametag, started, full.
- **Version 0** is reserved for connection checks: a HELLO with version 0 always gets REFUSE with reason 1.
- HELLO has slot 0xFF and token 0. Receivers ignore flags. loaded_mask includes the leader once its
  upload has passed the CRC. LOBBY seq never restarts while the server runs.
