# The game on the 3DS

`make -C port/ctr` compiles the shared game sources, `port/core`, `port/ppu` and this folder into
`build/game3ds/libkatam.a`. It implements `ctr/source/app.h` and `ctr/source/app_wide.h`. Nothing is
copied: the sources in `build/web` are compiled in place, under the lock of `port/locked.sh`.

| File | Purpose |
|---|---|
| `app.c` | start, one frame, picture, sound, save memory, snapshots |
| `gameloop.c` | the shared main loop, with the interrupt routine taken from the ROM |
| `sound.c` | one block of sound per frame, or the same state changes without samples |
| `psg.c` | the GBA's two pulse channels, wave channel and noise channel, from registers to samples |
| `guard.c` | block copies that leave the memory map are skipped and logged |
| `host.s` | calling on another stack, fast copies, the page at address 0 |
| `asm_glue.s`, `veneers.awk`, `gen_symbols.py` | make the original assembly linkable |
| `check_layout.py` | `make layout`: every struct against the original GBA build |

## Memory

GBA memory is mapped at its own addresses (`probe/gbamap.h`), so the game's pointers, lists and fixed
addresses work as they are. The game's C variables that have no GBA address are gathered in the
section `katam_state`, so that a snapshot can hold all of them.

A snapshot holds: work RAM, I/O registers, palettes, video and sprite memory, `katam_state`, the state of
the DMA, frame and affine hardware, and the save memory. The save memory is copied only if it changed.

## Sound

The game's own driver runs once per frame. It plays recorded sounds on up to ten channels of its own and
others on the four tone and noise channels of the GBA, which here are registers in plain memory.
`sound.c` mixes the first kind at the rate of the GBA's own mixer, 264 samples a frame (15768 Hz), holds
each sample until the next like the GBA's converter, which gives a block of 548 samples (32731 Hz), and lets
`psg.c` add the second. The rate is part of the sound: at another one bright notes get duller, very high ones
turn into other noise, and a voice ends at another moment, so the next note may find another free channel.

- A note starts when the driver writes bit 7 of NRx4. While the driver runs, `sound.c` keeps a mark in
  those four bytes to see the writes. Afterwards they hold what they would have held anyway.
- The frame of each channel's last start is part of a snapshot. The position in a wave is not: it cannot
  influence the game. Replayed frames make no sound; the next one that does compares the starts and
  begins a note that is missing, with its volume as if it had started in time.
- Levels, lengths, envelopes and pitches follow GBATEK. A sample is the average of the wave over its
  time, taken at twice the rate and then filtered, so high notes bring no false tones above -38 dB.

`menu_sound.c` plays the game's menu music and effects for the shell's own menus. It uses the same driver in the
same memory, so only while no game runs; `app_init()` clears everything it leaves behind.

## Stack

A frame is an ordinary function call and leaves nothing on the stack, so snapshots have no stack in
them. It still runs on 64 KB of its own: DMA registers keep the addresses of buffers on the stack, and
these must be equal on every console and in every replay. The last word is checked after each frame.
The tests fill the unused part with junk to show that no result depends on it.

## Alignment

- An ARM7 rotates the result of a misaligned `LDR` and ignores the lowest address bits when it writes. An
  ARM11 reads and writes the misaligned address itself, and stops on a misaligned `LDM`, `LDRD` or `VLDR`.
- `-mno-unaligned-access` keeps the compiler from creating such accesses. It cannot help where the
  source itself uses an odd address. `make test SAN=1` finds those.
- `-mstructure-size-boundary=32 -fno-short-enums` give structs the layout of the GBA compiler.

## Assembly functions

These have no C version yet. The original Thumb code runs as it is, from `asm/` of the decompilation:

| File | Functions |
|---|---|
| `code_0802E57C.s` | 28, `sub_0802E57C` to `sub_0802F810` |
| `prank.s` | 43, `sub_080A1898` to `sub_080A29F0` |
| `shotzo.s` | 16, `CreateShotzo` to `sub_0811B48C` |
| `sub_0800F044.s` | 1 |

`veneers.awk` gives each an ARM entry and sends calls to other files through word-aligned addresses,
which the `.3dsx` format needs. `asm_glue.s` extends small signed arguments, which the GBA compiler left to
the called function. The `SAN=1` build uses the C translation of the web build instead.

## Tests

`make -C port/ctr test` builds a program that repeats sessions recorded in the node build
(`test/tour.js`, `test/reference.js`) and compares the state after every frame. The steps are listed in
`test/main.c`. It leaves address 0 unmapped, so an emulator reports every use of NULL. Speeds measured in an
emulator say nothing about a console.

The wide picture: `test/pictures.js` writes check sums of every frame of a recorded session under node, and the
test program's step `pictures` compares its own with them.
`test/screens.js` does the same for the screens without a room (menus, scenes, maps, the ending) and the step
`screens`. The flying scene of the ending and room 918 go round after twice the width of their artwork; which half
is shown first depends on what the program has shown before. Compare each of them as the first one of a run.

The step `menusound` plays the menu's sounds before a game and compares every byte of its first state, and every
later state, sound and picture, with a game without them.

The library uses `build/ahead/around_table.h`, what lies around small rooms. It takes long to make, so the Makefile
does not make it: without it there is a warning, and with `RELEASE=1` an error. To make it, about 15 minutes, only the
ROM is needed: `make -C port/ppu -f Makefile -f test/around.mk around-table`.

What stands around the screens without a room is `port/ppu/ppu_wide_fill_table.h`, which is in the repository.
`port/ppu/test/screens_fill.js` makes it again after a change.

Sound is tested on the computer that builds, without an emulator:

| Command | Compares |
|---|---|
| `make -C port/ctr psgtest` | pitch, level, envelope, length, sweep, stereo, clicks and false tones with calculated values |
| `make -C port/ctr soundhost` | builds the node core with this folder's sound, for the scripts below |
| `node port/ctr/test/songs.js` | every entry of the song table with the original driver, frame by frame |
| `node port/ctr/test/songs_wave.js songs` (or `over`, `keys FILE FRAMES`) | the finished waveform with the original mixer's: every entry alone, every effect restarted over music, recorded play |
| `node port/ctr/test/songs_play.js keys FILE FRAMES` | channels, tracks and registers with the original driver during recorded play |
| `node port/ctr/test/songs_calls.js keys FILE FRAMES` | which sounds the game starts with the original game |
| `node port/ctr/test/menu_sound.js [screen]` | the menu's sounds with the original's mixer, and the music with the original on its own menu |
| `node port/ctr/test/songs_rollback.js FILE FRAMES`, for example `test/natural.txt 6000` | the samples with and without rollback |
| `make -C port/ctr/test/stress` | what the heaviest moments cost on both consoles against their budget, full pools, late buttons (its own README.md) |

The original runs on the reference machine in `port/core/tests/reference`.
