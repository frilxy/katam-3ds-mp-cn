# Diagnostics

Goal: find the cause of a problem from the recorded files alone.

## Rules

- Never changes the simulation, never enters snapshots or state hashes, adds no input latency.
- Game thread: no formatting, file or network calls, no locks, no allocation. It writes fixed-size
  records to a ring in memory. A low-priority thread on another core does the rest.
- Budget: under 0.1 ms per frame on the game thread. Not yet measured on a console, on against off;
  `make -C port/diag cost` counts the instructions.
- A full ring drops records and counts the drops. It never blocks the game.
- Bounded on the SD card: 64 MB in total, the oldest go first. The last three sessions are kept as long as that
  is possible. At least 8 MB stay free, so that the game can always save.
- No Wi-Fi names, IP addresses or friend lists in the files, and the slot in place of the nametag. The pictures
  in a report are the exception: they show what was on both screens, nametags included.

## What is recorded

1. **Header:** build hash, ROM hash, console model, clock and L2 state, slot, seed, game
   id, the starting save, settings.
2. **Replay stream:** each frame's inputs for all four slots, CPU mask, and the local frame at which
   each remote input arrived. With the header this reproduces the session exactly, rollbacks included.
3. **Per frame:** time for simulate, replay, snapshot, restore, draw, mix, present and spare time;
   rollback depth, replayed frames, stalls, pacing correction; audio buffer level and underruns;
   packets in, out, late and lost; RTT; room id per player; object count.
4. **Hashes:** confirmed state hash every 60 frames, with per-region sub-hashes, so a desync names the
   region and the first bad frame.
5. **Events:** menu and lobby changes, room changes, deaths, saves, stub functions reached,
   refused memory transfers, asserts, HOME, sleep, Wi-Fi loss.
6. **Crash:** registers, stack, current frame, and the last records, from an exception handler.
   Hang watchdog: no frame for 3 s writes the same.

## Reporting a problem

A **Report problem** touch button on the bottom screen (and an automatic trigger on a crash, hang,
desync, 10 slow frames in a second or an audio underrun burst) saves a bundle: the session so far, a
state snapshot, both screens, and the last 60 s in full detail. Play continues.

## Wireless link

`tools/devlink.py` runs on a computer in the same local network. Off by default; the player switches it on in
the settings. The console finds the computer by itself. The first time, both show the same six digits and the
player confirms them once on the console; after that it connects without a question. It streams the live log
and sends reports and the speed test's result to `logs/`. The computer can only receive: it cannot write files
on the console, run anything or change the game. There is no traffic during an online game unless that is
switched on too. If the computer is absent nothing changes: reports wait on the SD card. A remote console keeps
its reports on SD, to be sent as a file. Details: `port/diag/LINK.md`.

## On the computer

- `tools/diag.py report <bundle>`: a plain summary, with likely causes first.
- `tools/diag.py replay <bundle>`: runs it in the build for the computer, checks each hash, stops at the first
  difference or at the frame of the state in the report, and can write pictures and state.
- `tools/diag.py symbolize <bundle>`: addresses to function, file and line, using the ELF kept for
  that build hash in `build/symbols/`.
- `tools/diag.py compare <a> <b>`: two consoles from one session side by side.
