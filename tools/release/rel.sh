# rel.sh NAME SCRIPT MODEL SECONDS [INSTANCE] [SAVE|-] [LIMIT] [SPEED] : the exact release file, with buttons from a movie. Results in tmp/release/rel/NAME/
# CIA=, CFG=, PROBE= (New: order of the input reads, from "movie.py probe")
cd "$(dirname "$0")/../.." || exit 1; export TMPDIR=$PWD/tmp/release/rel PYTHONDONTWRITEBYTECODE=1
O=tmp/release/rel/$1; D=3ds/katam; rm -rf "$O"; mkdir -p "$O"
python3 tools/release/movie.py make "$2" "$O/keys.ctm" $4 $([ "$3" = new ] && echo ${PROBE:-tmp/release/rel/probe_new.txt}) > "$O/movie.txt" || exit 1
printf "${CFG:-nametag=Ann\nlog_view=0\npicture=wide\n}" > "$O/config.txt"
source tools/release/card.sh -; X=(); [ "${6:--}" != - ] && X=(-p "$6:$D/single.sav");
tools/azahar.sh -w 1700 -m $3 -s ${8:-0} -t ${7:-300} ${5:+-n $5} "${WIPE[@]}" -d "$D/diag/*.kdg" -d "$D/speedtest*.txt" -d "$D/old3ds*.txt" -d "$D/autotest.txt" \
  -p "rom/katam.gba:$D/katam.gba" -p "$O/config.txt:$D/config.txt" "${X[@]}" -k "$O/keys.ctm" \
  "${GET[@]}" -g "$D/diag/*.kdg" -g "$D/speedtest*.txt" -g "$D/old3ds*.txt" -o "$O" "${CIA:-build/release/katam.cia}" > "$O/run.txt" 2>&1; R=$?
I=$(grep -o 'instance [a-d]$' "$O/run.txt" | cut -d' ' -f2); E=$(grep -c 'Expected to read' "build/azahar/$I/home/Library/Application Support/Azahar/log/azahar_log.txt")
rm "$O/keys.ctm"; echo "$1 ($3): status $R, $(grep '^=== .* after' "$O/run.txt"), $E input reads out of step"; ls "$O"
