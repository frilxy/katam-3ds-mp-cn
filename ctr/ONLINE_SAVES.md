# Saves: single player and multiplayer

| File | What | Written by |
|---|---|---|
| `single.sav` | the single player save with its three files | single play, and *Copy save* in the settings |
| `online.sav` | progress in games this console started as player 1 | online play |
| `online-guest.sav` | progress in games somebody else started | online play |
| `*-kept-N.sav` | what one of these held before something else took its place, 33 KB each | the app, which never deletes one |

Player 1's save is sent to everybody at the start. Online play never writes `single.sav`.

Code: `source/savegames.[ch]` (what is in the saves, the start of a game, the copy), `source/saveinfo.[ch]` (where a save
comes from), `source/files.[ch]` (writing safely), `../port/core/katam_save.[ch]` (the format). None of them needs a 3DS.
Tests: `test_files()`, `test_saveinfo()`, `test_savegames()` and `test_menu()` in `test/test_main.c`; with two consoles
`test/saves_a.txt` and `saves_b.txt`.

## Which game an online game starts with

Player 1 sees the choice in the lobby and only has to press START. Everybody else reads there whose game it is.

| Row | Game | Already chosen |
|---|---|---|
| MULTIPLAYER | the online save that goes on from the other one, or the only one | if there is one |
| YOU HOSTED, YOU JOINED | both online saves in place of the row above, if neither goes on from the other | never: player 1 has to choose |
| MY FILE 1, 2, 3 | a copy of that file of the single player save; no empty or damaged ones | without a multiplayer game: the highest percentage |
| NEW GAME | from the beginning | if there is nothing else |

- If a multiplayer save is there but cannot be read, or the chosen game could not be started, nothing is chosen, and the
  page says so.
- After choosing the own game although there is a group game, the same group game is not asked about again (`refused`).
- The game has no record of the file played last in single play, so each file is a row of its own.
- A file holds the progress, but no place, lives or items.

`savegames_host()` makes the bytes that are sent, so that all consoles begin with the same:

- `katam_save_repair()`: with a damaged part the game would wait forever for a button.
- `katam_save_finish_tutorial()`: a session leaves the tutorial out, and without its chest 100 percent is out of reach.

The file on the card is not changed by either. If the session writes, the save that lies there is kept first.

## Copy save, in the settings

Puts the multiplayer save played last into one of the three single player files. The first empty file is preselected,
otherwise file 1. A second page names what is replaced, with CANCEL preselected.

1. Load the source and compare it with what was shown. Load `single.sav`.
2. Keep the old `single.sav` as `single-kept-N.sav`.
3. Write the new one. Only the chosen file and the number of the last file change.

If a step fails, nothing after it happens, and the player is told. If only step 3 fails, the copy from step 2 is removed
again, but only that one, and only after `single.sav` was read and compared. All of it runs on the writer thread; no game
starts and the app does not close before it is done.

"Played last" is `played` in the `.info` below: the first write of each session sets it to one more than both have. After a
power cut between a save and its `.info`, that save is the last one.

## Which online save goes on from the other

The clocks of two consoles can differ, so a date never decides. Next to each online save lies a small text file,
`online.info` or `online-guest.info`:

    crc=<CRC-32 of the save it belongs to>
    game=<number of the session, from START>
    frame=<confirmed frame of that session at which the save was made>
    refused=<CRC-32 of a group game the player decided against, 0 = none>
    played=<counts the sessions of this console; missing = 0>
    names=<nametags of that session>
    before=<the CRC-32 of the saves its sessions began with, newest first, up to 32>
    end

The first rule that fits:

1. Same CRC: the same game.
2. Same `game`, not 0: both grew in one session. The higher `frame` is newer.
3. The CRC of one is in `before` of the other: the other one goes on from it. The CRC of what a session would begin with,
   after repair and tutorial, counts too.
4. Anything else, also a missing or damaged `.info`, or one whose `crc` is not that of its save: cannot be compared.

Rule 2 works because every console has the same save at the same confirmed frame. If player 1 leaves early and the others go
on for several sessions, it can end in rule 4.

## Never losing a save

- Writing: the new save goes to `.new`, the old one becomes `.bak`, then `.new` gets the name, then `.bak` goes. After a power
  cut at any point the next start finds a complete old or new one, also if it was the very first save.
- A save of the wrong size is replaced by a complete `.bak` or `.new` and kept as `.bad`. Without one, a new game starts and
  the odd file is still kept.
- A save that cannot be read is never overwritten: single play does not start, and the player is told.
- A damaged file in the single player save: the save is kept first, then only that file is emptied, and the player is told
  which one. If it cannot be kept, single play does not start.
- Going on with a group game: the own online save is kept first. If that fails, nothing starts.
- The first write of a session keeps the online save that lies there, unless the session began with it. If that fails,
  nothing is written, the notice "not saved" appears, and it is tried again.
- The save is written first, then its `.info`.
- Online, only what the memory was after a confirmed frame is written. The app remembers it for every frame that is still a
  guess (`SavePast` in `source/savetrack.h`), so a save that was confirmed is there when the player leaves, however shortly
  before it was made. What was never confirmed is not written: a save from the last moment before leaving, about one trip to
  the other players, can be missing on this console.
- A received save is checked before the start (`savegames_ready()`): it must be what `savegames_host()` makes. The game would
  wait forever at a damaged one. Every console finds the same, so if one refuses it, all but player 1 leave with a message,
  no game begins, and no file on any card changes. Player 1's own app does not send such a save.
