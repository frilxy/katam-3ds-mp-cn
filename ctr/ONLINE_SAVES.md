# Online saves: continuing after someone else led the game

Player 1 shares a save (`online.sav`) at the start, and everybody plays on from it. Player 1's progress goes to
`online.sav`, everybody else's to `online-guest.sav`. When player 1 drops out, the others play on, and only their
`online-guest.sav` holds that progress. So the next player 1 may have to choose between two saves.

Code: `source/saveinfo.[ch]` (rules and files, no 3DS header), `request_start()` in `source/console/main.c`, the writer
thread in `source/console/platform.c`. Tests: `test_saveinfo()` in `test/test_main.c`.

## What the player sees

When player 1 presses START in the lobby, and `online-guest.sav` is newer than the own online save or cannot be compared
with it, a page lists both, with the names of the group and, if known, how many minutes further it is.

- If the two cannot be compared, neither is called newer.
- B goes back to the lobby. Nothing starts without an answer. If someone else leaves or the connection ends, the page closes.
- No question if both are the same, if the own one is newer, or if there is no group game.
- After choosing the own one, the same group game is not asked about again (`refused`).

## What "newer" means

The clocks of two consoles can differ, so a date never decides. Next to each save lies a small text file, `online.info`
or `online-guest.info`:

    crc=<CRC-32 of the save it belongs to>
    game=<number of the session, from START>
    frame=<confirmed frame of that session at which the save was made>
    refused=<CRC-32 of a group game the player decided against, 0 = none>
    names=<nametags of that session>
    before=<the CRC-32 of the saves its sessions began with, newest first, up to 32>
    end

The first rule that fits:

1. Same CRC: the same game.
2. Same `game`, not 0: both grew in one session. The higher `frame` is newer; the difference divided by 3600 is minutes.
3. The CRC of one is in `before` of the other: the other one goes on from it and is newer. No minutes.
4. Anything else, also a missing or damaged `.info`, or one whose `crc` is not that of its save: cannot be compared.

Rule 2 works because every console has the same save at the same confirmed frame. Rule 3 only knows saves that a session
began with. If player 1 leaves early and the others go on for several sessions, it can end in rule 4.

## Never losing a save

- The save is written first, then its `.info`. After a power cut in between, `crc` does not match: rule 4.
- Continuing the group game: the own save is first copied to a free name `online-kept-N.sav`, with its `.info`. Then the
  group save is written as `online.sav`. If a step fails, the game does not start.
- The first write of a session keeps the save that lies there in the same way, unless the session began with it. If that
  fails, nothing is written, the notice "not saved" appears, and it is tried again.
- The app never deletes a kept file. 33 KB each. All writes in play happen on the writer thread.
