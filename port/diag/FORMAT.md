# File format, version 1

One session is one append-only file, `NNNNN-KIND-UUUUUUUU.kdg` (KIND `app`, `game` or `crash`; U: random
id). All numbers are little endian. Reader: `tools/diag.py`. Writer: `diag_writer.c`.

Empty files with the same name mark its state: `.run` still open (or the run ended badly), `.rep`
reported, `.snt` sent to the computer.

    file   = "KATAMDIA"  u16 version  u16 header size (16)  u32 id  chunk*
    chunk  = "KDGc"  u8 type  u8 thread  u16 flags  u32 sequence  u32 length  u32 crc  payload

`crc` is CRC-32 over the first 16 bytes of the chunk and the payload. A payload has at most 65,536 bytes.
Each chunk can be read without the ones before it, so a file cut off or damaged anywhere loses only
the chunks that are hit: a reader looks for the next `KDGc` with a correct sum. Flag 1 marks frame
timings, which are thinned out in long sessions. Readers skip unknown chunk types.

| Type | Payload |
|---|---|
| 1 header | `key=value` lines: build, console, session |
| 2 records | see below |
| 3 block | save, state or screen, in parts |
| 4 crash | registers and stack |
| 5 report | `key=value` lines: id, automatic, reason, frame, time_us |
| 6 end | `key=value` lines: reason, misuse, disk_errors, truncated |

## Records

Starts with a varint, the base time in µs since the start of the program; then records up to the end.
`u` is a varint (7 bits per byte, low first), `s` a zigzag varint. The first byte holds the type in its low
and extra bits (`hi`) in its high half. `Δt` is the difference to the last time in the chunk; other
Δ values start from 0 in each chunk.

| Type | Contents |
|---|---|
| 1 frame | s Δt, s frame − previous − 1, u period µs, u timer mask, u µs per timer set, u counter mask, s per counter set |
| 2 input | s frame − previous − 1, u8 mask, u keys per slot in bits 0-3, u8 CPU mask if bit 4 |
| 2, hi bit 0 | u count: the same input for that many further frames |
| 3 remote | hi: slot, +4 same keys as before, +8 next frame. s Δ local frame, [s frame − previous − 1], [u keys] |
| 4 hash | s Δt, u frame, u64 hash, u8 count, u32 per region |
| 5 event | s Δt, u8 kind, s a, s b, u text number (0 none), [u length, bytes] if the number is new |
| 5, hi bit 0 | the same, but `a` events of this kind were left out |
| 6 step | hi: 0 stall, 1 hold, 2 rollback, 3 CPU. s Δ local frame, u frame, s value |
| 8 drops | s Δt, u8 thread, u lost records, u lost inputs, hashes and steps |
| 9 system | s Δt, s Wi-Fi 0-3, s battery 0-5, u free KB; −1 unknown |

Remote and step records are in the order in which they happened. The names of timers, counters and events
are the enums of `diag.h`, in that order; new ones are added at the end only. Version 0.12.0 of the app added the
counters waits_for, unconfirmed, delay_ms, send_every, left_out and net_errors; a reader skips counters that it
does not know, by the mask.

A hash with frame F is the state before frame F runs.

Header key `colours`: those of the Kirbys in slots 0 to 3 of an online game, 0 to 13 or 255 for the slot's own. They are part of
the state. Without the key all are 255, as before version 0.12.1.

## Block

    u8 kind (1 save, 2 state, 3 top, 4 bottom)  u8 codec  u8 unsafe  u8 0  u16 width  u16 height
    u32 frame  u32 report id  u32 total size  u32 offset  u32 size of this part  u32 0  data

Codec 0 is plain. Codec 1 packs 16-bit units as runs: a varint V, then one unit to repeat V >> 1 times if
V is odd, or V >> 1 plain units if it is even. Screens are RGB565, rows from the top. `unsafe` means that it
was copied after a crash or a hang and may be inconsistent.

`frame` of a state with F is the state before frame F runs, as with a hash; of a screen, the picture on it at the end of the
refresh that began with frame F. In a report these are later than the `frame` of chunk 5, which is when it was asked for.

## Crash

    u32 kind (1 crash, 2 hang, 3 the end of the second stack, after 2)  thread  type  fsr  far  fpexc  fpinst  fpinst2  frame
    u32 bit mask of the running timers  u32 registers  u32 stack size
    u64 address of the stack copy  u64 per register (r0-r12, sp, lr, pc, cpsr)  stack

Thread 252 is one that never used diagnostics, 253 the writer and 254 the link. Header key `anchor_diag_init` is the address of `diag_init` in
that run: its distance to the address in the ELF gives the load offset.
