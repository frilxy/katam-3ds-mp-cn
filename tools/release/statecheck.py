"""statecheck.py LOG.kdg : replays an online problem report as it happened, up to the frame of the state it holds, and compares the memory.
Everything has to be the same but addresses of the program's own functions and data, which differ between console and computer, and
addresses in IWRAM, whose heap is laid out differently there. So of IWRAM itself only the game's own state checks tell something."""
import pathlib, shutil, struct, sys
HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent.parent / "tools"))
import diag
log = diag.load(sys.argv[1])
if not log.reports: sys.exit("FAILED: no problem report in this log")
state = log.copied(log.reports[-1]).get(diag.BLOB_STATE)
if state is None: sys.exit("FAILED: the report holds no state")
out = HERE.parent.parent / "tmp/release/statecheck"
r = diag.replay(log, None, bool(log.number("online")), diag.reported_end(log), outdir=out)
diag.print_replay(r, log)
got = (out / "state.bin").read_bytes(); shutil.rmtree(out)
REGIONS = [("EWRAM", 0x02000000, 0x40000), ("IWRAM", 0x03000000, 0x8000), ("IO", 0x04000000, 0x400), ("palettes", 0x05000000, 0x400),
           ("VRAM", 0x06000000, 0x18000), ("OAM", 0x07000000, 0x400), ("SRAM", 0x09000000, 0x8000)]
size = sum(n for _, _, n in REGIONS)
at_c, at_n, bad = len(state.data) - size, 0, r.mismatch is not None or r.frame != state.frame or r.checked < 5
for name, base, n in REGIONS:
    a, b = state.data[at_c:at_c + n], got[at_n:at_n + n]
    at_c, at_n = at_c + n, at_n + n
    x, y = struct.unpack("<%dI" % (n // 4), a), struct.unpack("<%dI" % (n // 4), b)
    diff = [i for i in range(n // 4) if x[i] != y[i]]
    ours = [i for i in diff if 0x00100000 <= x[i] < 0x01000000 or 0x00100000 <= x[i] & 0x1FFFFFFF < 0x01000000]
    heap = lambda v: 0x03000000 <= v < 0x03008000
    skip = set(ours) | {i for i in diff if heap(x[i]) and heap(y[i])}
    # Which sound channel a music track holds: the mixer takes it away when the note is over, and the computer's replay has no sound.
    chan = lambda i: name == "EWRAM" and 0x20080 <= 4 * i < 0x20EE0 and (4 * i - 0x20080) % 0x50 == 0x20 and all(v == 0 or heap(v) for v in (x[i], y[i]))
    skip |= {i for i in diff if chan(i)}
    rest = [i for i in diff if i not in skip]
    if name == "IWRAM":
        print("  IWRAM    not compared, %d words differ" % len(diff)); continue
    print("  %-8s %6d words, %d addresses, %d others differ%s" % (name, n // 4, len(skip), len(rest),
          "".join("\n    %08x: %08x, computer %08x" % (base + 4 * i, x[i], y[i]) for i in rest[:12])))
    bad |= bool(rest)
print("report frame %s, state before frame %d, replay up to %d" % (log.reports[-1].get("frame"), state.frame, r.frame))
print("FAILED: the state" if bad else "STATE OF THE REPORT REPRODUCED")
sys.exit(bool(bad))
