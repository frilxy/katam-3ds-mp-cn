# relonline.sh DELAY JITTER LOSS : two exact release files and the real server, two games in one run, by buttons/twice_{a,b}.txt.
# DELAY in ms from player to player, one way. Results in tmp/release/rel/onDELAY_{a,b}. CHECK=1: only the checks
cd "$(dirname "$0")/../.." || exit 1; export P=$PWD PYTHONDONTWRITEBYTECODE=1 TMPDIR=$PWD/tmp/release/rel
N=on$1; R=tmp/release/rel; S=$R/$N.server; bad=0
no() { echo "FAILED: $N: $*"; bad=1; }
if [ "$CHECK" != 1 ]; then
python3 -u ctr/test/play_server.py 27995 7 "$@" > $S 2>&1 & J=$!
go() { CFG="nametag=$2\nserver=127.0.0.1:27995\nlog_view=0\npicture=wide\n" bash tools/release/rel.sh ${N}_$1 tools/release/buttons/twice_$1.txt new 175 $1 - 230 100; }
go a Ann & A=$!
( until grep -q "(Ann) joined" $S || ! kill -0 $J 2>/dev/null || ! kill -0 $A 2>/dev/null; do sleep 1; done; go b Ben ) & B=$!
wait $A $B; kill -TERM $J; wait $J 2>/dev/null
fi
cat $S; grep -qi desync $S && no desync
A=($R/${N}_a/*-game-*.kdg) B=($R/${N}_b/*-game-*.kdg)
[ ${#A[@]} = 2 ] && [ ${#B[@]} = 2 ] && [ -s "${A[1]}" ] && [ -s "${B[1]}" ] || { no "not two games on both consoles"; exit 1; }  # without a file, diag.py takes an older log
python3 tools/release/same_games.py $R/${N}_a $R/${N}_b 2 || no "the consoles differ"
mkdir -p $R/none; python3 tools/release/cardcheck.py $R/none $R/${N}_b || no "the guest has saved something"
python3 tools/release/savecheck.py "${A[0]}" "${A[1]}" || no "the second game does not go on from the first"
F=$(python3 tools/release/cardcheck.py $R/none $R/${N}_a "${A[1]}") && python3 tools/release/savecheck.py "${A[1]}" $R/${N}_a/$F || no "the save of player 1"
python3 tools/release/statecheck.py "${A[1]}" || no "the problem report"
for f in "${A[@]}" "${B[@]}"; do python3 tools/diag.py report --events 9999 "$f" | grep "frames in\|enters room\|CPU-controlled\|deepest\|round trip\|reported at" | cut -c1-130; done
[ $bad = 0 ] && echo "ONLINE CHECKED: $*"; exit $bad
