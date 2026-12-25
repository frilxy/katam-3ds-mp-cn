#!/bin/bash
# Run a .3dsx or .cia in Azahar as a New 3DS and collect what it writes to its SD card.
#
#   tools/azahar.sh [options] FILE
#     -n NAME      instance, a or b (default: whichever is free). Each has its own
#                  data folder. There are only these two, so never more than two
#                  emulators run; a further start waits for its turn.
#     -w SECONDS   how long to wait for a turn (default 900)
#     -t SECONDS   time limit (default 60)
#     -r PATH      result file on the emulated SD card, e.g. 3ds/katam/probe.txt
#     -u TEXT      stop once the result file contains TEXT (default: once it exists)
#     -p SRC:DST   put a project file on the emulated SD card first (repeatable)
#     -i SCRIPT    button script, put at 3ds/katam/input.txt (see probe/autoinput.h)
#     -s FACTOR    speed limit in percent, 0 = unlimited (default 100)
#     -v PERCENT   volume (default 0)
#
# Everything the emulator writes stays in build/azahar/NAME. A sandbox profile
# refuses any other write, and afterwards this script looks for strays anyway.
# macOS updates its own app records when the emulator starts (see
# probe/README.md). Started directly, the emulator would use ~/Library instead.
#
# Two players on one Mac, with a server on 127.0.0.1:
#   tools/azahar.sh -n a -t 60 -i p1.txt -r 3ds/katam/log.txt -u END game.3dsx &
#   tools/azahar.sh -n b -t 60 -i p2.txt -r 3ds/katam/log.txt -u END game.3dsx &
#   wait
#
# Exit status: 0 result found (or no -r given), 1 no result in time, 2 cannot run,
# 3 the program crashed (stopped at the first exception, which is printed).
# 4 it touched unmapped memory, which only the emulator survives.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd -P)
APP=$ROOT/third_party/azahar/azahar-macos-arm64-2127.1.1/Azahar.app/Contents/MacOS/azahar
BASE=$ROOT/build/azahar
MAX_MB=4096 # per instance; stop it rather than push the Mac into swap

die() { echo "azahar.sh: $*" >&2; exit 2; }

name= wait=900 limit=60 result= until= script= speed=100 volume=0 puts=()
while getopts n:w:t:r:u:p:i:s:v: o; do
    case $o in
        n) name=$OPTARG ;; w) wait=$OPTARG ;; t) limit=$OPTARG ;; r) result=$OPTARG ;; u) until=$OPTARG ;;
        p) puts+=("$OPTARG") ;; i) script=$OPTARG ;; s) speed=$OPTARG ;; v) volume=$OPTARG ;;
        *) die "see the top of this file for usage" ;;
    esac
done
shift $((OPTIND - 1))
[ $# -eq 1 ] && [ -f "$1" ] || die "give one .3dsx or .cia file"
case $name in a|b|"") ;; *) die "the instance must be a or b: never more than two" ;; esac
file=$(cd "$(dirname "$1")" && pwd -P)/$(basename "$1")
[ -x "$APP" ] || die "no emulator at $APP"
# "touch build/azahar/PAUSED" stops every new start.
[ ! -e "$BASE/PAUSED" ] || [ "${AZAHAR_IGNORE_PAUSE:-}" = 1 ] || die "paused: build/azahar/PAUSED exists"

# One lock per instance, held on descriptor 9 by this script and by the emulator
# it starts. The kernel drops it when both are gone, so it cannot go stale.
mkdir -p "$BASE"
take() {
    exec 9>>"$BASE/lock.$1"
    perl -MFcntl=:flock -e 'open(F, ">&=9") or exit 1; exit !flock(F, LOCK_EX | LOCK_NB)'
}
waited=0 got=
while :; do
    for n in ${name:-a b}; do
        if take "$n"; then got=$n; break; fi
    done
    [ -z "$got" ] || break
    [ $waited -lt "$wait" ] || die "still busy after ${wait}s"
    [ $waited -gt 0 ] || echo "azahar.sh: waiting for a free instance" >&2
    sleep 1; waited=$((waited + 1))
done
name=$got

home=$BASE/$name/home
data="$home/Library/Application Support/Azahar"
sd=$data/sdmc
pidfile=$BASE/$name/pid
mkdir -p "$home/tmp" "$data/config" "$data/log" "$sd/3ds/katam"
export TMPDIR=$home/tmp

run() { # the emulator, contained; exec keeps the pid ours
    cd "$BASE/$name" || exit 2
    exec env -u XDG_DATA_HOME -u XDG_CONFIG_HOME -u XDG_CACHE_HOME \
        QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM=1 \
        HOME="$home" CFFIXED_USER_HOME="$home" TMPDIR="$home/tmp" \
        /usr/bin/sandbox-exec -D ROOT="$BASE/$name" -f "$ROOT/tools/azahar.sb" "$APP" "$@"
}

# Azahar shows a blocking dialog ("being run directly rather than via the
# Azahar.app bundle") when its ppid is not 1, so launchd has to be its parent.
# The middle shell exits at once and launchd adopts the emulator. Sets $pid.
start() { # LOG SECONDS ARGS...
    local log=$1 most=$2; shift 2
    ( (run "$@") >"$log" 2>&1 </dev/null & echo $! >"$pidfile" )
    pid=$(cat "$pidfile")
    for _ in 1 2 3 4 5 6 7 8 9 10; do ours && break; sleep 0.1; done # until exec is done
    # A watchdog ends it if this script is killed or hangs. It does not hold the lock.
    ( (
        trap '' INT TERM HUP
        end=$((SECONDS + most + 15))
        while ours; do
            if ! kill -0 $$ 2>/dev/null || [ $SECONDS -gt $end ]; then finish; break; fi
            sleep 1
        done
    ) >/dev/null 2>&1 </dev/null 9>&- & )
}
ours() { ps -p "$pid" -o command= 2>/dev/null | grep -qF "$APP"; } # the pid may be reused
finish() {
    ours && kill "$pid" 2>/dev/null
    for _ in 1 2 3 4 5 6; do ours || return 0; sleep 0.5; done
    ours && kill -9 "$pid" 2>/dev/null
}
pid=
stop() { [ -z "$pid" ] || finish; pid=; rm -f "$pidfile"; }
trap stop EXIT
trap 'exit 2' INT TERM HUP

# Settings are written fresh so that every run is the same.
python3 - "$data/config/qt-config.ini" "$speed" "$volume" <<'PY'
import sys
path, speed, volume = sys.argv[1:]
want = {
    "Audio": {"volume": str(int(volume) / 100)},
    "Miscellaneous": {"check_for_update_on_start": "false", "log_filter": "*:Info"},
    "Renderer": {"frame_limit": speed, "use_vsync": "false"},
    "System": {"is_new_3ds": "true"},
    "UI": {"firstStart": "false", "confirmClose": "false", "enable_discord_presence": "false",
           "pauseWhenInBackground": "false", "calloutFlags": "1"},
}
with open(path, "w") as f:
    for section, keys in want.items():
        f.write(f"[{section}]\n")
        for k, v in keys.items():
            f.write(f"{k}\\default=false\n{k}={v}\n")
PY

# libctru refuses to start sound without this file. The emulator never runs it, so
# zeros will do. It is not real firmware: do not copy it to a console.
mkdir -p "$sd/3ds"
[ -s "$sd/3ds/dspfirm.cdc" ] || head -c 4096 /dev/zero >"$sd/3ds/dspfirm.cdc"

for p in ${puts[@]+"${puts[@]}"}; do
    mkdir -p "$(dirname "$sd/${p#*:}")" && cp "${p%%:*}" "$sd/${p#*:}" || die "cannot put $p"
done
rm -f "$sd/3ds/katam/input.txt"
[ -z "$script" ] || cp "$script" "$sd/3ds/katam/input.txt" || die "cannot read $script"
[ -z "$result" ] || rm -f "$sd/$result"

if [ "${file##*.}" = cia ]; then
    # A .cia has to be installed; the emulator then boots the installed title.
    start "$BASE/$name/install.log" 60 -i "$file"
    for _ in $(seq 120); do ours || break; sleep 0.5; done
    ours && { cat "$BASE/$name/install.log"; die "installing did not finish in 60 s"; }
    id=$(python3 - "$file" <<'PY'
import struct, sys
d = open(sys.argv[1], "rb").read(0x4000)
hdr, _, _, cert, tik, tmd = struct.unpack_from("<IHHIII", d)
up = lambda n: (n + 63) & ~63
tik_at = up(hdr) + up(cert)
print("%016x" % struct.unpack_from(">Q", d, tik_at + 0x140 + 0x9C)[0])
PY
)
    file=$(find "$sd/Nintendo 3DS" -path "*/title/${id:0:8}/${id:8}/content/*.app" 2>/dev/null | head -1)
    [ -n "$file" ] || { cat "$BASE/$name/install.log"; die "title $id is not on the emulated SD card after installing"; }
fi

rm -f "$data/log/azahar_log.txt"
marker=$BASE/$name/started
touch "$marker"
start "$BASE/$name/console.log" "$limit" "$file"

begun=$SECONDS peak=0 why="time limit of ${limit}s reached" status=1
[ -n "$result" ] || status=0
while [ $((SECONDS - begun)) -lt "$limit" ]; do
    sleep 0.5
    ours || why="emulator exited by itself"
    if [ -n "$result" ] && [ -f "$sd/$result" ] && { [ -z "$until" ] || grep -qF -- "$until" "$sd/$result"; }; then
        why="result found"; status=0
    fi
    # A crashed program repeats its exception for ever, filling the log and leaving a
    # dialog on the screen. The first report is the one that matters.
    if grep -aqm1 'LogException' "$data/log/azahar_log.txt" 2>/dev/null; then why="the program CRASHED"; status=3; fi
    case $why in time*) ;; *) break ;; esac
    mb=$(( $(ps -p "$pid" -o rss= 2>/dev/null || echo 0) / 1024 ))
    [ "$mb" -gt "$peak" ] && peak=$mb
    if [ "$mb" -gt $MAX_MB ]; then why="stopped: used $mb MB"; break; fi
done
stop

if [ -n "$result" ]; then
    echo "=== $sd/$result"
    if [ ! -f "$sd/$result" ]; then echo "(not written)"
    elif [ -s "$sd/$result" ] && ! LC_ALL=C grep -Iq . "$sd/$result"; then echo "(binary, $(stat -f %z "$sd/$result") bytes)"
    else cat "$sd/$result"; fi
fi
# The emulator answers reads outside mapped memory with 0. A console stops there.
wild=$(grep -ac 'unmapped \(Read\|Write\)' "$data/log/azahar_log.txt" 2>/dev/null)
if [ "${wild:-0}" -gt 0 ] && [ $status != 3 ]; then
    echo "=== FAILED: $wild accesses to unmapped memory would crash a console. The first ones:"
    grep -am5 'unmapped \(Read\|Write\)' "$data/log/azahar_log.txt"
    status=4
fi
if [ $status = 3 ]; then
    echo "=== first exception"
    grep -am1 -B2 -A20 'LogException' "$data/log/azahar_log.txt"
fi
echo "=== emulator log, warnings and errors (last 25): $data/log/azahar_log.txt"
grep -aE "<(Warning|Error|Critical)>" "$data/log/azahar_log.txt" 2>/dev/null | tail -25
# A crash loop writes 100 MB in a second; its start is enough.
if [ "$(stat -f %z "$data/log/azahar_log.txt" 2>/dev/null || echo 0)" -gt 5000000 ]; then
    head -c 1000000 "$data/log/azahar_log.txt" >"$data/log/trimmed" && mv "$data/log/trimmed" "$data/log/azahar_log.txt"
fi
shots=$(find "$sd/3ds/katam/shots" -name '*.bmp' -newer "$marker" 2>/dev/null)
[ -z "$shots" ] || { echo "=== screenshots:"; echo "$shots"; }
echo "=== $why after $((SECONDS - begun))s, peak memory $peak MB, instance $name"

# Look for anything the run left outside the project.
strays=$(for d in "$HOME/Library/Application Support" "$HOME/Library/Preferences" "$HOME/Library/Caches" \
    "$HOME/Library/Saved Application State" "$HOME/Library/HTTPStorages" "$HOME/Library/Logs/DiagnosticReports" \
    /private/tmp "$(getconf DARWIN_USER_TEMP_DIR)" "$(getconf DARWIN_USER_CACHE_DIR)"; do
    find "$d" -maxdepth 3 \( -iname '*azahar*' -o -iname '*citra*' \) -newer "$marker" -print 2>/dev/null
done)
[ -z "$strays" ] || { echo "=== WARNING, written outside the project during this run:"; echo "$strays"; }
exit $status
