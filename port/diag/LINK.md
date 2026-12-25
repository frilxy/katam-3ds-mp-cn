# Wireless link

Between the console (`diag_link.c`) and `tools/devlink.py` on a Mac. For development builds
(`diag_config.dev_link`).

## Safety

- The console never listens. It connects to one address, which must be private and in its own subnet.
- The Mac listens on one address of the local network, and drops connections from outside its subnet.
- Both ends prove knowledge of a 256-bit key made at pairing. Every message carries an HMAC with a
  running number, so it cannot be changed, repeated, reordered or sent back.
- **Not encrypted:** others on the network can read the log. It holds no passwords.
- What arrives is untrusted all the same: fixed limits on sizes and counts, file names from one strict
  pattern, everything stays in `logs/`.
- A build is installed only after confirmation on the console, and only if its SHA-256 is right.
- The key is stored as plain text in `link.key` on the SD card and in `logs/.devlink` on the Mac.

A pairing code has 12 random characters (60 bits) and 4 that contain the low 20 bits of the Mac's address.
Letters are Crockford base 32. A code works once, for five minutes and five attempts. PBKDF2 with
10,000 rounds and 60 bits put a search of a recorded pairing out of reach.

## Handshake

TCP port 27886, numbers little endian, `|` is concatenation.

    console: hello      "KDL1" u8 mode (1 pair, 2 connect) 0 0 0, id[16], nonce[32]
    Mac:     challenge  "KDL1" u8 status 0 0 0, nonce[32], HMAC(K, "mac" | T)
    console:            HMAC(K, "console" | T)

    T = hello | first 40 bytes of the challenge
    K = the stored key, or when pairing
        PBKDF2-HMAC-SHA256(code, id | console nonce | Mac nonce, 10000)

Status: 0 go on, 1 unknown console, 2 no pairing open, 3 busy; other than 0, only 8 bytes are sent. The
console checks the Mac first and says nothing more if it is the wrong one. Afterwards:

    key for messages to the Mac       HMAC(K, "to mac" | T)
    key for messages to the console   HMAC(K, "to console" | T)
    new stored key, when pairing      HMAC(K, "long term" | T)

The Mac's first message is WELCOME: it has stored the key, so the console may as well.

## Messages

    u32 length  u32 type  body  tag[16]

The tag is the first 16 bytes of HMAC(key of that direction, u64 number | length | type | body), numbered
from 0. A body has at most 32,832 bytes. Any error ends the connection.

| Console to Mac | Body |
|---|---|
| 1 INFO | `key=value` lines |
| 2 LIVE | one chunk of the file format, as it is written |
| 3 OFFER | u32 number, u32 size, u8 still open, u8 length, name |
| 4 DATA | u32 number, u32 offset, bytes (at most 16,384) |
| 5 DONE | u32 number, u32 size, SHA-256 of the whole file |
| 6 BUILD_STATE | u8 `DIAG_BUILD_*`, text |
| 7 PING | every 5 s |
| 8 BUILD_WANT | u32 offset |

| Mac to console | Body |
|---|---|
| 16 WELCOME | |
| 17 WANT | u32 number, u32 offset to go on from |
| 18 RESULT | u32 number, u8 0 send again, 1 stored, 2 refused |
| 19 BUILD_OFFER | u32 size, SHA-256, u8 is .cia, id[16], u8 length, name |
| 20 BUILD_DATA | u32 offset, bytes |
| 21 PONG | |

Files only grow, so an interrupted or an older copy is continued from its end; the checksum covers the
whole file. The console sends DATA from a multiple of 16,384. The console gives up after 20 s of silence, the
Mac after 30 s. While an online game runs, files and builds wait; the live log goes on.

## Installing builds

- `.3dsx`: written next to the running file, which is then renamed to `.old` and replaced.
- `.cia`: installed over the running title with AM, only if the title ID is the same. The app needs the
  service `am:net` for this. Without it the file stays in the diagnostics folder as `incoming.cia`, to be
  installed with FBI.

Other ways, both without authentication: `3dslink` with the Homebrew Launcher waiting for it (`.3dsx`
only, nothing is stored), and FBI's network install.
