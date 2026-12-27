#!/bin/sh
# Proves the tests can fail: puts one bug at a time into a generated copy of one
# source file under the build directory and expects a test to catch it. The real
# sources are never changed.
#   mutants.sh <net dir> <build dir>
set -u
NET=${1:?} BUILD=${2:?}
M=${BUILD:?}/mutant
mkdir -p "$M"
trap 'rm -rf "${BUILD:?}/mutant"' EXIT
FLAGS="-std=c11 -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -I$NET -I$NET/tests"
missed=0

try() {     # name, file, perl substitution, tests that should catch it
    perl -0pe "$3" "$NET/$2" > "$M/$2"
    if cmp -s "$M/$2" "$NET/$2"; then echo "  BROKEN  $1: pattern does not match"; missed=1; return; fi
    SRC=""
    for f in proto rollback client session; do
        if [ $f.c = "$2" ]; then SRC="$SRC $M/$f.c"; else SRC="$SRC $NET/$f.c"; fi
    done
    for t in $4; do
        clang $FLAGS -o "$M/$t" "$NET/tests/$t.c" "$NET/tests/relay.c" $SRC || { echo "  BROKEN  $1: does not compile"; missed=1; return; }
        if ! "$M/$t" 3000 > "$M/out" 2>&1; then
            echo "  caught  $1 [$t] $(grep -m1 -oE 'FAIL.*|ERROR: Addr[^(]*|runtime error.*' "$M/out" | sed 's/^FAIL [^ ]*tests.//' | cut -c1-90)"
        else
            echo "  MISSED  $1 [$t]"; missed=1
        fi
    done
}

try "restores one frame too late"          rollback.c 's/snapshot_before\(rb, bad\)/snapshot_before(rb, bad + 1)/' "test_sim test_rollback test_border"
try "replays one frame too few"            rollback.c 's/f = from; f < rb->frame; f\+\+\)\n        simulate/f = from; f + 1 < rb->frame; f++)\n        simulate/' "test_sim test_rollback"
try "keeps stale snapshots after rollback" rollback.c 's/    forget_after\(rb, from\);\n//' "test_sim test_border"
try "input delayed by one frame"           rollback.c 's/rb->input\[me\]\[AT\(rb->frame\)\] = \*keys & KN_KEYS_VALID;/rb->input[me][AT(rb->frame + 1)] = *keys & KN_KEYS_VALID;/' "test_sim"
try "ignores a wrong guess"                rollback.c 's/rb->used\[s\]\[AT\(f\)\] != keys && f < rb->first_bad/rb->used[s][AT(f)] != keys && keys && f < rb->first_bad/' "test_sim"
try "CPU switch one frame late"            rollback.c 's/rb->cpu_from\[s\] = d->cpu_frame;/rb->cpu_from[s] = d->cpu_frame + 1;/' "test_sim test_rollback"
try "CPU switch in the past, no rollback"  rollback.c 's/if \(d->cpu_frame < rb->frame && d->cpu_frame < rb->first_bad\)/if (0)/' "test_sim test_rollback"
try "drops the last inputs of a leaver"    rollback.c 's/confirm\(rb, s, f, d->keys\[f - d->first_frame\] & KN_KEYS_VALID\)/confirm(rb, s, f, 0)/' "test_sim"
try "confirmed frame one too high"         rollback.c 's/            c = rb->next\[s\];\n    return c;/            c = rb->next[s] + 1;\n    return c;/' "test_sim"
try "rollback limit off by one"            rollback.c 's/>= rb->cfg.max_rollback \|\|/> rb->cfg.max_rollback ||/' "test_sim test_rollback test_border"
try "snapshot ring one slot short"         rollback.c 's/return r \+ k - 1;/return r + k - 2;/' "test_sim test_border"
try "saves one frame too rarely"           rollback.c 's/f - s >= k;/f - s > k;/' "test_sim test_rollback"
try "saves off the multiples"              rollback.c 's/f % k == 0 \|\| s == NONE/s == NONE/' "test_rollback"
try "60th frame not saved when known"      rollback.c 's/int wanted = f > 0 && f % KN_RB_CHECK_INTERVAL == 0;/int wanted = 0;/' "test_sim test_rollback"
try "acks one frame too many"              rollback.c 's/out->ack\[s\] = rb->next\[s\];/out->ack[s] = rb->next[s] + 1;/' "test_sim"
try "ack for a dropped slot"               rollback.c 's/s != me && is_live\(rb, s\)\) \{        /s != me) {/' "test_rollback"
try "absurd ack believed"                  rollback.c 's/    if \(ack > rb->next\[me\]\)\n        ack = rb->next\[me\];[^\n]*\n//' "test_rollback"
try "checksum named 60, not 59"            rollback.c 's/\.frame = f - 1;/.frame = f;/' "test_rollback"
try "trace omits stalled ticks"            rollback.c 's/if \(rb->cfg.trace && !rb->will_advance\)/if (0)/' "test_sim"
try "pacing pushes the wrong way"          rollback.c 's/\(ours - theirs\)/(theirs - ours)/' "test_sim test_border"
try "pacing follows bursts"                rollback.c 's/\+\+rb->silent\[s\] > SKEW_SILENT/0/' "test_sim"
try "accepts any token"                    client.c   's/ \|\| m\.token != c->token//' "test_client"
try "accepts an old LOBBY"                 client.c   's/if \(c->have_lobby && \(int32_t\)\(l->seq - c->lobby\.seq\) <= 0\)/if (0)/' "test_client"
try "keeps a partial save"                 client.c   's/            forget_save\(c\);\n            c->state = KN_LOBBY_JOINED;/            c->state = KN_LOBBY_JOINED;/' "test_client"
try "chunk stored at the wrong place"      client.c   's/\(c->cfg\.save_buf \+ \(size_t\)i \* KN_CHUNK_SIZE, m/(c->cfg.save_buf + (size_t)(i ^ 1) * KN_CHUNK_SIZE, m/' "test_client"
try "START is not acknowledged twice"      client.c   's/        if \(m->u\.start\.game_id != c->game_id\)\n/        if (1)\n/' "test_client"
try "DROP for another game is acked"       client.c   's/ \|\| d->game_id != c->game_id//' "test_client"
try "DROP is never acknowledged"           client.c   's/new_msg\(KN_DROP_ACK\)/new_msg(KN_PONG)/' "test_client"
try "every DESYNC repeat is reported"      client.c   's/ && !c->desync\)/)/' "test_client"
try "BYE sent once"                        client.c   's/BYE_COPIES = 3/BYE_COPIES = 1/' "test_client"
try "server BYE ignored"                   client.c   's/        c->state = KN_SERVER_ENDED;\n//' "test_client"
try "request survives a new leader"        client.c   's/c->state == KN_REQUESTING && !leading/0/' "test_client"
try "abandoned start loses the save"       client.c   's/if \(leading && c->state != KN_DOWNLOADING\)/if (0)/' "test_client"
try "one late chunk wipes a save"          client.c   's/CHUNK_STRAGGLERS = 4/CHUNK_STRAGGLERS = 1/' "test_client"
try "no BYE when timing out"               client.c   's/            c->bye_reason = KN_BYE_ERROR;\n            c->byes_left = BYE_COPIES;\n            send_bye\(c, now\);\n//' "test_client"
try "leaving while joining says nothing"   client.c   's/c->cancelling = c->answers < c->hellos/c->cancelling = 0 \&\& c->hellos/' "test_client"
try "slot from an overtaken HELLO kept"    client.c   's/ && m\.token != c->token\) \{/ \&\& c->token == 0) {/' "test_client"
try "big-endian fields"                    proto.c    's/\(\*\(\*p\)\+\+\) << \(8 \* i\)/(*(*p)++) << (8 * (bytes - 1 - i))/' "test_proto"
try "no upper limit on key count"          proto.c    's/in->count > KN_MAX_KEYS \|\| //; s/        if \(m->u\.input\.count > KN_MAX_KEYS\)\n            return 0;\n//' "test_proto"
try "chunk length not checked"             proto.c    's/if \(body != need \+ m->u\.chunk\.data_len\)/if (0)/' "test_proto"
[ $missed = 0 ] && echo "mutants: ok, every injected bug was caught" || { echo "mutants: some were missed"; exit 1; }
