# relall.sh FILE.cia : the exact release file on both models, with buttons: speed test, single player with doors, online. Pictures: none, it has no way to make them.
cd "$(dirname "$0")/../.." || exit 1; export CIA=$1 PYTHONDONTWRITEBYTECODE=1 PROBE=tmp/release/rel/probe_new.txt; bad=0
no() { echo "FAILED: $*"; bad=1; }
R=tmp/release/rel; mkdir -p $R
# CHECK=1: only look at the runs that are there
if [ "$CHECK" != 1 ]; then
python3 tools/release/movie.py probe tmp/release/rel/probe.ctm 15
tools/azahar.sh -w 1700 -n a -t 14 -k tmp/release/rel/probe.ctm "$CIA" > tmp/release/rel/probe.out 2>&1; rm tmp/release/rel/probe.ctm
cp "build/azahar/a/home/Library/Application Support/Azahar/log/azahar_log.txt" $PROBE; python3 tools/release/movie.py make /dev/null /dev/null 5 $PROBE || no probe
( bash tools/release/rel.sh speed tools/release/buttons/speed.txt new 220 a tmp/release/saves/ref.sav 240; bash tools/release/rel.sh single tools/release/buttons/single.txt new 175 a tmp/release/saves/blank.sav 190 ) & A=$!
( export AZAHAR_PAIR=2; bash tools/release/relonline.sh 40 5 0 > $R/online40.out 2>&1; bash tools/release/relonline.sh 110 20 2.0 > $R/online110.out 2>&1 ) & B=$!
bash tools/release/rel.sh speed_old tools/release/buttons/speed_old.txt old 225 b tmp/release/saves/ref.sav 245; bash tools/release/rel.sh single_old tools/release/buttons/single_old.txt old 175 b tmp/release/saves/blank.sav 190; wait $A $B
fi
for n in 40 110; do cat $R/online$n.out; grep -q "^ONLINE CHECKED" $R/online$n.out || no "online at $n ms"; done
for n in speed single speed_old single_old on40_a on40_b on110_a on110_b; do
  grep -q "status 0\|^=== time limit" $R/$n/run.txt || no "$n run"; grep "FAILED\|CRASHED" $R/$n/run.txt && no "$n run"
  L=$(ls $R/$n/*-app-*.kdg | tail -1); [ -s "$L" ] || { no "$n has no log"; continue; }
  python3 tools/diag.py report --events 9999 "$L" | grep -q "session closed" || no "$n did not come back to the menu and end"
done
for n in speed speed_old; do F=$(ls $R/$n/speedtest*.txt | tail -1); [ -s "$F" ] && bash tools/release/speedcheck.sh "$F" || no "$n"; done
for n in single single_old; do for f in $R/$n/*-game-*.kdg; do [ -s "$f" ] || { no "$n has no log of a game"; continue; }
  python3 tools/diag.py report --events 9999 "$f" | grep "frames in\|enters room"; python3 tools/diag.py replay "$f" || no "$n against the computer's game"; done
  [ $(for f in $R/$n/*-game-*.kdg; do python3 tools/diag.py report --events 9999 "$f"; done | grep -c "enters room") -ge 2 ] || no "$n went through no door"; done
[ $bad = 0 ] && echo "RELEASE FILE CHECKED"; exit $bad
