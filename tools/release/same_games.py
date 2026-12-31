"""same_games.py DIR_A DIR_B [GAMES] : every online game of a against the one of b that began with the same save, by the state checks.
Fails if a check differs, or if fewer than GAMES (1) pairs with at least 5 common checks are there."""
import glob, sys
sys.path.insert(0, "tools"); import diag
a, b, want = sys.argv[1], sys.argv[2], int((sys.argv + ["1"])[3])
L = []
for d in (a, b):
    L.append([])
    for f in sorted(glob.glob(d + "/*-game-*.kdg")):
        l = diag.load(f)
        if l.number("online"): L[-1].append((f[-24:-4], {h.frame: h.total for h in l.hashes}))
bad = pairs = 0
used = set()
for fa, ha in L[0]:
    for fb, hb in L[1]:
        both = set(ha) & set(hb)
        if fb in used or 0 not in both or ha[0] != hb[0]: continue
        used.add(fb)
        off = sorted(k for k in both if ha[k] != hb[k])
        print(fa, fb, len(both), "state checks,", "DIFFERENT at %s" % off[:8] if off else "all equal")
        bad += bool(off); pairs += len(both) >= 5
        break
if pairs < want: print("only", pairs, "games to compare, not", want); bad = 1
print("FAILED: the consoles differ" if bad else "GAMES EQUAL"); sys.exit(bool(bad))
