#!/bin/bash
# bash tools/release/check.sh [LIB_SHA1] : every check of the game library and of a test build made with it, in one go, about 20 minutes. Changes no version.
# LIB_SHA1: only this build/game3ds/libkatam.a. Without it, the one that is there.
# Stops at the first problem. Results in tmp/release. Needs the ROM, Azahar (a Mac) and fresh builds of the game, see below.
# RESUME=1 goes on after a stop: runs that this very test build has passed are not repeated.
cd "$(dirname "$0")/../.." || exit 1
export P=$PWD TMPDIR=$PWD/tmp/ctr PYTHONDONTWRITEBYTECODE=1 LIB=${1:-$(shasum < build/game3ds/libkatam.a | cut -d' ' -f1)}; mkdir -p tmp/ctr tmp/release; T=tmp/release; ROOMS=20
stop() { echo "STOPPED: $*"; exit 1; }
say() { echo "--- $(date +%H:%M) $*"; }
echo "$LIB  build/game3ds/libkatam.a" | shasum -c - > /dev/null 2>&1 || stop "the library is not $LIB"
for f in tools/release/*.sh; do bash -n "$f" || stop "$f"; done
bash tools/release/prepare.sh > $T/prepare.txt 2>&1 || stop "the saves and ROMs for the tests, see tmp/release/prepare.txt"

# The three builds of the game: port/core/tools/build.sh; make -C port/ctr RELEASE=1; make -C port/ctr soundhost
for w in build/game3ds/libkatam.a build/core/katam-core.wasm build/game3ds/host/katam-core.wasm; do
  N=$(find port/core port/ppu -name test -prune -o -name tests -prune -o -name '*.[ch]' -newer $w -print); [ -z "$N" ] || stop "$w is older than" $N; done
say "tests on the computer"
# Side by side: what does not write to the same folders. Each leaves a file in tmp/release/part_*: empty = passed.
rm -f $T/part_*; mkdir -p tmp/ctr tmp/net
part() { local n=$1; shift; echo "did not finish" > $T/part_$n; { "$@" && : > $T/part_$n || echo "failed, see tmp/release/$n.txt" > $T/part_$n; } & }
builds() { make -C ctr AUTO=1 hosttest > $T/host.txt 2>&1 && make -C ctr AUTO=1 NET_SRC=source/net_fake.c cia > $T/make_menu.txt 2>&1 && make -C ctr AUTO=1 GAME=1 NET=1 cia > $T/make.txt 2>&1; }
ranges() { (cd ctr; make -f test/ranges.mk check > ../$T/ranges.txt 2>&1); }
expect() { WIDE=$1 node ctr/test/expect.js $2 $3 ctr/test/route2.txt > $4; }
star() { node ctr/test/menu_star.js > $T/star.txt 2>&1; }
front() { node port/ppu/test/wide_front.js rooms 103,110,114,730,208 > $T/front.txt 2>&1; }
logs() { python3 tools/tests/run.py > $T/logs.txt 2>&1; }
relay() { TMPDIR=$P/tmp/net python3 -m unittest discover -s server/tests > $T/relay.txt 2>&1 && TMPDIR=$P/tmp/net python3 server/tests/stress.py >> $T/relay.txt 2>&1; }
netcode() { TMPDIR=$P/tmp/net make -C net test > $T/netcode.txt 2>&1; }
peers() { make -C ctr AUTO=1 nettest > $T/peers.txt 2>&1; }
stress() { make -C port/ctr/test/stress LIB="$P/build/game3ds/libkatam.a" > $T/stress.txt 2>&1; }
part builds builds; part ranges ranges; part ref expect "" $T/saves/ref.sav ctr/test/route.txt $T/ref.txt; part nat expect 1 $T/saves/nat.sav port/ctr/test/natural.txt $T/nat.txt; part star star; part front front; part stress stress; part logs logs; part relay relay; part netcode netcode; part peers peers
wait; for f in $T/part_*; do [ -s $f ] && stop "$f: $(cat $f) (builds: host.txt, make_menu.txt, make.txt)"; done
grep "warning:" $T/host.txt $T/make.txt $T/make_menu.txt && stop warnings
python3 ctr/tools/check_weak.py build/ctr/auto/katam-full.elf build/game3ds/libkatam.a || stop "the library lacks functions the app wants"
# Status 1 is a verdict (too slow, or wrong in that old version), but also that of an error in the tool
for f in logs/console-*/speedtest-*.txt; do [ -e "$f" ] || continue; python3 ctr/tools/read_speedtest.py "$f" > $T/old_report.txt 2>&1; r=$?
  grep -q "Traceback\|not a file of the speed test" $T/old_report.txt && r=9
  case $r in 0) ;; 1) grep -q "WRONG OR TOO SLOW" $T/old_report.txt ;; 2) grep -q "The test did not finish" $T/old_report.txt ;; *) false ;; esac || stop "an old report of a console no longer reads: $f"; done

BUILD=$(cat build/ctr/auto/katam-full.elf build/ctr/auto/katam.elf | shasum | cut -d' ' -f1); mkdir -p $T/done
stage() { # NAME COMMAND... : runs it, unless this very build has passed it
  local n=$1; shift
  [ "$RESUME" = 1 ] && [ "$(cat $T/done/$n 2>/dev/null)" = "$BUILD" ] && { say "$n: passed before"; return; }
  rm -f $T/done/$n; say "$n"; "$@" || stop "$n"; echo "$BUILD" > $T/done/$n; }

runs() {
  # RUNS_OF: these results are there, made with this build
  [ "$RUNS_OF" = "$BUILD" ] || { bash tools/release/runs.sh 2>/dev/null > $T/check.out; cp "build/azahar/b/home/Library/Application Support/Azahar/sdmc/3ds/katam/speedtest.txt" $T/speedtest.txt; }
  cat $T/check.out
  for n in rooms old single first_room sound pictures natural speed; do grep -q "^$n: status 0;.* end$" $T/check.out || { echo "run $n"; return 1; }; grep FAILED $T/auto_$n.txt && return 1; done
  grep "enemies at the edge: [1-9][0-9]* of" $T/auto_rooms.txt || { echo "whole-screen attack"; return 1; }
  [ $(grep -c "in room" $T/auto_rooms.txt) = $ROOMS ] || { echo "room tour"; return 1; }
  python3 ctr/test/check_hashes.py $T/ref.txt $T/auto_single.txt && python3 ctr/test/check_hashes.py $T/nat.txt $T/auto_natural.txt || { echo "hashes"; return 1; }
  grep "played:" $T/auto_sound.txt
  bash tools/release/speedcheck.sh $T/speedtest.txt || return 1
  python3 ctr/test/sheet.py $T/new_rooms.png 2 $T/shots_rooms/{219,690,710}_{in,on}_top.bmp && python3 ctr/test/sheet.py $T/room_tour.png 5 $T/shots_rooms/*_top.bmp; }
menus() {
  ( bash tools/release/menus.sh menus a > $T/m1.out 2>&1 ) & local A=$!; bash tools/release/menus.sh menus_rom b > $T/m2.out 2>&1; wait $A
  for n in 1 2; do grep -q "^status 0" $T/m$n.out && grep -q "end$" $T/m$n.out && ! grep FAILED $T/m$n.out || { echo "see tmp/release/m$n.out"; return 1; }; done; }
joins() { bash tools/release/joins.sh > $T/joins.out 2>&1; [ $(grep -c ": status 0  *[0-9]* end$" $T/joins.out) = 15 ] || { echo "see tmp/release/joins.out"; return 1; }; }
tags() {
  SCRIPT=ctr/test/tags bash tools/release/online.sh tags 100 15 2.0 > $T/on_tags.out 2>&1
  for i in a b; do grep -q "^$i: status 0 .*end$" $T/on_tags.out || { echo "see tmp/release/on_tags.out"; return 1; }; done
  grep FAILED $T/on_tags_a.txt $T/on_tags_b.txt && return 1; grep -i desync $T/on_tags.server && return 1
  python3 tools/diag.py compare $T/on_tags_a.kdg $T/on_tags_b.kdg > $T/on_tags.cmp; grep 'state checks' $T/on_tags.cmp | grep 'all equal'; }
# Two pairs of emulators side by side. Port 27995 belongs to the second pair, 27996 to the first.
( stage runs runs; stage menus menus ) & A=$!
( export AZAHAR_PAIR=2; stage saves bash tools/release/savesall.sh; stage tags tags; stage colours bash tools/release/colours.sh; stage joins joins ) & B=$!
wait $A; A=$?; wait $B || A=1; [ $A = 0 ] || stop "one of the runs, see above"

echo "ALL CHECKED: library $LIB"
