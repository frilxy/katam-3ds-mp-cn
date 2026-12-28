# Stress test: the heaviest moments of the game

An online tick on the console has to fit between two pictures, 16.74 ms: back to an old snapshot, up to 12 frames again with new
snapshots on the way, the new frame with drawing and sound, the textures, the map and the network. This test runs the console's own
build of the game (ARM instructions) in a model of the ARM11 with its caches, on stored recordings of the worst moments that a search
found, and says what such a tick costs.

    make -C port/ctr/test/stress                 less than a minute with JOBS=3
    make -C port/ctr/test/stress LIB=file.a      another game library than build/game3ds/libkatam.a

For every scene in `scenes.json` it fails when

- the worst frame on either console, the worst tick with 12 replays on a New 3DS or the one with 4 replays on an Old 3DS is more than
  10 % above its budget,
- effects or tasks are refused, or memory, sprite memory or a collision list of a room runs out, more often than in the budget,
- the other players' buttons arrive 8 frames late, are guessed, corrected and replayed, and the confirmed states are not those of the
  same game without any delay,
- in a scene with `"states"` (the opening, 7,120 frames of single play), the library plays any part of the whole recording differently
  from the node core, by the hashes in the recording. After a wanted change of the game or of the hash make both builds and record it
  again: `node scenes.js scenes/opening.rec opening 0 1`.

`UPDATE=1` takes what was measured as the new budget. Do that only for a wanted change, and look at `scenes.json` in the diff.

`SPOIL=0x02020F20` is the control for the last point: every restore gets one byte wrong, and nearly every scene has to fail.

## What fits

Budgets are what was measured, in ms. 16.74 is the limit.

- New 3DS: every scene fits with 12 replays. Tightest: four players going through doors at once (14.8), because each snapshot then copies
  the maps of the room and new video memory.
- Old 3DS: 4 replays fit in most scenes when the picture is left out; at the doors they do not (17.2). 8 replays take 17 to 26.
  An Old 3DS goes back 8 frames all the same: such a tick is caught up in the next refresh, while waiting for buttons slows everybody down.
- Old 3DS, single pictures above the limit in the wide view: the first picture of the map (20.7), a plain white one in the opening (22.6),
  the first picture of some rooms (up to 20.3) and the grey screen after the last hit at a boss (17.2). The classic view stays below 16.

## All memory after rollbacks

    make -C port/ctr/test/stress restores JOBS=4        28 parts of less than ten minutes, about 50 minutes; CONSOLES="0 1" for a half
    make -C port/ctr/test/stress restores-control       what has to fail there, less than a minute

Every recording in `sessions/` runs on each of the four consoles, goes back 1 to 12 frames in every frame, and all memory is compared byte
for byte with a straight run of the same library (`restores.c`). Left out are only the bytes that `port/ppu/test/wide_unread.js` proves
unread. `turn1` to `turn3` are the fight in which Dark Mind turns the picture upside down, and with it the list of sprites.
Run it after every change to snapshots, to the lean copies or to what a frame without a picture leaves out.

## Tools

| File | What |
|---|---|
| `model.c` | the model; its first lines list the options (view, console, frames, profile by function, late buttons) |
| `scenes.js` | plays a scene in the node core and records it: `node scenes.js OUT.rec ability 25 143,3,3 4 1`. The kinds are listed in the file |
| `tour2rec.js` | makes a recording of a session of `../tour.js` or of `port/core/tests/reference` |
| `log2rec.js` | makes a recording of a console's log, and says when somebody has Magic. It holds the player's save: keep it in `tmp/` |
| `check.js` | the test |
| `restores.c`, `restores.js` | all memory after rollbacks, see above |
| `sessions.js` | makes the recordings in `sessions/` again after a change of the game; `wide_core.js` lets the node core play as the console does |

The node core and the game library must come from the same sources, otherwise the state hashes in a new recording do not fit
(`KATAM_CORE` names another core than build/core). The other stored recordings do not depend on that: the test compares the library with itself.

In single play the setting of the picture decides which objects live (`port/core/wide_rule.h`), so a recording with mask 0 fits only the wide
view, in which `record.js` makes it. With `VIEW=classic` its hashes differ from the first room on. A session is the same in both views.

To store a scene: put the recording into `scenes/`, add a line to `scenes.json` with the frames to time, and run with `UPDATE=1`.
A recording holds buttons, jumps and small writes to memory, never a save or data of the game.

## How far the numbers can be trusted

The model is fitted to consoles, it does not replace them. The factors are `kFit` in `model.c`.

- **New 3DS:** 41,800 frames of real online games on a New 2DS XL (version 11, 2 and 3 players). The replayed logs have the same states,
  and the frame times go up and down together (correlation 0.66 to 0.85). The slowest tick in those logs was 11.4 ms.
- After every picture the system empties the caches, L2 included, because `C3D_FrameEnd(0)` writes back all linear memory. So each frame of a
  New 3DS starts cold. With that, one factor fits 2,926 frames of a log of version 0.12.0: 0.13 ms are left over per frame, 0.21 without.
- **Old 3DS:** 335 frames of a single player's log and the speed test. Its costs of snapshots and replays in an online game are assumed.
  After a rollback an Old 3DS leaves the picture out if it does not fit, for at most two refreshes in a row (`ctr/source/pacing.h`). The model
  always leaves it out.
- Loading from the card, the system's own work and waiting for the network are not in the model.
