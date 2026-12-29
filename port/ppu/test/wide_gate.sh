#!/usr/bin/env bash
# All tests of the wide view, JOBS at a time. Builds first, so run it through port/locked.sh only where nothing
# else needs the lock for long; it takes the lock itself for the steps that build.
#   wide_gate.sh          everything
#   wide_gate.sh quick    without the life test, the memory scan and the tests of the renderer
# Prints the last line of each test. The full output is in tmp/ppu/gate.
set -u
here=$(cd "$(dirname "$0")" && pwd); root=$(cd "$here/../../.." && pwd)
. "$root/port/env.sh"
unset R T B WIDE_BUILD ORIGINAL FORGET SCAN SPOIL MORE LATE
JOBS=${JOBS:-3} out=$root/tmp/ppu/gate full=1 locked=$root/port/locked.sh
[ "${1:-}" = quick ] && full=
mkdir -p "$out"
cd "$here" || exit 2
bad=0
list=()
add() { list+=("$1"); printf '%s\n' "$2" > "$out/$1.cmd"; rm -f "$out/$1.txt" "$out/$1.code"; }
run() { # everything added so far
    printf '%s\n' "${list[@]}" | OUT=$out xargs -P "$JOBS" -n 1 bash -c 'bash "$OUT/$0.cmd" > "$OUT/$0.txt" 2>&1; echo $? > "$OUT/$0.code"'
    local n code
    for n in "${list[@]}"; do
        code=$(cat "$out/$n.code")
        # Named must_...: a planted fault, which the test has to report.
        case $n in must_*) grep -q '^FAIL' "$out/$n.txt" && code=0 || code=1 ;; esac
        [ "$code" = 0 ] || bad=$((bad + 1))
        printf '%-4s %-14s %s\n' "$([ "$code" = 0 ] && echo ok || echo FAIL)" "$n" "$(tail -1 "$out/$n.txt" | cut -c1-190)"
        rm -f "$out/$n.cmd" "$out/$n.code"
    done
    list=()
}
"$locked" make -s -C "$here/.." wide-node ${full:+wide-scan} || exit 1
"$locked" make -s -C "$here/.." -f test/screens.mk || exit 1
walls=$(node -p "Object.keys(require('./around_walls.js').walls).join()")
recordings="random abilities doors stars"
for p in $recordings bosses last; do [ -f "$out/$p.bin" ] || add "record_$p" "node '$root/port/ctr/test/tour.js' '$out/$p.bin' 20000 2 $p"; done
[ ${#list[@]} = 0 ] || run

for s in "1 3000 1" "2 3000 4" "3 6000 1"; do add "back_${s%% *}" "node wide_back.js $s"; done
add back_abilities "node wide_back.js 0 9000 0 '$out/abilities.bin'"
add must_forget "FORGET=1 node wide_back.js 1 3000 1"
add must_back "SPOIL=0x030035C0 node wide_back.js 1 100 1"
for m in state list rollback latency jump still bottom empty switch; do add "$m" "node wide_state.js $m"; done
add below "node wide_below.js"
# Enemies inside the ground around a small room.
add cover "node wide_cover.js"
add must_cover "SEEN=1 node wide_cover.js"
for i in 0 1 2; do add "cover_$i" "node wide_cover.js rooms $i 3"; done
add front "node wide_front.js rooms"
add front_walls "node wide_front.js rooms $walls"
for i in 0 1 2; do add "abilities_$i" "node wide_front.js abilities $i 3"; done
for p in bosses last stars doors; do add "front_$p" "node wide_front.js tour '$out/$p.bin'"; done
for i in 0 1 2; do add "rooms_$i" "node wide_rooms.js '' $i 3"; done
add wind "node wide_wind.js"
add must_wind "ORIGINAL=1 node wide_wind.js"
add motion "node wide_motion.js 60"
add glide "node wide_glide.js"
add hover "node wide_hover.js"
# What the game does outside the original view, also on the screens without a room.
rules=$root/port/core/tests screens="WIDE_BUILD=build/ppu/screens node"
# What a frame without a picture leaves out: nobody reads it, and nothing else differs.
add unread "node -r ./wide_unread.js wide_state.js state 2 2500"
add unread_goal "$screens -r ./wide_unread.js '$rules/wide_goal.js' 2"
add unread_late "LATE=1 $screens -r ./wide_unread.js '$rules/wide_follow.js' defeat 300 918"
add must_unread "MORE=0x02020F06 node -r ./wide_unread.js wide_state.js state 1 100"
# What falls down in the goal game.
add presents "$screens '$rules/wide_presents.js' 24"
add presents_play "PLAY=1 $screens '$rules/wide_presents.js' 24 100"
add must_presents "ORIGINAL=1 $screens '$rules/wide_presents.js' 3"
# The doors beside a fight, which the original does not show.
add mirrors "$screens '$rules/wide_doors.js'"
add mirrors_roll "ROLL=1 $screens '$rules/wide_doors.js'"
add must_mirrors "SEEN=1 $screens '$rules/wide_doors.js' 403"
add must_state "SPOIL=0x030031BF node wide_state.js state 1 100"
add held "node '$rules/wide_held.js'"
for t in scenes edges goal lives; do add "$t" "$screens '$rules/wide_$t.js'"; done
add follow_quiet "$screens '$rules/wide_follow.js' quiet"
add follow_defeat "$screens '$rules/wide_follow.js' defeat"
add follow_cannon "$screens '$rules/wide_follow.js' use 8a 900"
for p in $recordings bosses last; do add "follow_$p" "$screens '$rules/wide_follow.js' '$out/$p.bin'"; done
run
if [ -n "$full" ]; then
    add fuzz "cd ..; sh test/wide_fuzz.sh"
    for p in random doors; do add "scan_$p" "SCAN=1 node wide_tour.js '$out/$p.bin' 6000"; done
    run
    for i in 0 1 2; do add "learn_$i" "node wide_alive.js learn '$out/l$i.json' $i 3"; add "walk_$i" "node wide_alive.js rooms '$out/r$i.json' $i 3"; done
    for p in $recordings; do add "tour_$p" "node wide_alive.js tour '$out/p_$p.json' '$out/$p.bin'"; done
    run
    first="'$out'/l?.json '$out'/r?.json '$out'/p_*.json"
    rm -f "${out:?}"/w??.json
    # Each round looks at the places that the one before could not judge.
    bash -c "FAULTS='$out/faults.json' node wide_alive.js report 1 $first" > "$out/alive_0.txt"
    for n in 1 2 3; do
        for i in 0 1 2; do add "witness_$n$i" "node wide_alive.js witness '$out/w$n$i.json' '$out/faults.json' $i 3"; done
        run
        bash -c "FAULTS='$out/faults.json' node wide_alive.js report 60 '$out'/w??.json $first" > "$out/alive_$n.txt" && break
    done
    add alive "FAULTS='$out/faults.json' node wide_alive.js report 60 '$out'/w??.json $first"
    add around "'$locked' make -s -C .. -f Makefile -f test/around.mk around-check"
    add renderer "'$locked' make -s -C .. test"
    JOBS=1 run
fi
echo "$([ $bad = 0 ] && echo ok || echo FAIL) gate: $bad wrong"
[ $bad = 0 ]
