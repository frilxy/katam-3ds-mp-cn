#!/bin/bash
# bash tools/release/colours.sh : the Collection Room from the lobby and the colours of the Kirbys, with the test build in build/ctr/auto (or CIA=).
# Two games over the real server, two consoles each: paints of our own that move (RAINBOW, CRYSTAL) on New 3DS, then paints of the
# original on Old 3DS, from a save with all treasures (tmp/release/saves/complete.sav). Exit code 0 only if both scripts came to their end without a FAILED, the server and the logs saw no
# desync, all state checks of both logs are equal, and the game had the colours that were chosen.
cd "$(dirname "$0")/../.." || exit 1
export P=$PWD PYTHONDONTWRITEBYTECODE=1; T=tmp/release
one() { # NAME MODEL COLOURS [options for azahar.sh] : ctr/test/NAME_{a,b}.txt. COLOURS: of the two players, as the log says them
  local n=col_$1 i
  SCRIPT=ctr/test/$1 EXTRA="-m $2 $4" TIME=240 bash tools/release/online.sh $n 60 10 1.0 > $T/on_$n.out 2>&1
  for i in a b; do
    grep -q "^$i: status 0 .*end$" $T/on_$n.out || { echo "$1: console $i did not finish, see $T/on_$n.out"; return 1; }
    [ -s $T/on_${n}_$i.kdg ] || { echo "$1: no log of console $i"; return 1; }
  done
  grep FAILED $T/on_${n}_a.txt $T/on_${n}_b.txt && return 1
  grep -i desync $T/on_$n.server && return 1
  python3 tools/diag.py compare $T/on_${n}_a.kdg $T/on_${n}_b.kdg > $T/on_$n.cmp || { echo "$1: see $T/on_$n.cmp"; return 1; }
  grep 'state checks' $T/on_$n.cmp | grep 'all equal' || { echo "$1: state checks, see $T/on_$n.cmp"; return 1; }
  python3 - "$3" $T/on_${n}_a.kdg $T/on_${n}_b.kdg <<'PY' || { echo "$1: colours"; return 1; }
import sys
sys.path.insert(0, 'tools')
import diag
for f in sys.argv[2:]:
    got = diag.colours(diag.Log(open(f, 'rb').read()))
    if got[:2] != [int(x) for x in sys.argv[1].split(',')]:
        sys.exit('%s: the colours are %s' % (f, got))
PY
  echo "$1: ok, colours $3"; }
[ -s $T/saves/complete.sav ] || { echo "$T/saves/complete.sav is missing"; exit 1; }
one paints new 20,23 && one room old 4,5 "-p $T/saves/complete.sav:3ds/katam/saves/save-0001.sav"
