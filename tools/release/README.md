# Checking and releasing

Everything between a finished library of the game and a release file. It needs a Mac with Azahar in `third_party/azahar`
(see `tools/azahar.sh`) and your own ROM at `rom/katam.gba`. To only build the app, see
[docs/BUILDING.md](../../docs/BUILDING.md).

| Command | What it does | Time here |
|---|---|---|
| `bash tools/release/check.sh` | every check, with a test build. Changes no version, so anybody can run it | about 20 minutes |
| `bash tools/release/release.sh LIB_SHA1` | the same, then the release, then the checks of the release file | about 27 minutes |

Both stop at the first problem and say which file in `tmp/release` tells more. `RESUME=1` in front goes on after a stop and
leaves out the runs that this very build has passed. Before both, build the game three times:

```
port/core/tools/build.sh
make -C port/ctr RELEASE=1
make -C port/ctr soundhost
```

The comparison with the original program also needs `make -C port/core/tests/reference`, once.

## Making a release

1. Raise the version in `ctr/meta/version.txt`: the last number for fixes, the middle one for something new.
2. `bash tools/release/release.sh $(shasum build/game3ds/libkatam.a | cut -d' ' -f1)`
3. The result is `build/release/katam.cia` and `katam.3dsx`. The files of the version before are kept beside them.
   `ctr/meta/releases.txt` has a new line: commit it.
4. The QR code for FBI: `python3 tools/fbi_qr.py ADDRESS_OF_THE_CIA qr.png`.

It needs three things that are not in the repository: the picture, the icon and the song of the banner. It also needs the
release before this one in `build/release`. After changes to the picture, run `bash port/ppu/test/wide_gate.sh` first: it
compares far more pictures than these checks do.

## What is checked

| Part | How |
|---|---|
| On the computer | the tests of the app, the server, the netcode and the log tools; the heaviest scenes in a model of the console's processor; what the menu reads from the ROM first; its cursor against the original program; the wide view of rooms that were wrong once |
| One console | a tour of 20 rooms, single player with the same result as on the computer, sound, speed test, Old 3DS mode |
| Menus | every page, with and without a ROM |
| Saves | two consoles: new saves, a full card, leaving right after a save, a host and a guest |
| Online | delay, jitter and loss, with both consoles compared; the Collection Room; the colors of the Kirbys |
| Starts | 15 ways to begin, go back and leave, with a wrong ROM, a damaged one and none |
| The release file | the exact `.cia` and `.3dsx` on both models: two online games in one run at 40 and 110 ms, single player replayed on the computer, speed test |

The emulator shows whether something works, not how fast it is on a console.

## The files

| File | |
|---|---|
| `prepare.sh` | makes the saves and the two wrong ROMs for the tests. No save comes from a real game |
| `runs.sh`, `menus.sh`, `joins.sh`, `starts.sh`, `one.sh` | one console with the test build. The button scripts are in `ctr/test` |
| `online.sh`, `colours.sh`, `saves.sh`, `savesall.sh` | two consoles and the server |
| `after.sh`, `relall.sh`, `rel.sh`, `relonline.sh` | the release file. It has no button scripts, so `movie.py` makes input recordings of `buttons/` |
| `card.sh` | which saves go on the emulated card |
| `cardcheck.py`, `savecheck.py`, `savecheck.js`, `savelist.c` | is every save on the card that has to be there, and nothing else changed? |
| `same_games.py`, `statecheck.py` | were both consoles equal? Does a problem report hold the true state? |
| `speedcheck.sh`, `syscalls.py` | is the speed test complete? Does the program only ask for what `app.rsf` allows? |

A new row in a menu moves the buttons. Then `ctr/test/*.txt` and `buttons/*.txt` both need a change.
