# The game on the New 3DS

`make -C port/ctr` compiles the shared game sources, `port/core`, `port/ppu` and this folder into
`build/game3ds/libkatam.a`. It implements `ctr/source/app.h` and `ctr/source/app_wide.h`. Nothing is
copied: the sources in `build/web` are compiled in place, under the lock of `port/locked.sh`.

| File | Purpose |
|---|---|
| `app.c` | start, one frame, picture, sound, save memory, snapshots |
| `gameloop.c` | the shared main loop, with the interrupt routine taken from the ROM |
| `sound.c` | one block of sound per frame, or the same state changes without samples |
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
