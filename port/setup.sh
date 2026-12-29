#!/usr/bin/env bash
# From a built decomp/ to a ready core: generates build/web/port-src and build/web/generated
# with katam-port/, builds the node test program.
set -e
. "$(cd "$(dirname "$0")" && pwd)/env.sh"
[ -n "${KATAM_SETUP_LOCKED:-}" ] || KATAM_SETUP_LOCKED=1 exec "$R/port/locked.sh" "$R/port/setup.sh" "$@" # others read the generated trees
[ -f "$KATAM_DECOMP/katam.elf" ] || { echo "build decomp/ first"; exit 1; }
mkdir -p "$EMSDK/upstream/bin"
EM=$(cd "$(dirname "$(command -v emcc)")" && cd "$(dirname "$(readlink emcc || echo emcc)")/../libexec" && pwd)
[ -e "$EMSDK/upstream/emscripten" ] || ln -s "$EM" "$EMSDK/upstream/emscripten"
[ -e "$EMSDK/upstream/bin/llvm-nm" ] || ln -s "$EM/llvm/bin/llvm-nm" "$EMSDK/upstream/bin/llvm-nm"
pmake sync  > "$R/build/web-sync.log" 2>&1  || { tail "$R/build/web-sync.log"; exit 1; }
pmake stubs > "$R/build/web-stubs.log" 2>&1 || { tail "$R/build/web-stubs.log"; exit 1; }
tail -1 "$R/build/web-stubs.log"
pmake "$BUILD/katam-node.js" 2>&1 | grep -E "error|warning" || true
[ -f "$BUILD/katam-node.wasm" ] && echo "ready: $BUILD/katam-node.js"
