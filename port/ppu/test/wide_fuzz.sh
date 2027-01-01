#!/bin/sh
# Random rooms, drawn by the painters here and by those of version 9: every pixel must be the same, whatever was
# kept from the pictures before. About a minute.
#   sh port/ppu/test/wide_fuzz.sh [pictures]      SEED=n: other random numbers
set -e
cd "$(dirname "$0")/.."
D=../../build/ppu/fuzz_wide.$$ OLD=32124aa0 # a folder for each run, so that two at once do not disturb each other
O="-std=gnu11 -DPPU_FORMAT=1 -I. -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all"
mkdir -p $D
trap 'rm -r "$D"' EXIT
for f in ppu_wide.c ppu_wide_bg.h ppu_fast.c; do git show $OLD:port/ppu/$f > $D/$f; done
clang $O -Dppu_wide_begin=ref_begin -Dppu_wide_work_begin=ref_work -Dppu_wide_lines=ref_lines \
    -Dppu_wide_frame_size=ref_frame_size -Dppu_wide_work_size=ref_work_size -Dwide_line=ref_line \
    -Dwide_lines=ref_line_all -Dwide_work_begin=ref_work_begin -c $D/ppu_wide.c -o $D/old.o
clang $O test/wide_fuzz.c ppu_wide.c $D/old.o -o $D/rooms
clang $O -UPPU_FORMAT -DPPU_FORMAT=2 -c ppu_wide.c -o $D/texture.o # the colours of the console's library
clang $O -DTEXTURE_COLOURS test/wide_fuzz.c $D/texture.o $D/old.o -o $D/texture
S=${SEED:-1}
$D/rooms "${1:-50000}" "$S" & $D/texture "${1:-50000}" $((S + 1)) && wait $!
