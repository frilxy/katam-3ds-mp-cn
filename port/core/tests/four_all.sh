#!/usr/bin/env bash
# Four equal views: the recorded tours and random sessions with 2, 3 and 4 players.
#   KATAM_CORE=<folder of the build> four_all.sh [long]
. "$(cd "$(dirname "$0")/../../.." && pwd)/port/env.sh"
cd "$R/port/core/tests" || exit 1
out="$TMPDIR/four.txt"
if [ "${1:-}" = long ]; then
    for s in $(seq 13 60); do
        echo "$s 40000 15 cpu"; echo "$s 40000 15 cpu pause"; echo "$s 30000 7 cpu pause"; echo "$s 30000 3"
    done
else
    for t in "$R"/tmp/game3ds/tour*.bin; do [ -f "$t" ] && [ "$(head -c4 "$t")" = TOU2 ] && echo "$t"; done
    for s in $(seq 1 12); do
        for m in 3 7 15 5 14; do echo "$s 20000 $m cpu"; done
        echo "$s 20000 15 cpu pause"; echo "$s 20000 3 pause"; echo "$s 20000 13 pause"
    done
fi | xargs -P"${JOBS:-2}" -L1 node four.js > "$out" 2>&1
bad=$(grep -vc '^ok' "$out")
echo "ok $(grep -c '^ok' "$out") of $(wc -l < "$out")"
grep -v '^ok' "$out" | cut -c1-330
[ "$bad" = 0 ] && [ -s "$out" ]
