#!/bin/sh
# Random screens and random fillings, drawn by the painters here and by those of version 9: every pixel must be
# the same, whatever changed in the video memory before. About a minute.
#   sh port/ppu/test/screens_fuzz.sh [pictures]      SEED=n: other random numbers
set -e
cd "$(dirname "$0")/.."
D=../../build/ppu/fuzz_screens.$$ OLD=32124aa0 # a folder for each run, so that two at once do not disturb each other
O="-std=gnu11 -DPPU_FORMAT=1 -I. -O1 -g -fwrapv -fno-strict-aliasing -fsanitize=address,undefined -fno-sanitize=shift -fno-sanitize-recover=all"
mkdir -p $D
trap 'rm -r "$D"' EXIT
git show $OLD:port/ppu/ppu_screen.c > $D/old_screen.c
git show $OLD:port/ppu/ppu_wide_screens.c > $D/old_wide_screens.c
for f in ppu_fast.c ppu_wide_bg.h; do git show $OLD:port/ppu/$f > $D/$f; done # what old_screen.c includes
clang $O -Dppu_screen_draw=ref_screen_draw -Dscreen_work_begin=ref_work_begin -Dscreen_unused_line=ref_line -Dscreen_unused_lines=ref_lines -c $D/old_screen.c -o $D/old.o
clang $O -c ppu_screen.c -o $D/new.o
clang $O test/screens_fuzz.c $D/old.o $D/new.o -o $D/screens
clang $O -UPPU_FORMAT -DPPU_FORMAT=2 -c ppu_screen.c -o $D/texture.o # the colours of the console's library
clang $O -DTEXTURE_COLOURS test/screens_fuzz.c $D/old.o $D/texture.o -o $D/texture
python3 test/screens_fuzz_fill.py ppu_wide_screens.c $D/old_wide_screens.c > $D/fill.c
clang $O $D/fill.c -o $D/fill
S=${SEED:-1}
$D/screens "${1:-100000}" "$S" & $D/texture "${1:-100000}" $((S + 1)) && wait $! || exit 1
$D/fill
