#!/usr/bin/env bash
# From fresh third_party/katam (built) and third_party/katam-port trees to a ready core:
# patches katam-port, generates build/web/port-src and build/web/generated, builds the node test program.
set -e
. "$(cd "$(dirname "$0")" && pwd)/env.sh"
[ -n "${KATAM_SETUP_LOCKED:-}" ] || KATAM_SETUP_LOCKED=1 exec "$R/port/locked.sh" "$R/port/setup.sh" "$@" # others read the generated trees
P=$R/third_party/katam-port PATCH=$R/port/patches/katam-port.patch
[ -f "$KATAM_DECOMP/katam.elf" ] || { echo "build third_party/katam first"; exit 1; }
mkdir -p "$EMSDK/upstream/bin"
EM=$(cd "$(dirname "$(command -v emcc)")" && cd "$(dirname "$(readlink emcc || echo emcc)")/../libexec" && pwd)
[ -e "$EMSDK/upstream/emscripten" ] || ln -s "$EM" "$EMSDK/upstream/emscripten"
[ -e "$EMSDK/upstream/bin/llvm-nm" ] || ln -s "$EM/llvm/bin/llvm-nm" "$EMSDK/upstream/bin/llvm-nm"
if patch -d "$P" -p1 -R -s -f -C < "$PATCH" >/dev/null 2>&1; then echo "patch: already applied"
else
    grep '^--- a/' "$PATCH" | sed 's#^--- a/##' | while read -r f; do "$R/port/core/tools/mkpatch.sh" keep "$f"; done
    patch -d "$P" -p1 -s -V none < "$PATCH"; echo "patch: applied"
fi
pmake sync  > "$R/build/web-sync.log" 2>&1  || { tail "$R/build/web-sync.log"; exit 1; }
pmake stubs > "$R/build/web-stubs.log" 2>&1 || { tail "$R/build/web-stubs.log"; exit 1; }
tail -1 "$R/build/web-stubs.log"
pmake "$BUILD/katam-node.js" 2>&1 | grep -E "error|warning" || true
[ -f "$BUILD/katam-node.wasm" ] && echo "ready: $BUILD/katam-node.js"
