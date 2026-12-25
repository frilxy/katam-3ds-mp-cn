# Source before running a compiler, make, Python or the emulator by hand:
# keeps every temporary file inside the project.
KATAM_ROOT=$(cd "$(dirname "${BASH_SOURCE[0]:-${(%):-%x}}")/../.." && pwd)
export KATAM_ROOT
export TMPDIR=$KATAM_ROOT/tmp/game3ds TMP=$KATAM_ROOT/tmp/game3ds TEMP=$KATAM_ROOT/tmp/game3ds
export PYTHONDONTWRITEBYTECODE=1 DEVKITPRO=/opt/devkitpro DEVKITARM=/opt/devkitpro/devkitARM
mkdir -p "$TMPDIR"
