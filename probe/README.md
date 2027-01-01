# Hardware probe

The memory map of the game (`gbamap`), which the app uses, and the small app that first tested it. The
test app is not part of the game: it checks whether a New 3DS can hold the GBA memory map at its original
addresses, and measures memory speed, CPU cores and snapshot cost.

```
make -C probe          # build/probe/probe.cia and build/probe/probe.3dsx
```

| File | Purpose |
|---|---|
| `gbamap.c`, `gbamap.h`, `gbamap_svc.s` | The memory map. Reusable: link all three into the app. |
| `autoinput.c`, `autoinput.h` | Scripted buttons and screenshots, read from the SD card. Reusable. |
| `main.c` | The probe itself. |
| `probe.rsf` | `.cia` settings: 124 MB, 804 MHz, L2, core 2, SD, sockets, sound, Luma calls. |

## Running it on a New 3DS

Needs a New 3DS, New 3DS XL or New 2DS XL with a recent Luma3DS, Wi-Fi on, and
about 1 MB free on the SD card.

1. Turn the Luma plugin loader off: Rosalina menu (L + D-Pad Down + Select) > Plugin Loader.
   Plugins use the same addresses.
2. Copy `probe.cia` to the SD card and install it with FBI.
3. Start **KATAM probe** from the HOME Menu. Leave the lid open and press nothing.
   It takes about 20 seconds.
4. When the bottom screen says "Press START to exit", note the passed and failed counts and
   press START. The HOME Menu should come back normally.
5. Collect `/3ds/katam/probe.txt` from the SD card. It holds everything shown on screen and
   no addresses, names or serial numbers.

`probe.3dsx` can be started from the Homebrew Launcher instead, including over Wi-Fi: press Y in
the launcher, then `3dslink -a CONSOLE_IP build/probe/probe.3dsx`. Run the `.cia` at least once,
because its launch settings differ.

If it freezes or shows an error screen: photograph the screen, hold POWER until the console turns
off, and collect `probe.txt`. Every line is written as it happens, so the last one shows where it
stopped.

To remove it: System Settings > Data Management > Nintendo 3DS > Software, or FBI.

### Risks

- It writes only `/3ds/katam/` on the SD card. It does not touch system memory (NAND), saves or
  settings.
- It uses Luma3DS system calls that change its own memory layout. The likely failure is a freeze or
  an error screen, cleared by powering off. As with any app, turning the power off during an SD write
  can damage files on the card.
- It changes CPU speed and the core 1 time share while running. Neither setting is saved.

## What is proven where

"Emulator" is Azahar 2127.1.1 in New 3DS mode. An emulator result is not a hardware result.
"Yes, in the game" was seen in logs of the game on a New 2DS XL, not with the probe.

| Question | Emulator | Console |
|---|---|---|
| All 8 regions map at the original addresses; every word reads back | yes | yes, in the game |
| 64 copies of EWRAM, 512 of IWRAM and 2 of the upper VRAM show the same memory, every page | yes; caches are not modelled | yes, in the game, for the copies it checks at the start |
| Mapping up to 1 MB of copies in one call (not used by the game) | refused | open; the probe tries it last |
| Memory the kernel uses for the page tables of the copies | not modelled | open; the probe reports it |
| A page at address 0 | accepted | yes, in the game |
| Nothing else occupies 02000000-0A000000 at launch | yes | open |
| Memory stays intact with GPU, sound, sockets and a second thread running | yes | open |
| Unmaps cleanly, maps and unmaps 50 times, exits with START | yes | open |
| ROM can be made read-only after loading | accepted; not tested with a write | open |
| `.cia` installs and starts in 124 MB mode | yes | yes, in the game |
| UDP to a server | yes, on loopback | yes, in the game |
| Mapped memory is cached and as fast as heap | no: timing is not modelled | open |
| 804 MHz and L2 are on | no: the call is not implemented | open |
| Cores 1, 2, 3 | threads run, but it cannot report which core | open |
| Snapshot and rollback cost | code runs; times are meaningless | open |
| `svcControlMemoryUnsafe` (spare route) | not implemented | open |

Core 3 is documented as refused to applications. Core 2 needs `CanAccessCore2` in the RSF. Core 1 is
shared with the system and needs `APT_SetAppCpuTimeLimit`.

## The memory map

The stock libctru heap starts at 08000000, where the ROM belongs. `gbamap.c` replaces
`__system_allocateHeaps`: the heap starts at 0A000000 (up to 64 MB) and the linear heap is 24 MB.
Define `__ctru_heap_size` or `__ctru_linear_heap_size` to change that.

- ROM and save, 08000000 + 16.1 MB: ordinary `svcControlMemory`. 64 KB of zeros follow the save area.
  Reads past the end of the ROM land in the save area.
- EWRAM to OAM: Luma's `svcMapProcessMemoryEx` maps heap pages a second time at the GBA address.
  `svcControlMemoryUnsafe` is the fallback.
- These copies are mapped as shared, not private. The kernel would take private ones off its memory count when the
  program ends, although it never counted them, and other programs then started with less memory. They are unmapped
  with `svcControlMemoryUnsafe`, because `svcUnmapProcessMemoryEx` only takes whole blocks of joined copies.
- Mirrors, because the original game reads them: EWRAM 64 times over 02000000-02FFFFFF, IWRAM 512
  times over 03000000-03FFFFFF, the upper 32 KB of VRAM again at 06018000. The same heap pages are
  mapped again, so this costs no memory of the app. Left out: VRAM above 06020000, and I/O, palette
  and OAM, which repeat every 1 KB; 4 KB pages cannot do that.
- Each megabyte of the two ranges needs a page table of 1 KB in the kernel, 30 more than without the
  far mirrors. This follows from the ARMv6 table format; where the kernel takes them from is not
  documented. All 512 copies of IWRAM cost 15 of these, the last copy alone would cost 1.
- One call maps one copy, 583 calls in all, and Luma flushes the caches in each. So there is a time
  limit: the first megabyte of each range and its last copy are always tried, then the rest of EWRAM
  and the rest of IWRAM while less than 100 ms have passed since the mapping began (1.5 s on an Old 3DS).
- `GBAMAP_BIG_CALLS` maps what is there already again as a whole, up to 1 MB: about 47 calls. Azahar
  refuses this, so it is only an experiment in the probe.
- What is missing, refused or left out for time, is named in `gbamap_warning()`; the game still starts.
- Nothing else uses 02000000-03FFFFFF in an app of this size: it is the upper part of the range for
  program code, which starts at 00100000. The probe checks that it is empty at launch.
- Cache aliases are safe, see below.
- One zeroed page at address 0, for fields read through a NULL pointer. Luma's
  `svcMapProcessMemoryEx` has no lower limit of its own; it asks the kernel whether the range is
  free. Whether the kernel agrees is not documented. A refusal is only a warning.
  The page is not part of a snapshot: a write to it would stay and could differ between consoles.
  It also hides mistakes, so test builds leave it out: `GBAMAP_NO_ZERO_PAGE`, or `-DAUTOTEST` when
  compiling `gbamap.c`. The emulator then logs each access through NULL as "unmapped".
- Mirrors and the page at 0 are unmapped before the memory behind them is freed. If an unmap fails,
  that memory is kept.
- `svcControlMemoryUnsafe` cannot map the same pages twice, so the fallback has no mirrors.
- After each mapping the kernel is asked whether the memory is really there, because a missing system
  call can report success.
- The GPU and DSP cannot read these regions. Copy textures and samples to the linear heap.

```c
if (!gbamap_init(GBAMAP_AUTO)) show(gbamap_error());
else if (*gbamap_warning()) log(gbamap_warning());
```

### One page at several addresses, and the data cache

A cache indexed by virtual address can hold two copies of one page, one of them stale, if the
page's addresses differ in the index bits above the page offset (its "colour").

- The first-level data cache is 16 KB with 32-byte lines (`D_CACHE_SIZE` and `CACHE_LINE_SIZE` in
  libn3ds, `source/arm11/drivers/cache.s`). A way is therefore at most 16 KB, whatever the number of
  ways, and the index uses address bits 5 to 13 at most. The page offset covers bits 0 to 11, so the
  colour is at most bits 12 and 13: addresses that differ by a multiple of 16 KB share it. With
  4 ways of 4 KB there would be no colour at all.
- The New 3DS second-level cache is indexed by physical address, so aliases do not matter to it
  (true of the L2C-310 design in general; not measured here).

| Memory | Addresses | Apart | In 16 KB steps | Same colour |
|---|---|---|---|---|
| EWRAM | 02000000 + n x 00040000, n = 0 to 63 | 256 KB | 16 | yes |
| IWRAM | 03000000 + n x 00008000, n = 0 to 511 | 32 KB | 2 | yes |
| VRAM, upper 32 KB | 06010000, 06018000 | 32 KB | 2 | yes |

The heap pages behind them are not used through their own address while mapped:

- They are private to `gbamap.c`, which only passes their address to the mapping call and to `free()`
  after unmapping. The page for address 0 is cleared before it is mapped.
- The allocator keeps its records in the 8 bytes before a block and directly after it, which is
  outside these pages because each block is a whole number of pages.
- They start at multiples of 16 KB, so even such an access would have the same colour.
- Luma flushes the whole data cache after each mapping and unmapping.

`gbamap_check_mirrors()` tests this on the machine at every start. For the original, the first three
copies, one at 1 MB, one at 8 MB and the last, as far as they exist, it loads every address of a page
into the cache, writes through one and reads through the others, at once and again after 128 KB of
other reads. The probe also reads every page of every copy.

### Alternative: relocation (not built)

If a console refuses the low addresses, the RAM regions can move above the ROM, which needs no Luma
calls. The costs: every fixed address in the C code must go through a base constant; pointers to RAM
stored in the ROM image must be found and corrected at load time, where a data word that merely looks
like a pointer would be corrupted; and any address the game computes or compares numerically needs
review. ROM pointers stay valid, since the ROM does not move.

## Emulator runs

`tools/azahar.sh` runs a `.3dsx` or `.cia` and prints a result file from the emulated SD card. Its
header lists the options.

```
tools/azahar.sh -r 3ds/katam/probe.txt -u END build/probe/probe.cia
tools/azahar.sh -r 3ds/katam/probe.txt -u LEFT: -i probe/test_input.txt build/probe/probe.cia
```

- At most two instances run, each with its own data folder. Further starts wait. `AZAHAR_PAIR=2` uses a second pair.
- To test sockets, run `tools/udp_echo.py 27990 60` and put a file containing `echo=127.0.0.1:27990`
  on the emulated card with `-p FILE:3ds/katam/probe.cfg`.
- All emulator data stays in `build/azahar/`, enforced by the sandbox profile `tools/azahar.sb`.
  macOS services still update their own records when a game app starts: seen in
  `~/Library/Preferences` were `com.apple.GamePolicyAgent.plist` and
  `com.apple.LaunchServices/com.apple.LaunchServices.plist`. A crash of the emulator would also leave
  a report in `~/Library/Logs/DiagnosticReports`.
