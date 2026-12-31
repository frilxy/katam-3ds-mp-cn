# runs.sh : one console with the test build, by the scripts in ctr/test. Results: tmp/release/{auto,run}_NAME.txt, game_NAME.kdg, shots_NAME/
# RUNS= other runs, CIA=, SPEED=
cd "$(dirname "$0")/../.." || exit 1; source tools/release/card.sh -; K="rom/katam.gba:3ds/katam/katam.gba"; S="home/Library/Application Support/Azahar/sdmc/3ds/katam"
printf 'nametag=Ann\nlog_view=0\npicture=classic_1.5x\n' > tmp/release/classic.txt; printf 'nametag=Ann\nlog_view=0\npicture=wide\n' > tmp/release/wide.txt
run() { # instance script time save config [slow]
  tools/azahar.sh -m ${MODEL:-new} -w 850 -s $([ $2 = sound ] && echo 100 || echo ${SPEED:-0}) -t $3 -n $1 "${WIPE[@]}" -p "$K" -p tmp/release/saves/$4:3ds/katam/single.sav -p tmp/release/$5.txt:3ds/katam/config.txt -p tmp/release/${6:-s0}.txt:3ds/katam/slow.txt -p port/ctr/test/natural.txt:3ds/katam/natural.txt -p ctr/test/route.txt:3ds/katam/route.txt -p ctr/test/route2.txt:3ds/katam/route2.txt -i ctr/test/$2.txt -r 3ds/katam/autotest.txt -u end ${CIA:-build/ctr/auto/katam-full.cia} > tmp/release/run_$2.txt 2>&1
  R=$?; D="build/azahar/$1/$S"; cp "$D/autotest.txt" tmp/release/auto_$2.txt; [ -e "$D/brightness.txt" ] && mv "$D/brightness.txt" tmp/release/bright_$2.txt
  rm -rf tmp/release/shots_$2; mkdir tmp/release/shots_$2; for f in $(sed -n 's/.* shot [a-z]* //p' ctr/test/$2.txt); do cp "$D/shots/${f}"_*.bmp tmp/release/shots_$2/; done
  G=$(ls "$D"/diag/*-game-*.kdg | tail -1); cp "$G" tmp/release/game_$2.kdg
  echo "$2: status $R; $(grep 'FAILED\|end$' tmp/release/auto_$2.txt)"; }
# The usual ones: a and b side by side. RUNS='run b old 500 ref.sav wide' for others.
[ -n "$RUNS" ] || { ( run a rooms 330 ref.sav wide; run a single 240 blank.sav classic; run a first_room 90 ref.sav wide; run a sound 150 ref.sav wide ) & A1=$!
  ( run b pictures 90 ref.sav classic; run b natural 300 blank.sav wide; run b speed 300 ref.sav wide; MODEL=old run b old 500 ref.sav wide ) & wait $A1 $!; }
eval "$RUNS"; echo "RESULT done"
