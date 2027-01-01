"""cardcheck.py BEFORE AFTER [LOG.kdg] : the saves of a card, before and after a run (folders like 3ds/katam; AFTER may be flat).
Without a log: every file is the same byte for byte and there is no new one: a guest, or nothing was played.
With the log of an online game that this console hosted: old saves (single.sav, online*.sav) are the same, one save in the list has moved on or is
new, and all others are the same. Prints the name of that file, for savecheck.py.
--old: BEFORE was made on the computer from the same old saves, the console did it by itself. Dates may differ then."""
import pathlib, sys
took_over = sys.argv[1] == "--old"
if took_over: del sys.argv[1]
GAME = 4752  # what comes after belongs to the list: name, date, players
def files(d):
    d = pathlib.Path(d)
    return {p.name: p.read_bytes() for f in (d, d / "saves") if f.is_dir() for p in f.iterdir()
            if p.is_file() and (p.name.startswith(("save-", "single", "online")) and p.suffix == ".sav" or p.name == "taken")}
a, b = files(sys.argv[1]), files(sys.argv[2])
other = sorted(n for n in a.keys() | b.keys() if a.get(n) != b.get(n))
if len(sys.argv) < 4:
    if other: sys.exit("FAILED: not the same as before: " + " ".join(other))
    print("the same as before:", " ".join(sorted(a)) or "no saves", file=sys.stderr); sys.exit()
gone = [n for n in a if n not in b]
if gone: sys.exit("FAILED: gone: " + " ".join(gone))
if any(not n.startswith("save-") for n in other): sys.exit("FAILED: changed: " + " ".join(other))
moved = [n for n in other if a.get(n, b"")[:GAME] != b[n][:GAME]]
if took_over: other = moved
if len(moved) != 1 or len(other) != 1: sys.exit("FAILED: one save should have moved on, not: %s; changed: %s" % (" ".join(moved) or "none", " ".join(other) or "none"))
print(moved[0])
