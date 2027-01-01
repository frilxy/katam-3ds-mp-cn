# source card.sh FOLDER|- : options for tools/azahar.sh about saves. WIPE removes all, GET fetches all, PUT puts those of the folder as put-NAME,
# which "0 clean" of a script gives their names; with NOW=1 as they are, for a script without it.
WIPE=(-d "3ds/katam/online*" -d "3ds/katam/single*" -d "3ds/katam/put-*" -d "3ds/katam/saves/*" -d "3ds/katam/saves/deleted/*")
GET=(-g "3ds/katam/online*" -g "3ds/katam/single*" -g "3ds/katam/saves/*")
PUT=(); [ "$1" = - ] || for f in "$1"/*.sav "$1"/saves/*; do [ -f "$f" ] || continue
  d=3ds/katam/; case $f in */saves/*) d=3ds/katam/saves/ ;; esac; [ "$NOW" = 1 ] || d=${d}put-; PUT+=(-p "$f:$d${f##*/}"); done
