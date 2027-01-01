# savesall.sh : all runs about saves with the test build, then checks them. CHECK=1: only the checks. ONLY="full quit": only these. Results in tmp/release/sv_*
cd "$(dirname "$0")/../.." || exit 1; export P=$PWD PYTHONDONTWRITEBYTECODE=1; S=tmp/release/saves; C=tmp/release/cards; bad=0
no() { echo "FAILED: $*"; bad=1; }
want() { [ -z "$ONLY" ] || [[ " $ONLY " = *" $1 "* ]]; }
if [ "$CHECK" != 1 ]; then
# The cards. old: as version 11 left it. The others: after the first look at the list, so that the console has nothing to add to them.
clang -std=gnu11 -O1 -Wall -Wextra tools/release/savelist.c ctr/source/savelist.c ctr/source/files.c port/core/katam_save.c -o tmp/release/savelist || exit 1
rm -rf $C; mkdir -p $C/old $C/old_looked $C/host $C/guest $C/none
for c in old old_looked; do cp $S/tutorial.sav $C/$c/single.sav; cp $S/some.sav $C/$c/online.sav; done
cp $S/all.sav $C/host/single.sav; cp $S/some.sav $C/host/online.sav
cp $S/file2and3.sav $C/guest/single.sav; cp $S/complete.sav $C/guest/online-guest.sav
for c in old_looked host guest; do echo "card $c:"; tmp/release/savelist $C/$c || no "card $c"; done
want cardfull && bash tools/release/one.sh cardfull cardfull - ${TIME:-150} a # without a save: only a new game writes one on this route
want full && bash tools/release/saves.sh full cardfull $C/old $C/guest ${TIME:-300}
want saves && bash tools/release/saves.sh saves saves - $C/guest ${TIME:-420} # a new one, going on with it, and one that is lost while the lobby is open
want hosts && bash tools/release/saves.sh hosts hosts $C/host $C/guest ${TIME:-420} # first a hosts, then b
want quit && DELAY="160 0 0" bash tools/release/saves.sh quit quit $C/host $C/guest ${TIME:-420}
if want local; then # the host of a local game, with made up guests
  make -C ctr AUTO=1 GAME=1 NET_SRC=source/net_fake.c cia OUT=../tmp/ctr/local TMP=../tmp/ctr/localtmp > tmp/release/make_local.txt 2>&1 || no "build for the local game, see tmp/release/make_local.txt"
  CIA=tmp/ctr/local/katam-full.cia bash tools/release/one.sh local saves_local $C/host ${TIME:-200} a; rm -rf tmp/ctr/local tmp/ctr/localtmp
fi; fi
online() { for f in tmp/release/sv_$1/*-game-*.kdg; do [ -s "$f" ] && [ "$(python3 -c "import sys; sys.path.insert(0, 'tools'); import diag; print(diag.load(sys.argv[1]).number('online'))" "$f")" = 1 ] && echo "$f"; done; }
check() { # RUN CARD GAMES NEED [--old] : this console hosted the last of its GAMES games: its save has to be on the card, and nothing else may have changed
  local T=tmp/release/sv_$1 L F
  L=$(online $1 | tail -1); [ $(online $1 | grep -c .) = $3 ] || { no "$1: not $3 games"; return; }
  F=$(python3 tools/release/cardcheck.py $5 $C/$2 $T "$L") || { no "card of $1"; return; }
  python3 tools/release/savecheck.py ${4:+--need $4} "$L" $T/$F || no "save of $1"; }
guest() { python3 tools/release/cardcheck.py $C/guest tmp/release/sv_$1 || no "the guest's card of $1"; }
R=(); want cardfull && R+=(cardfull); want local && R+=(local); for n in full saves hosts quit; do want $n && R+=(${n}_a ${n}_b); done
for d in "${R[@]}"; do T=tmp/release/sv_$d/autotest.txt; [ -s $T ] && ! grep -q FAILED $T && tail -1 $T | grep -q "end$" || no "run $d"; done
for n in full:1 saves:3 hosts:2 quit:1; do g=${n#*:}; n=${n%:*}; want $n || continue
  python3 tools/release/same_games.py tmp/release/sv_${n}_a tmp/release/sv_${n}_b $g || no "states of $n"; grep -qi desync tmp/release/sv_$n.server && no "desync in $n"; done
if want full; then check full_a old_looked 1 "" --old; guest full_b; fi
if want quit; then check quit_a host 1 60; guest quit_b; fi
if want local; then L=$(online local | tail -1) # the stand-in for the network logs no inputs, so what the last save is cannot be worked out here
  F=$(python3 tools/release/cardcheck.py $C/host tmp/release/sv_local "$L") && echo "local: $F has moved on" || no "card of local"; fi
if want saves; then check saves_a none 3; guest saves_b
  G=($(online saves_a)); python3 tools/release/savecheck.py "${G[0]}" "${G[1]}" || no "the second game does not go on from the first"; fi
if want hosts; then check hosts_b guest 2 # b hosted the second game, a the first one
  G=($(online hosts_a)); [ ${#G[@]} = 2 ] || no "hosts_a: not 2 games"
  F=$(python3 tools/release/cardcheck.py $C/host tmp/release/sv_hosts_a "${G[0]}") && python3 tools/release/savecheck.py "${G[0]}" tmp/release/sv_hosts_a/$F || no "save of hosts_a"; fi
[ $bad = 0 ] && echo "SAVES CHECKED"; exit $bad
