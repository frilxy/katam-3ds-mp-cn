#!/bin/bash
# bash tools/release/release.sh LIB_SHA1 : all checks (check.sh), the release, the checks of the release file (after.sh), then build/release/katam.cia and .3dsx.
# One go, no steps by hand, about 27 minutes. Before it: raise ctr/meta/version.txt.
# Stops at the first problem. The number of the version is used up only when all checks of the test build have passed.
# tmp/release/HOLD: stops before the release is built, for a picture that is wrong. RESUME=1: see check.sh.
cd "$(dirname "$0")/../.." || exit 1
export P=$PWD TMPDIR=$PWD/tmp/ctr PYTHONDONTWRITEBYTECODE=1 LIB=$1; mkdir -p tmp/ctr tmp/release; T=tmp/release
stop() { echo "STOPPED: $*"; exit 1; }
say() { echo "--- $(date +%H:%M) $*"; }
same() { echo "$LIB  build/game3ds/libkatam.a" | shasum -c - > /dev/null 2>&1 || stop "the library is not $LIB"; }
same; [ -e $T/HOLD ] && stop "tmp/release/HOLD is there"; python3 ctr/tools/release.py check || stop version
read -r OLD _ OLDSUM <<< "$(tail -1 ctr/meta/releases.txt)"
echo "$OLDSUM  build/release/katam.cia" | shasum -c - > /dev/null 2>&1 || stop "build/release/katam.cia is not version $OLD"
[ -e "build/release/katam-$OLD.cia" ] && stop "build/release/katam-$OLD.cia is there already"
bash tools/release/check.sh "$LIB" || stop "one of the checks, see above"

same; [ -e $T/HOLD ] && stop "tmp/release/HOLD is there"
say "release build"
make -C ctr game LIB_SHA1="$LIB" > $T/rel.txt 2>&1 || stop "release build, see tmp/release/rel.txt"
grep "warning:" $T/rel.txt && stop "warnings in the release build"
ID=$(sed -n 's/.*BUILD_ID_FULL.*"\([0-9a-f]\{32\}\)".*/\1/p' build/ctr/build_id.h); python3 tools/diag.py keep-symbols build/ctr/katam-full.elf "$ID" || stop symbols
[ "${ID:0:8}" = "$(tail -1 ctr/meta/releases.txt | cut -d' ' -f2)" ] || stop "the symbols are not those of the release"
bash tools/release/after.sh "$OLD" "$OLDSUM"
