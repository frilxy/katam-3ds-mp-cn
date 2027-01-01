# Diagnostics

Records what the game does so that the cause of a problem can be found from the files alone.
Requirements: `docs/DIAGNOSTICS.md`. File format: [FORMAT.md](FORMAT.md). Wireless link: [LINK.md](LINK.md).

## Reporting a problem

1. Touch **Report problem** on the bottom screen soon after it happened. Play goes on.
2. That is all. A crash, a hang, a desync, many slow frames in a second or broken-up sound are
   reported without the button.
3. The file is in `3ds/katam/diag/` on the SD card. If the console is paired, it arrives in `logs/` on
   the computer by itself, after an online game has ended. If not, copy the `.kdg` file with the newest number.

After a crash or a hang, start the game once more with the link on; the file is sent then.

The files hold inputs, timings, the save the game started from, a snapshot of the game and pictures of
both screens. Outside the pictures they hold no names or network addresses. The key of the wireless link is in `link.key`
next to them: do not pass that file on.

## Pairing the console (once)

Both must be on the same local network.

1. On the computer: `python3 tools/devlink.py pair`. The system may ask whether Python may accept incoming
   connections: allow it.
2. On the console: Settings, Debug link: on. It finds the computer by itself.
3. Both show the same six digits. Press A on the console. If the numbers differ, press B.

From then on `python3 tools/devlink.py run` is enough, also after a restart, an update of the game or a new
address. Nothing is asked again.

If the console says that the computer does not know it, choose "Forget this computer" and repeat the steps.
`devlink.py list` shows the paired consoles, `devlink.py forget` removes them.

If nothing is found: a guest network, or a router that keeps devices apart, does not pass the search on, and
a firewall may block UDP and TCP port 27886.

## Finding the cause

    tools/diag.py report FILE           likely causes first, times per frame, last events
    tools/diag.py replay FILE           plays the session again and stops at the first difference
    tools/diag.py replay --rollbacks    the same with every rollback as it happened
    tools/diag.py compare A B           two consoles of one game: first difference and its region
    tools/diag.py symbolize FILE        crash addresses as function, file and line
    tools/diag.py extract FILE DIR      save, state, pictures, frames.csv, log.txt

`symbolize` needs the ELF of that build. Store it when building:
`tools/diag.py keep-symbols build/ctr/katam-full.elf BUILD_HASH`. The newest five are kept, compressed.

`replay` needs the node build of the game (`make -C port/core`) and the ROM in `rom/`.

`diag_session.online` must say whether the game was started with `KatamStartSession`: the replay does the same.

| Result of replay | Meaning |
|---|---|
| reproduced, no difference | the game logic did this from these inputs; debug it on the computer |
| difference without `--rollbacks` | the console differs from the computer, or a snapshot misses something |
| difference only with `--rollbacks` | a snapshot or a replayed frame misses something |

## Adding calls

`diag.h` is the whole interface. Every call may be made at any time from any thread, never blocks,
and does nothing before `diag_init`.

```c
diag_init(&config);                 /* after the clock speed was set */
diag_link_start();                  /* after socInit, if the player switched it on */
diag_session_start(&session);       /* a game begins: ROM hash, save, seed, slots */
diag_hash(0, hash, regions, n);     /* the state before the first frame */

    diag_frame_begin(frame);        /* each displayed frame */
    diag_input(frame, keys, cpu);   /* each frame that runs for the first time */
    diag_timer_start(DIAG_T_SIM); ... diag_timer_stop(DIAG_T_SIM);
    diag_frame_end();

diag_session_end("left the game");
diag_link_stop();                   /* before socExit; diag_link_stop_within(ms) where nothing may wait long */
diag_shutdown();
```

- **A new failure path:** `diag_event(DIAG_E_NOTE, value, value, "what happened")`. The text must be a
  literal. For something that must never happen use `DIAG_E_ASSERT`, which also makes a report.
- **A new part of the frame:** time it. What is not timed is shown as "other".
- **Waiting for the display** belongs in `DIAG_T_IDLE`, or every frame looks full.
- **Loading or other long waits** without frames: `diag_pause(1)`, or the hang watchdog (3 s) fires.
- **A coroutine:** give its stack to `diag_second_stack`, or a hang in it shows only the outer calls.
- **Giving up:** use `__builtin_trap()` instead of `abort()`. It is saved like a crash, with registers and
  stack; `abort()` ends the program before the last second is written.
- **Rollback:** pass `diag_net_trace` to the session as its trace function (`diag_net_trace.h`). It
  keeps stalls, holds and remote inputs in order, which the replay needs. Send hashes with `diag_hash`
  and their regions; without regions a desync cannot be narrowed down.
- **Threads:** the first seven besides the frame thread get a ring each. Call `diag_thread_done` in a
  thread that ends.
- `-DDIAG_DISABLED` turns every call into an empty inline.
- `link_app.c` connects the app's `link_if.h` to the link.

The game thread only writes to memory. A writer thread on another core does the rest. A report copies the
state and one screen per frame on the game thread, over three frames, so a frame may be late then. The copies are therefore
from a few frames after the report's own frame (2 to 6 so far). Each says from which: `diag.py report` prints it, and
`diag.py replay` ends with the frame of the state. Online that state may hold guesses: compare it with `replay --rollbacks`.

`diag_init` does not touch the SD card. The writer thread first looks through the folder; until then everything
is kept in memory (the frame thread's ring lasts at least 13 s) and `diag_ready` returns 0. Ask it before
showing what `diag_last_run_failed` says, and whether the folder can be used at all (-1).

Memory: about 1.4 MB plus the state copy.

Files: at most 64 MB for all logs together, and at least 8 MB of the card stay free for the game's saves. The
writer thread looks at the free space when it opens a file, after each MB and once a minute.

What is deleted, in this order: the oldest first, whether log or report; a report that was not sent counts as six
files younger. The logs of the last three sessions stay, unless the 8 MB or the 64 MB cannot be kept in another
way. If space runs short, logging stops until the next session and one line says so. If the card is full all the
same, the log gives everything back, the current one last. It only deletes its own files.

In the menus old logs are removed one at a time until fewer than 30 are left. Offline play slows this down,
online play stops it.

## Tests

    make -C port/diag test          all tests, several at a time (tools/tests/run.py)
    make -C port/diag cost          instructions per call, time per frame on this computer
    make -C port/diag emu           test app for an emulator or a console
    python3 -m unittest discover -s tools/tests

| Checked where | |
|---|---|
| This computer | format, truncation at every byte, full rings, threads, rotation, link, replay |
| Emulator | writer thread, files, report with state and screens, start and stop of the link |
| Only on a console | exception handler, real cost per frame, SD card speed, the link over Wi-Fi |
