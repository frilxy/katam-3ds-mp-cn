# online.sh NAME [delay jitter loss] : two consoles, the real game, the real server. Run with bash. Results in tmp/release/on_NAME_{a,b}/
# SCRIPT= (ctr/test/game), EXTRA= more options for azahar.sh, SERVER_DIR=, TIME=
cd "$(dirname "$0")/../.." || exit 1; source tools/release/card.sh -; N=$1; shift; D=3ds/katam; K="rom/katam.gba:$D/katam.gba"
AT=127.0.0.1:27995
if [ -n "$SERVER_DIR" ]; then AT=127.0.0.1; ( cd "$SERVER_DIR" && exec python3 katam_server.py ) > tmp/release/on_$N.server 2>&1 & J=$! # as in server/README.md
else python3 -u ctr/test/play_server.py 27995 7 "$@" > tmp/release/on_$N.server 2>&1 & J=$!; fi
for i in a b; do
  O=tmp/release/on_${N}_$i; rm -rf $O; mkdir $O
  printf "nametag=$([ $i = a ] && echo Ann || echo Ben)\nserver=$AT\nlog_view=0\npicture=wide\n" > tmp/release/on_$i.cfg
  ( [ $i = b ] && until grep -q "(Ann) joined" tmp/release/on_$N.server || ! kill -0 $J 2>/dev/null; do sleep 1; done # so that a is player 1
    tools/azahar.sh -w 3000 -t ${TIME:-420} -n $i "${WIPE[@]}" -d "$D/shots/*.bmp" -d "$D/diag/*.kdg" -d "$D/diag/*.rep" -d $D/autotest.txt -p "$K" -p tmp/release/on_$i.cfg:$D/config.txt -p tmp/release/s0.txt:$D/slow.txt \
      $EXTRA -p ctr/test/online_$i.txt:$D/online_$i.txt -i ${SCRIPT:-ctr/test/game}_$i.txt -r $D/autotest.txt -u end \
      -g $D/autotest.txt "${GET[@]}" -g "$D/shots/*.bmp" -g "$D/diag/*.kdg" -o $O ${CIA:-build/ctr/auto/katam-full.cia} > $O/run.txt 2>&1; R=$?
    cp $O/autotest.txt tmp/release/on_${N}_$i.txt; for k in game app; do cp "$(ls $O/*-$k-*.kdg | tail -1)" tmp/release/on_${N}_$i.$k.kdg; done; mv tmp/release/on_${N}_$i.game.kdg tmp/release/on_${N}_$i.kdg
    echo "$i: status $R $(grep -h FAILED $O/autotest.txt | head -1) $(tail -1 $O/autotest.txt)" ) & eval J$i=$!
done
wait $Ja $Jb; kill -TERM $J; wait $J 2>/dev/null; tail -5 tmp/release/on_$N.server; echo "ONLINE $N done"
