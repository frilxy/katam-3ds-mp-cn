#!/bin/sh
# Bots against the real Python server on loopback. Starts and stops its own
# server for each game. Each run has its own folder, removed at the end, and the
# server takes a free port, so several runs do not disturb each other.
#   server_test.sh <root> <bot> [frames]
set -u
ROOT=${1:?} BOT=${2:?} FRAMES=${3:-1800}
mkdir -p "$ROOT/tmp/net"
OUT=$(mktemp -d "$ROOT/tmp/net/server_test.XXXXXX") || exit 1
SRV= PORT=
trap '[ -n "$SRV" ] && kill $SRV 2>/dev/null; rm -rf "${OUT:?}"' EXIT
trap 'exit 1' HUP INT TERM
failed=0

serve() {
    PYTHONDONTWRITEBYTECODE=1 python3 -u "$ROOT/server/katam_server.py" --port 0 --bind 127.0.0.1 > "$OUT/server" 2>&1 & SRV=$!
    PORT= tries=0
    while [ -z "$PORT" ]; do
        tries=$((tries + 1))
        [ $tries -gt 100 ] && { echo "the server does not start:"; cat "$OUT/server"; exit 1; }
        sleep 0.1
        PORT=$(sed -n 's/^Listening on UDP port \([0-9][0-9]*\).*/\1/p' "$OUT/server")
    done
}
stop() { kill $SRV 2>/dev/null; wait $SRV 2>/dev/null; SRV=; }

# game <title> <players> <common args> <last bot's extra args> <expected exits>
game() {
    serve
    pids=; files=; i=1
    while [ $i -le "$2" ]; do
        extra=; [ $i = "$2" ] && extra=$4
        "$BOT" 127.0.0.1 "$PORT" "Bot$i" --players "$2" --frames "$FRAMES" $(echo "$3" | sed "s/NEAR_FAR/$([ $i -le $(($2 / 2)) ] && echo near || echo far)/; s/BOT_NO/$i/") $extra > "$OUT/$i" 2>&1 &
        pids="$pids $!"; files="$files $OUT/$i"; i=$((i + 1)); sleep 0.1
    done
    codes=; for p in $pids; do wait $p; codes="$codes $?"; done
    stop
    hashes=$(cat $files | sed -n 's/^RESULT ok.*hash=//p' | sort -u | wc -l | tr -d ' ')
    want=1; case "$5" in *4*) want=0;; esac
    if [ "$codes" = " $5" ] && [ "$hashes" = $want ] && ! grep -qi traceback "$OUT/server" &&
       { [ $want = 0 ] || ! grep -q DESYNC "$OUT/server"; }; then
        echo "  ok      $1: $(sed -n 's/^RESULT ok.*hash=//p' "$OUT/1")"
    else
        echo "  FAILED  $1: exits$codes, wanted $5, $hashes different hashes"; failed=1
        tail -n 6 $files "$OUT/server"
    fi
    cat $files | grep '^rollbacks' | sed 's/^/            /'
    cat $files | grep -E 'is CPU|DESYNC' | sort -u | sed 's/^/            /'
}

NET="--delay 100 --jitter 10 --loss 2"
game "2 bots, clean loopback"            2 ""     ""                "0 0"
game "2 bots, 100 ms, 2% loss"           2 "$NET" ""                "0 0"
game "3 bots, 100 ms, 2% loss"           3 "$NET" ""                "0 0 0"
game "4 bots, 100 ms, 2% loss"           4 "$NET" ""                "0 0 0 0"
game "4 bots, 150 ms, 10% loss, 128 KB save" 4 "--delay 150 --jitter 10 --loss 10 --save 131072" "" "0 0 0 0"
game "2 bots, 200 ms, limit 16"          2 "--delay 200 --jitter 10 --loss 2 --rollback 16" "" "0 0"
game "2 bots, home links with bursts"    2 "--link home-NEAR_FAR"    "" "0 0"
game "4 bots, home links with bursts"    4 "--link home-NEAR_FAR"    "" "0 0 0 0"
game "2 bots, console links with bursts" 2 "--link console-NEAR_FAR" "" "0 0"
game "4 bots, console links with bursts" 4 "--link console-NEAR_FAR" "" "0 0 0 0"
game "4 bots, save intervals 1 to 4"     4 "$NET --every BOT_NO" "" "0 0 0 0"
game "4 bots, the same, 200 ms: stalls"  4 "--delay 200 --jitter 20 --loss 5 --every BOT_NO" "" "0 0 0 0"
game "4 bots, the same, one vanishes"    4 "$NET --every BOT_NO" "--die-at 500" "0 0 0 0"
game "3 bots, the same, one corrupted: DESYNC" 3 "$NET --every BOT_NO" "--corrupt-at 700" "4 4 4"
game "3 bots, one says BYE"              3 "$NET" "--quit-at 500"   "0 0 0"
game "4 bots, one vanishes"              4 "$NET" "--die-at 500"    "0 0 0 0"
game "2 bots, one leaves, other goes on" 2 "$NET" "--quit-at 300"   "0 0"
game "3 bots, one corrupted: DESYNC"     3 "$NET" "--corrupt-at 700" "4 4 4"

# Refusals, and the server closing during a game.
serve
"$BOT" 127.0.0.1 "$PORT" Ann --players 2 --frames 100000 > "$OUT/a" 2>&1 & A=$!
sleep 0.4
"$BOT" 127.0.0.1 "$PORT" Rom --rom 2 > "$OUT/r"; R1=$?
"$BOT" 127.0.0.1 "$PORT" Build --build 2 > "$OUT/b"; R2=$?
"$BOT" 127.0.0.1 "$PORT" Bob --players 2 --frames 100000 > "$OUT/c" 2>&1 & C=$!
sleep 2
"$BOT" 127.0.0.1 "$PORT" Late > "$OUT/l"; R3=$?
stop
wait $A; R4=$?; wait $C; R5=$?
cat "$OUT/r" "$OUT/b" "$OUT/l" "$OUT/a" "$OUT/c" | grep '^stopped' | sed 's/^/            /'
if [ "$R1 $R2 $R3 $R4 $R5" = "2 2 2 4 4" ] && grep -q 'server was closed' "$OUT/a" && grep -q 'server was closed' "$OUT/c"; then
    echo "  ok      refusals and server shutdown"
else
    echo "  FAILED  refusals or shutdown: $R1 $R2 $R3 $R4 $R5"; tail -n 5 "$OUT/a" "$OUT/server"; failed=1
fi
[ $failed = 0 ] && echo "server test: ok" || { echo "server test: FAILED"; exit 1; }
