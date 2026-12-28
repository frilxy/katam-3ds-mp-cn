# Wireless link

Between the console (`diag_link.c`) and `tools/devlink.py` on a computer in the same local network. Off until
it is switched on in the settings (and `diag_config.dev_link` is set).

## Safety

- The link only reads: the live log, problem reports with their pictures and state, the whole log of every online game, and the results of the speed test. The
  computer can choose from where on it wants a reported file. No message writes a file on the console, runs
  something or changes the game. The console itself writes `link.key` and renames the marker of a file that
  was sent.
- The console never listens for connections. It asks its own network where the computer is and connects only
  to a private address in its own subnet.
- The computer drops everything from outside its subnet, and answers only consoles with a key, or a new one
  while pairing.
- Both ends prove knowledge of a 256-bit key made at pairing. Every message carries an HMAC with a running
  number, so it cannot be changed, repeated, reordered or sent back.
- What arrives is untrusted all the same: exact lengths, fixed limits on sizes, counts and times, file names
  from one strict pattern, everything stays in `logs/`.
- During an online game there is no traffic at all, unless `diag_link_online(1)` was called.

Limits:

- **Not encrypted:** others on the network can read the log. It holds no passwords.
- The key is stored as plain text in `link.key` on the SD card and in `logs/.devlink` on the computer.
- Only the console asks for a confirmation. While pairing is open, someone else on the network could pair a
  console of their own, and then send logs to the computer. `devlink.py` names each console it paired;
  `devlink.py forget` removes it.
- Someone on the network can disturb the link (false answers, blocked pairing), but not read a key or join.
- The Python side does not compute the key exchange in constant time. Its keys are used once.

## Finding each other

UDP port 27886. Search and answer have 40 bytes, numbers little endian:

    console:  "KDF2" u8 kind 0 0 0          nonce[16]  tag[16]      to the broadcast address
    computer: "KDA2" u8 kind 0 u16 TCP port nonce[16]  tag[16]      to the sender

| Kind | Search | Answer |
|---|---|---|
| 1 | not paired yet; tag 0 | pairing is open; tag 0 |
| 2 | tag = HMAC(K, "find", first 24 bytes) | this is your computer; tag = HMAC(K, "here", first 24 bytes) |
| 3 | | the key is not known here; tag 0. Only changes the text on the console |

Tags are cut to 16 bytes. A search shows nobody else which console it is. The console searches for a second,
three times, then again after 3 s, and after 30 rounds every 15 s. It asks the broadcast address of its
subnet, 255.255.255.255 and the last known address of its computer. The address comes from the sender
of the answer, so it may change at any time.

An answer without a tag proves nothing. If several computers answer, the console tries up to four in turn;
one that was declined is left out for 30 s.

## Pairing

TCP, same port. `|` is concatenation.

    console:  hello      "KDL2" u8 1 0 0 0, zero[16], SHA-256("KDL2 commit" | reveal)
    computer: challenge  "KDL2" u8 status 0 0 0, nonce[32], public key[32]
    console:  reveal     public key[32], nonce[32]
    both:     S = X25519 (RFC 7748; zero is refused)
              K = HMAC(S, "pair" | hello | challenge | reveal)
              number = first 8 bytes of HMAC(K, "number") mod 1000000
    console, after A:  HMAC(K, "same")
    computer:          HMAC(K, "stored")

The console is bound to its key before it sees the computer's, and the computer sends its own before it sees
the console's. Someone in between therefore cannot try keys until both numbers are the same: the chance is
one in a million for each number the player confirms. The keys and nonces are new for each attempt.

Long-term key: HMAC(K, "long term"). Both sides keep it only after A. The computer accepts one new console,
one attempt at a time, for ten minutes and ten numbers. A number is valid for 60 s.

Status: 0 go on, 1 unknown console, 2 no pairing open, 3 busy; other than 0, only 8 bytes are sent.

## Connecting

    console:  hello      "KDL2" u8 2 0 0 0, first 16 bytes of HMAC(K, "who" | nonce), nonce[32]
    computer: challenge  "KDL2" u8 status 0 0 0, nonce[32], HMAC(K, "computer" | T)
    console:             HMAC(K, "console" | T)

    T = hello | first 40 bytes of the challenge,  K = the long-term key

The console checks the computer first and says nothing more if it is the wrong one. Keys for the messages:
HMAC(K, "to computer" | T) and HMAC(K, "to console" | T); right after pairing the same without T.

## Messages

    u32 length  u32 type  body  tag[16]

The tag is the first 16 bytes of HMAC(key of that direction, u64 number | length | type | body), numbered
from 0. A body has at most 32,832 bytes. Any error ends the connection; the console then connects again.

| Console to computer | Body |
|---|---|
| 1 INFO | `key=value` lines |
| 2 LIVE | one chunk of the file format, as it is written |
| 3 OFFER | u32 number, u32 size, u8 still open, u8 length, name |
| 4 DATA | u32 number, u32 offset, bytes (at most 16,384) |
| 5 DONE | u32 number, u32 size, SHA-256 of the whole file |
| 6 TEXT | one result of the speed test, at most 32,768 bytes: `speedtest.txt`, `speedtest-old.txt` (slowed down to an Old 3DS) or `speedtest-old3ds.txt` (on one), next to the diagnostics folder. Each has a message of its own, when it is new to this connection |
| 7 PING | every 5 s |

| Computer to console | Body |
|---|---|
| 16 WELCOME | |
| 17 WANT | u32 number, u32 offset to go on from |
| 18 RESULT | u32 number, u8 0 send again, 1 stored, 2 refused |
| 19 PONG | |

Files only grow, so an interrupted or an older copy is continued from its end; the checksum covers the
whole file. The console sends DATA from a multiple of 16,384. The console gives up after 20 s of silence, the
computer after 30 s. While an online game runs, files wait even if the link may stay on.
