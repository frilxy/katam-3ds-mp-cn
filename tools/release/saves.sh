# saves.sh NAME SCRIPT CARD_A CARD_B [SECONDS] : two consoles. CARD: a folder like 3ds/katam, with saves/ and old saves; "-" = no saves.
# The script's "0 clean" removes old saves, inside the lock. Results in tmp/release/sv_NAME_{a,b}. DELAY="ms jitter loss", CIA=
cd "$(dirname "$0")/../.." || exit 1; N=$1; SC=$2; D=3ds/katam; K="rom/katam.gba:3ds/katam/katam.gba"
L=tmp/release/sv_$N.server; python3 -u ctr/test/play_server.py 27995 7 $DELAY > $L 2>&1 & J=$!
for i in a b; do
  [ $i = a ] && F=$3 || F=$4
  ( [ $i = b ] && for n in $(seq 3000); do grep -q Ann $L && break; sleep 1; done # so that a is player 1
    printf "nametag=$([ $i = a ] && echo Ann || echo Ben)\nserver=127.0.0.1:27995\nlog_view=0\npicture=wide\n" > tmp/release/sv_$i.cfg
    O=tmp/release/sv_${N}_$i; rm -rf $O; mkdir $O; source tools/release/card.sh "$F"
    tools/azahar.sh -w 3000 -t ${5:-420} -s ${SPEED:-100} -n $i "${WIPE[@]}" -d "$D/shots/*.bmp" -d "$D/diag/*.kdg" -d $D/autotest.txt -p "$K" -p tmp/release/sv_$i.cfg:$D/config.txt -p tmp/release/s0.txt:$D/slow.txt "${PUT[@]}" -p ctr/test/online_a.txt:$D/online_a.txt -p ctr/test/online_b.txt:$D/online_b.txt -i ctr/test/${SC}_$i.txt -r $D/autotest.txt -u end -g $D/autotest.txt "${GET[@]}" -g "$D/shots/*.bmp" -g "$D/diag/*.kdg" -o $O ${CIA:-build/ctr/auto/katam-full.cia} > $O/run.txt 2>&1; R=$?
    echo "$i: status $R $(grep FAILED $O/autotest.txt) $(tail -1 $O/autotest.txt)" ) & eval J$i=$!
done
wait $Ja $Jb; kill -TERM $J 2>/dev/null; wait $J 2>/dev/null; echo "SAVES $N done"
