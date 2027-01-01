# menus.sh NAME [a|b]: menus.txt without a ROM, or menus_rom.txt with one. Results in tmp/release/NAME.
cd "$(dirname "$0")/../.." || exit 1; source tools/release/card.sh -; I=${2:-a}; N=$1; D=3ds/katam; A="build/azahar/$I/home/Library/Application Support/Azahar/sdmc/3ds/katam"
PUT=(-p tmp/release/wide_only.txt:$D/config.txt -p tmp/release/saves/some.sav:$D/put-online.sav -p tmp/release/saves/zero.sav:$D/put-online-guest.sav -p tmp/release/saves/tutorial.sav:$D/put-single.sav)
[ $N = menus_rom ] && PUT+=(-p "rom/katam.gba:$D/katam.gba")
rm -rf tmp/release/$N
tools/azahar.sh -w 850 -s ${SPEED:-0} -t 230 -n $I "${WIPE[@]}" -d $D/katam.gba -d "$D/shots/*.bmp" -g "$D/shots/[0-9][0-9]*_*.bmp" -g "$D/saves/*" -g $D/autotest.txt -g "$D/diag/*-app-*.kdg" -o tmp/release/$N "${PUT[@]}" -i ctr/test/$N.txt -r $D/autotest.txt -u end ${CIA:-build/ctr/auto/katam.cia} > tmp/release/$N.out 2>&1; echo "status $?"
grep -v "gap at\|late at" tmp/release/$N/autotest.txt; ls tmp/release/$N | grep "save-\|kdg"
