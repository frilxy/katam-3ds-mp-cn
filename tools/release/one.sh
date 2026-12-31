# one.sh NAME SCRIPT SINGLE.sav|CARD|- [SECONDS] [INSTANCE] [ROM|none] : one console, results in tmp/release/sv_NAME. SLOW=ms per megabyte, CIA=
cd "$(dirname "$0")/../.." || exit 1; D=3ds/katam; O=tmp/release/sv_$1; rm -rf $O; mkdir $O
printf "${CFG:-nametag=Ann\npicture=wide\n}" > tmp/release/one_$1.cfg; echo ${SLOW:-0} > tmp/release/slow_$1.txt
grep -q "^0 clean" ctr/test/$2.txt && NOW= || NOW=1 # CARD: see card.sh
[ -f "$3" ] && { rm -rf $O.card; mkdir $O.card; cp "$3" $O.card/single.sav; source tools/release/card.sh $O.card; } || source tools/release/card.sh "$3"
X=("${PUT[@]}"); R="${6:-rom/katam.gba}"
if [ "$R" = none ]; then X+=(-d $D/katam.gba); else X+=(-p "$R:$D/katam.gba"); fi
tools/azahar.sh -w 1500 -t ${4:-120} -n ${5:-a} "${WIPE[@]}" -d "$D/shots/*.bmp" -d $D/brightness.txt -d $D/autotest.txt -p tmp/release/one_$1.cfg:$D/config.txt -p tmp/release/slow_$1.txt:$D/slow.txt "${X[@]}" -p ctr/test/route2.txt:$D/route2.txt -p ctr/test/online_a.txt:$D/online_a.txt -i ctr/test/$2.txt -r $D/autotest.txt -u end \
  "${GET[@]}" -g $D/autotest.txt -g $D/brightness.txt -g "$D/shots/*.bmp" -g "$D/diag/*.kdg" -o $O ${CIA:-build/ctr/auto/katam-full.cia} > $O/run.txt 2>&1; R=$?; rm -rf tmp/release/slow_$1.txt tmp/release/one_$1.cfg $O.card
ls -t $O/*.kdg | tail -n +4 | tr '\n' '\0' | xargs -0 rm -f
echo "$1: status $R $(grep FAILED $O/autotest.txt) $(tail -1 $O/autotest.txt)"
