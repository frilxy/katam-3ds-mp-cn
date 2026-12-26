#!/usr/bin/env bash
# Regenerate the game sources if the port tools changed, then build the node core.
. "$(cd "$(dirname "$0")/../../.." && pwd)/port/env.sh"
# Others read the generated trees, so nobody may see them half written.
[ -n "${KATAM_BUILD_LOCKED:-}" ] || KATAM_BUILD_LOCKED=1 exec "$R/port/locked.sh" "$R/port/core/tools/build.sh" "$@"
{ pmake sync && pmake "$BUILD/katam-node.js"; } > "$R/build/web-sync.log" 2>&1 || { grep -E "error|portify:|Error" "$R/build/web-sync.log" | head -20; exit 1; }
make -C "$R/port/core" 2>&1 | grep -v '^make' | head -30
exit "${PIPESTATUS[0]}"
