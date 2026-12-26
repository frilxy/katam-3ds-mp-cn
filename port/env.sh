# Environment for building the game core. Source it FIRST in every shell: it is what keeps
# compiler, node, python and shell here-document temporaries inside the project folder.
if [ -n "${BASH_SOURCE:-}" ]; then _e=${BASH_SOURCE[0]}; else eval "_e=\${(%):-%x}"; fi
R=$(cd "$(dirname "$_e")/.." && pwd); unset _e
export R
export TMPDIR=$R/tmp/core TMP=$R/tmp/core TEMP=$R/tmp/core
export TMPPREFIX=$R/tmp/core/zsh            # zsh here-documents ignore TMPDIR
export EM_CACHE=$R/build/emcache
export NODE_COMPILE_CACHE= NODE_DISABLE_COMPILE_CACHE=1 NODE_REPL_HISTORY=
export PYTHONDONTWRITEBYTECODE=1
export KATAM_DECOMP=$R/third_party/katam EMSDK=$R/build/emsdk BUILD=$R/build/web
export MAKEFLAGS=-j4
mkdir -p "$TMPDIR"
# The port's Makefile sets BUILD itself, so it has to be given on the command line.
pmake() { make -C "$R/third_party/katam-port" BUILD="$BUILD" EMSDK="$EMSDK" KATAM_DECOMP="$KATAM_DECOMP" "$@"; }
