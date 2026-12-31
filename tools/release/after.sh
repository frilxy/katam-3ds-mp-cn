#!/bin/bash
# after.sh OLD OLDSUM : checks the release files that are in build/ctr, .cia and .3dsx (every release has both), then puts them in place and keeps version OLD. The last part of release.sh;
# by itself after a stop in this part, because the release itself must not be built twice.
cd "$(dirname "$0")/../.." || exit 1; export P=$PWD PYTHONDONTWRITEBYTECODE=1 TMPDIR=$PWD/tmp/ctr; mkdir -p tmp/ctr; T=tmp/release; C=build/ctr/katam-full.cia; X=build/ctr/katam-full.3dsx
stop() { echo "STOPPED: $*"; exit 1; }
[ "$(tail -1 ctr/meta/releases.txt | cut -d' ' -f3)" = "$(shasum < $C | cut -d' ' -f1)" ] || stop "$C is not the last release"
[ -s $X ] && [ ! $X -ot build/ctr/katam-full.elf ] || stop "$X is missing or older than the program"
# The .3dsx is the same program in another wrapping: it must start on both models, be this build and accept the ROM. Its logs go to tmp/release/x_new and x_old.
start_x() { local o=$T/x_$1; rm -rf "$o"
  AZAHAR_PAIR=2 tools/azahar.sh -w 850 -n $2 -m $1 -t 25 -d '3ds/katam/diag/*.kdg' -p rom/katam.gba:3ds/katam/katam.gba -g '3ds/katam/diag/*.kdg' -o $o $X > $T/run_3dsx_$1.txt 2>&1 || return 1
  python3 tools/diag.py report "$(ls $o/*-app-*.kdg | tail -1)" > $o/report.txt 2>&1
  grep -q "build $(tail -1 ctr/meta/releases.txt | cut -d' ' -f2)" $o/report.txt && grep -q "NOTE 0 0: ROM check" $o/report.txt && grep -q "menu can be used" $o/report.txt; }
start_x new a & XN=$!; start_x old b & XO=$!
tools/azahar.sh -w 850 -n b -t 25 $C > $T/run_release.txt 2>&1; R=$?
wait $XN || stop "the .3dsx on a New 3DS, see tmp/release/run_3dsx_new.txt and x_new"; wait $XO || stop "the .3dsx on an Old 3DS, see tmp/release/run_3dsx_old.txt and x_old"
[ $R = 0 ] || stop "start of the release file"
python3 tools/release/syscalls.py build/ctr/katam-full.elf ctr/meta/app.rsf <<< 'run writer on_exception' | cut -c1-90 | tee $T/calls.txt
grep -q 'not in app.rsf: none' $T/calls.txt || stop 'a system call is missing in app.rsf'
D=$(ls build/azahar/b/home/Library/Application\ Support/Azahar/sdmc/3ds/katam/diag/*-app-*.kdg | tail -1)
python3 tools/diag.py report "$D" | grep "build \|ROM check:\|menu can"
python3 tools/diag.py report "$D" | grep -q "build $(tail -1 ctr/meta/releases.txt | cut -d' ' -f2)" || stop "the log is not from the release"
python3 tools/diag.py report "$D" | grep -q "NOTE 0 0: ROM check" || stop "the release did not accept the ROM"
python3 ctr/tools/check_program.py $C build/ctr/katam-full.elf || stop "the program in the release file"
bash tools/release/relall.sh $C || stop "the release file with buttons, see tmp/release/rel"
echo "$2  build/release/katam.cia" | shasum -c - > /dev/null 2>&1 || stop "build/release/katam.cia is not version $1; the new file is $C"
[ -e "build/release/katam-$1.cia" ] && stop "build/release/katam-$1.cia is there already"
mv build/release/katam.cia "build/release/katam-$1.cia" && cp $C build/release/katam.cia && cmp $C build/release/katam.cia || stop "putting it in place"
[ ! -e build/release/katam.3dsx ] || mv build/release/katam.3dsx "build/release/katam-$1.3dsx"
cp $X build/release/katam.3dsx && cmp $X build/release/katam.3dsx || stop "putting the .3dsx in place"; shasum build/release/katam.3dsx
ls -la build/release/katam.cia "build/release/katam-$1.cia"; shasum build/release/katam.cia "build/release/katam-$1.cia"; shasum -a 256 build/release/katam.cia; tail -1 ctr/meta/releases.txt; echo "RELEASE DONE"
