# Hardware probe

A small app that checks whether a New 3DS can hold the GBA memory map at its original
addresses, and measures what the port depends on: memory speed, CPU cores, snapshot cost.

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

| Question | Emulator | Console |
|---|---|---|
| All 8 regions map at the original addresses; every word reads back | yes | open |
| Nothing else occupies 02000000-0A000000 at launch | yes | open |
| Memory stays intact with GPU, sound, sockets and a second thread running | yes | open |
| Unmaps cleanly, maps a second time, exits with START | yes | open |
| ROM can be made read-only after loading | accepted; not tested with a write | open |
| `.cia` installs and starts in 124 MB mode | yes | open |
| UDP to a server | yes, on loopback | open |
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
- After each mapping the kernel is asked whether the memory is really there, because a missing system
  call can report success.
- The GPU and DSP cannot read these regions. Copy textures and samples to the linear heap.

```c
if (!gbamap_init(GBAMAP_AUTO)) show(gbamap_error());
```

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

- At most two instances run, each with its own data folder. Further starts wait.
- To test sockets, run `tools/udp_echo.py 27990 60` and put a file containing `echo=127.0.0.1:27990`
  on the emulated card with `-p FILE:3ds/katam/probe.cfg`.
- All emulator data stays in `build/azahar/`, enforced by the sandbox profile `tools/azahar.sb`.
  macOS services still update their own records when a game app starts: seen in
  `~/Library/Preferences` were `com.apple.GamePolicyAgent.plist` and
  `com.apple.LaunchServices/com.apple.LaunchServices.plist`. A crash of the emulator would also leave
  a report in `~/Library/Logs/DiagnosticReports`.
