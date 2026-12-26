#!/usr/bin/env bash
# Rewrite port/patches/katam-port.patch from the upstream files kept in build/core-orig.
# Before editing an upstream file for the first time: mkpatch.sh keep <path in katam-port>
. "$(cd "$(dirname "$0")/../.." && pwd)/env.sh"
P=$R/third_party/katam-port O=$R/build/core-orig
if [ "$1" = keep ]; then shift
    for f in "$@"; do [ -e "$O/$f" ] || { mkdir -p "$O/$(dirname "$f")"; cp "$P/$f" "$O/$f"; }; done; exit; fi
cd "$O" && find . -type f | sed 's#^\./##' | sort | while read -r f; do
    diff -u --label "a/$f" --label "b/$f" "$f" "$P/$f"; done > "$R/port/patches/katam-port.patch"
for f in tools/draw_order.py tools/gba_reads.py tools/rom_tables.py; do # not in upstream
    diff -u --label /dev/null --label "b/$f" /dev/null "$P/$f"; done >> "$R/port/patches/katam-port.patch"
grep -c '^@@' "$R/port/patches/katam-port.patch"
