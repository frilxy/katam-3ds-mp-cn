"""savecheck.py [--need N] LOG.kdg FILE... : is the last confirmed save of that online game on the card?
Plays the confirmed inputs of the log on the computer and lists every change of the save memory. Fails if no FILE holds the last
of them; only the part of the game counts, not what the list of saves has written behind it. FILE: a .sav, or the .kdg of the next game, for the save that one began with. --need N: fails too if the last save was
not made in the last N frames, because then the run proves nothing about leaving right after a save."""
import base64, json, pathlib, subprocess, sys, zlib
HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent.parent / "tools"))
import diag
args, need = sys.argv[1:], None
if args[0] == "--need": need, args = int(args[1]), args[2:]
log = diag.load(args[0])
if not log.number("online"): sys.exit("FAILED: not a log of an online game")
ops, end, why = diag.plan(log)
runs = [list(o[1:6]) for o in ops if o[0] == "run"]
# Confirmed: the inputs of all others are there, or the CPU has taken over.
cpu = {s.value & 3: s.frame for s in log.steps if s.kind == "cpu"}
for slot in range(4):
    if log.number("player_mask") >> slot & 1 and slot != log.number("local_slot") and slot not in cpu:
        end = min(end, max((r.frame for r in log.remotes if r.slot == slot), default=-1) + 1)
data = {"save": base64.b64encode(log.find_blob(diag.BLOB_SAVE).data).decode(), "mask": log.number("player_mask"), "seed": log.number("seed"),
        "slot": log.number("local_slot"), "frames": runs[:end]}
out = subprocess.run(["node", str(HERE / "savecheck.js")], input=json.dumps(data), capture_output=True, text=True, check=True).stdout.split()
saves = [(int(out[i]), out[i + 1]) for i in range(0, len(out), 2)]
have = {}
for p in map(pathlib.Path, args[1:]):
    d = diag.load(p).find_blob(diag.BLOB_SAVE).data if p.suffix == ".kdg" else p.read_bytes()
    have["%08x" % zlib.crc32(d[:4752])] = p.name
print("%s: %d confirmed frames, saves in frames %s" % (pathlib.Path(args[0]).name, end, " ".join("%d" % f for f, _ in saves)))
for f, c in saves:
    if c in have: print("  %s: the save of frame %d" % (have[c], f))
last, crc = saves[-1]
bad = []
if crc not in have: bad.append("the last save, of frame %d, is on no card" % last)
if need is not None and (last == 0 or end - last > need): bad.append("the last save was made %d frames before the end, so this run proves nothing" % (end - last))
print("FAILED: " + "; ".join(bad) if bad else "SAVES WHOLE, the last one %d frames before the end" % (end - last))
sys.exit(bool(bad))
