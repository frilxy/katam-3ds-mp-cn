# How the parts fit together

For whoever changes this code. Each folder has a README with the details; this page is the way in.

## In one paragraph

The original game is compiled from its decompiled C source and runs natively, with the memory of the GBA mapped at its
original addresses. An app around it owns the screen, sound, buttons, files and network. Online, every console runs the
whole game and sends only its button presses. A missing press is guessed; if the guess was wrong, the console goes back to
a snapshot and plays the frames again before it shows the next picture.

## The parts

| Folder | What it is | Knows about |
|---|---|---|
| `decomp/` | the decompiled game, unchanged | nothing here |
| `katam-port/` | turns that source into one that other machines can compile (`tools/portify.py`) | `decomp/` |
| `port/patches/` | our changes to the game's source: the wide rule and the added paints | the generated source |
| `port/core/` | starts the game, runs one frame, takes snapshots, makes the checksum, reads the save format | the game |
| `port/ppu/` | draws the game: the original picture and the wide one | the game, only reading |
| `port/ctr/` | all of that as one library for the console, `libkatam.a` | `app.h` |
| `port/diag/` | log files, problem reports, the link to a computer | nothing of the game |
| `probe/` | a hardware test, and `gbamap`, the memory map that the app uses too | the console |
| `net/` | client, rollback and the host for local games. No sockets or clocks in the core | nothing here |
| `server/` | the relay for internet games, one Python file | `docs/PROTOCOL.md` |
| `ctr/` | the app: menus, lobby, map, video, sound, saves | `app.h`, `net/`, `port/diag/` |

**The seam is `ctr/source/app.h`, with `app_wide.h` for the picture.** The app calls the game only through them.
`port/ctr/app.c` implements them with the real game, `ctr/source/app_stub.c` with four balls on a pattern. So the app can be
built and tested without a ROM. `net_if.h`, `diag.h` and `link_if.h` are seams of the same kind, with `net_fake.c`,
`diag_none.c` and `link_none.c` as stand-ins.

Some functions in these headers are weak: if the library does not have one, the app starts anyway and that feature is
missing without a message. `ctr/tools/check_weak.py` finds such a gap in a finished build.

## From source to app

Commands and tools: [BUILDING.md](BUILDING.md). In short:

1. `decomp/` is built with the player's own ROM. That gives the addresses of everything.
2. `port/setup.sh` runs `portify.py` and applies `port/patches/`. The result is `build/web/port-src`. Never edit it: change
   the tool or the patches.
3. `make -C port/core` builds the game for node. Nearly all tests of the game run there.
4. `make -C port/ctr` builds `libkatam.a` for the console. `make layout` compares every struct with the original.
5. `make -C ctr game` links the app and packs it, `make -C ctr GAME=1 NET=1 OWN=1 all cia` does so for yourself, without being a release. `make -C ctr` alone makes the app with the test pattern.

`port/locked.sh` makes sure that nobody compiles the generated source while somebody else writes it.

## One frame, from button to screen

`play_refresh()` in `ctr/source/console/main.c` is the loop.

1. Wait for the screen's refresh. `pacing.h` says how many game frames are due: nearly always one, about every 10 seconds
   none, because the 3DS screen is a little faster than that of the GBA.
2. Sleep as long as the last frames allow. The later the buttons are read, the fresher they are.
3. Online: take in what has arrived, `net_poll()`.
4. Read the buttons.
5. `nif_advance()` hands them to `net/session.c`. The packet with them leaves first, before the slow part.
6. `net/rollback.c` looks for a wrong guess. If there is one, it loads the snapshot before it and runs those frames again,
   without picture and sound. Then it runs the new frame with our own buttons. They are never delayed.
7. The game's code runs once: `app_run_frame()`, then `port/core/katam_frame.c`.
8. `port/ppu/` draws the frame, 400x240 or 240x160.
9. Its sound goes into a ring that another thread plays.
10. The picture goes to the graphics chip, with the nametags over it. The map or a page goes on the lower screen.
11. The chip finishes, and the next refresh shows it.

Offline, steps 3, 5 and 6 fall away. Everything else is the same.

An Old 3DS may leave out a picture in step 8 when a correction took too long. It never leaves out a game frame for that.

## Who decides what

- **The server** gives out the places, passes inputs on at once and compares checksums. It never runs the game.
- **The host's save** goes to everybody when the game starts. Only the host writes it afterwards, and only from frames whose
  inputs are all known (`savetrack.h`).
- **Every console** decides alone what it draws. Nothing drawn may find its way back into the game.

## What must stay as it is

Each of these looks harmless to change and breaks something far away.

**The game's result.** The same inputs must give the same game on every console.
- No clock, no thread, no unset memory in anything that `app_run_frame()` reaches.
- Drawing reads the game and never writes to it. This includes the wide view, the map and the nametags.
- One exception to the original is on purpose: objects come to life by the wide picture and not by the GBA's screen
  (`port/core/wide_rule.h`). Online this is so for everybody, whatever picture they chose. Offline it goes by the setting,
  so a recording of a game replays correctly only with the same setting.

**Snapshots.** Whatever the game can change must be in them.
- Variables of the game library go into the section `katam_state` by themselves. One that is moved out is not rolled back.
- Snapshots leave out memory that cannot have changed. The linker catches the functions that write there, by the list in
  `port/core/lean.mk`. A new function that writes to video memory or unpacks data belongs on it.

**Formats that others read.**
- The network: change `docs/PROTOCOL.md` first, then `net/` and `server/`, and raise the version in both.
- The log: add to the end of the lists in `port/diag/diag.h` and to those in `tools/diag.py`. Never insert or remove.
- The save: the first 4,752 bytes belong to the game, the list's own part begins at 0x4000 (`ctr/SAVES.md`).

**The app's identity.** The title ID stays, and every release has a higher version. Otherwise the console installs a second
app beside the first. Players can only meet if their builds are the same: any change to the app's source changes the build
hash.

**The memory map.** `probe/gbamap.c` maps the copies of the GBA's memory as shared. Private ones cost the console memory
each time the app ends.

## Tests

| Command | What it covers | Needs |
|---|---|---|
| `make -C ctr hosttest` | menus, saves, buttons, map, pages | nothing |
| `make -C ctr nettest` | the app's network code against the real server | Python |
| `make -C net test` | rollback, packets, loss and delay in simulated networks | nothing |
| `make -C net mutants` | that those tests notice planted mistakes | nothing |
| `python3 -m unittest discover -s server/tests` | the relay, and that both sides speak the same protocol | Python, clang |
| `make -C port/core/tests` | the real game: replays, rollback, saves | ROM, node build |
| `make -C port/ppu` and `port/ppu/test/*.mk` | the picture | ROM, node build |
| `bash tools/release/check.sh` | the tests of the app, the netcode and the server, and whole games on emulated consoles | ROM, all builds, a Mac with Azahar |

GitHub runs the tests of the app, the netcode, the server and the logs after every change (`.github/workflows/tests.yml`). They need no
ROM. The tests of the game itself do, so they run only on a computer that has one.

The numbers that must be equal in C and in Python have no common source. The server's tests notice when the network's differ.
