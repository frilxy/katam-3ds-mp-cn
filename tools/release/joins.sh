# joins.sh : 15 starts of one console: joining, going back, leaving, a wrong ROM, a damaged one and none. Results in tmp/release/sv_*
cd "$(dirname "$0")/../.." || exit 1; S=tmp/release/saves/some.sav; O=tools/release/one.sh
python3 -u ctr/test/play_server.py 27996 7 > tmp/release/joins.server 2>&1 & J=$!
CFG='picture=wide\nserver=127.0.0.1:27996\n' bash $O join_first start_join_first - 60 b
CFG='nametag=Ann\nserver=127.0.0.1:27996\n' SLOW=300 bash $O join_lid start_join_lid - 90 b
CFG='nametag=Ann\nserver=127.0.0.1:27996\n' SLOW=600 bash $O back start_back $S 150 b
kill -TERM $J; wait $J 2>/dev/null; bash $O leave leave_page $S 120 b
bash tools/release/starts.sh
