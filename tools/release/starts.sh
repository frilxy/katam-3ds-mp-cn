# starts.sh : the starts of a game, one after the other. The second part of joins.sh
cd "$(dirname "$0")/../.." || exit 1; S=tmp/release/saves/some.sav; O=tools/release/one.sh
bash $O play start_play $S 90 b; bash $O black start_black - 60 b; bash $O blackquit start_black_quit - 60 b
bash $O slow start_slow $S 120 b; SLOW=600 bash $O slowest start_slow $S 150 b; bash $O quit start_quit - 60 b
bash $O other start_wrong - 90 b tmp/release/saves/other.gba; bash $O damaged start_damaged - 90 b tmp/release/saves/damaged.gba
bash $O missing start_wrong - 60 b none; bash $O events start_events $S 90 b; bash $O leave leave_page $S 120 b
