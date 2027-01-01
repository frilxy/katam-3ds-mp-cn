# speedcheck.sh FILE : is this result of the speed test complete, of version 8, and does the reading tool take it?
F=$1; bad=0; no() { echo "FAILED: $F: $*"; bad=1; }
grep -q "^Speed test, version 8" "$F" || no "not version 8"; grep -q "^END" "$F" && tail -1 "$F" | grep -q "^All of it took" || no "not complete"
grep -q "^Lean snapshot.*[0-9]" "$F" && grep -q "^Lean restore.*[0-9]" "$F" || no "no lean lines"
grep -q "^Drawing by 1 core .*[0-9]" "$F" && grep -q "^Drawing by 2 cores.*[0-9]" "$F" && grep -q " pictures, 0 of them not the same" "$F" || no "no lines about a second core"
grep "WRONG\|could not be reached\|could not be played" "$F" && no "a test in it"
O=$(python3 -B ctr/tools/read_speedtest.py "$F" 2>&1); R=$?
# 2 is right here: complete, but made in an emulator
[ $R = 2 ] && grep -q "Made in an emulator" <<< "$O" && ! grep -q "did not finish\|Traceback" <<< "$O" || no "read_speedtest.py: status $R"
grep -q "Lean snapshot" <<< "$O" && grep -q "Lean restore" <<< "$O" || no "read_speedtest.py does not show the lean lines"
grep "Lean \|^Snapshot\|^Restore\|Heavy" "$F"; [ $bad = 0 ] && echo "SPEED TEST CHECKED: $F"; exit $bad
