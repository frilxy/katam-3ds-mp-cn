# Diagnostics

Goal: find the cause of a problem from the recorded files alone.

## Rules

- Never changes the simulation, never enters snapshots or state hashes, adds no input latency.
- Game thread: no formatting, file or network calls, no locks, no allocation. It writes fixed-size
  records to a ring in memory. A low-priority thread on another core does the rest.
- Budget: under 0.1 ms per frame on the game thread. Measured on hardware, on against off.
- A full ring drops records and counts the drops. It never blocks the game.
- Bounded on the SD card: 64 MB in total, oldest sessions deleted first, reported ones last.
- No Wi-Fi names, IP addresses or friend lists in the files. The nametag is replaced by the slot.

## What is recorded

1. **Header:** build hash, git commit, ROM hash, console model, clock and L2 state, slot, seed, game
   id, the starting save, settings.
2. **Replay stream:** each frame's inputs for all four slots, CPU mask, and the local frame at which
   each remote input arrived. With the header this reproduces the session exactly, rollbacks included.
3. **Per frame:** time for simulate, replay, snapshot, restore, draw, mix, present and spare time;
   rollback depth, replayed frames, stalls, pacing correction; audio buffer level and underruns;
   packets in, out, late and lost; RTT; room id per player; object count.
4. **Hashes:** confirmed state hash every 60 frames, with per-region sub-hashes, so a desync names the
   region and the first bad frame.
5. **Events:** menu and lobby changes, room changes, deaths, bosses, saves, stub functions reached,
   refused memory transfers, asserts, HOME, sleep, Wi-Fi loss.
6. **Crash:** registers, stack, current frame, and the last records, from an exception handler.
   Hang watchdog: no frame for 3 s writes the same.

## Reporting a problem

A **Report problem** touch button on the bottom screen (and an automatic trigger on a crash, hang,
desync, 10 slow frames in a second or an audio underrun burst) saves a bundle: the session so far, a
state snapshot, both screens, and the last 60 s in full detail. Play continues.

## Wireless link

`tools/devlink.py` runs on the Mac. The console only makes outgoing connections, only to a Mac it was
paired with by a code shown on the Mac, only on the local network, and only in development builds. It
streams the live log, sends bundles to `logs/`, and can receive a new build. If the Mac is absent
nothing changes: bundles wait on the SD card. A remote console keeps its bundles on SD, to be
sent as a file.

## On the Mac

- `tools/diag.py report <bundle>`: a plain summary, with likely causes first.
- `tools/diag.py replay <bundle>`: runs it in the Mac build, checks each hash, stops at the first
  difference or at the reported frame, and can write pictures and state.
- `tools/diag.py symbolize <bundle>`: addresses to function, file and line, using the ELF kept for
  that build hash in `build/symbols/`.
- `tools/diag.py compare <a> <b>`: two consoles from one session side by side.
