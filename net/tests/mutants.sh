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
    for f in proto rollback client session host; do
        if [ $f.c = "$2" ]; then SRC="$SRC $M/$f.c"; else SRC="$SRC $NET/$f.c"; fi
    done
    for t in $4; do
        how=${t#*:}; [ "$how" = "$t" ] && how=; t=${t%%:*}          # test_sim:mixed = test_sim 3000 mixed
        clang $FLAGS -o "$M/$t" "$NET/tests/$t.c" $SRC || { echo "  BROKEN  $1: does not compile"; missed=1; return; }
        if ! "$M/$t" 3000 $how > "$M/out" 2>&1; then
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
try "nobody runs ahead of a slower one"    rollback.c 's/rb->skew\[s\] - planned_lead\(rb, s\)/rb->skew[s]/' "test_sim:mixed"
try "the slower one runs ahead"            rollback.c 's/rb->skew\[s\] - planned_lead\(rb, s\)/rb->skew[s] + planned_lead(rb, s)/' "test_sim:mixed"
try "lead larger than the delay"           rollback.c 's/return half > most.*?;/return half;/' "test_sim:mixed"
try "limits read from the wrong slot"      session.c  's/memcpy\(rc.peer_rollback, ev->u.start.max_rollback/memcpy(rc.peer_rollback + 1, ev->u.start.max_rollback/; s/sizeof rc.peer_rollback\)/sizeof rc.peer_rollback - 1)/' "test_sim:mixed"
try "START with a false limit accepted"    client.c   's/ \|\| m->u.start.max_rollback\[c->slot\] != c->cfg.max_rollback\)/)/' "test_client"
try "accepts any token"                    client.c   's/ \|\| m\.token != c->token//' "test_client"
try "accepts an old LOBBY"                 client.c   's/if \(c->have_lobby && \(int32_t\)\(l->seq - c->lobby\.seq\) <= 0\)/if (0)/' "test_client"
try "keeps a partial save"                 client.c   's/            forget_save\(c\);\n            c->state = KN_LOBBY_JOINED;/            c->state = KN_LOBBY_JOINED;/' "test_client"
try "chunk stored at the wrong place"      client.c   's/\(c->cfg\.save_buf \+ \(size_t\)i \* KN_CHUNK_SIZE, m/(c->cfg.save_buf + (size_t)(i ^ 1) * KN_CHUNK_SIZE, m/' "test_client"
try "START is not acknowledged twice"      client.c   's/        if \(m->u\.start\.game_id != c->game_id\)\n/        if (1)\n/' "test_client"
try "DROP for another game is acked"       client.c   's/ \|\| d->game_id != c->game_id//' "test_client"
try "DROP is never acknowledged"           client.c   's/new_msg\(KN_DROP_ACK\)/new_msg(KN_PONG)/' "test_client"
try "every DESYNC repeat is reported"      client.c   's/ \|\| c->desync\)/)/' "test_client"
try "BYE sent once"                        client.c   's/BYE_COPIES = 3/BYE_COPIES = 1/' "test_client"
try "server BYE ignored"                   client.c   's/        c->state = KN_SERVER_ENDED;\n//' "test_client"
try "request survives a new leader"        client.c   's/c->state == KN_REQUESTING && !leading/0/' "test_client"
try "abandoned start loses the save"       client.c   's/if \(leading && c->state != KN_DOWNLOADING\)/if (0)/' "test_client"
try "one late chunk wipes a save"          client.c   's/CHUNK_STRAGGLERS = 4/CHUNK_STRAGGLERS = 1/' "test_client"
try "no BYE when timing out"               client.c   's/            c->bye_reason = KN_BYE_ERROR;\n            c->byes_left = BYE_COPIES;\n            send_bye\(c, now\);\n//' "test_client"
try "leaving while joining says nothing"   client.c   's/c->cancelling = c->answers < c->hellos/c->cancelling = 0 \&\& c->hellos/' "test_client"
try "gives up after 5 s in the game too"     client.c   's/KN_LOBBY_JOINED \? LOBBY_TIMEOUT_MS : TIMEOUT_MS/KN_LOBBY_JOINED ? LOBBY_TIMEOUT_MS : LOBBY_TIMEOUT_MS/' "test_client"
try "silent for long in the lobby"          client.c   's/PING_QUIET_MS = 250/PING_QUIET_MS = 1000/' "test_client"
try "DESYNC in LOBBY ignored"               client.c   's/if \(l->desync_frame && /if (0 \&\& /' "test_client"
try "only looks at what arrives"            client.c   's/return heard > waits \? heard : waits;/(void)waits; return heard;/' "test_client"
try "one lost PING looks like a dead way"    client.c   's/\(c->unanswered && now - c->asked_at >= QUIET_MS\)/0/' "test_client"
try "slot from an overtaken HELLO kept"    client.c   's/ && m\.token != c->token\) \{/ \&\& c->token == 0) {/' "test_client"
try "big-endian fields"                    proto.c    's/\(\*\(\*p\)\+\+\) << \(8 \* i\)/(*(*p)++) << (8 * (bytes - 1 - i))/' "test_proto"
try "no upper limit on key count"          proto.c    's/in->count > KN_MAX_KEYS \|\| //; s/        if \(m->u\.input\.count > KN_MAX_KEYS\)\n            return 0;\n//' "test_proto"
try "chunk length not checked"             proto.c    's/if \(body != need \+ m->u\.chunk\.data_len\)/if (0)/' "test_proto"
try "one length byte short in INPUTS"       proto.c    's/if \(p != data \+ len\)\n            return KN_ERR_LENGTH;/if (0)\n            return KN_ERR_LENGTH;/' "test_proto"
try "a slot twice in INPUTS"                proto.c    's/ \|\| \(seen >> slot & 1\)//' "test_proto"
try "INPUTS: only the first player"         client.c   's/i < m\.u\.inputs\.count/i < 1/' "test_client"
try "waiting consoles repeat at full rate"  session.c  's/REPEAT_EVERY_MAX = 6/REPEAT_EVERY_MAX = 1/; s/if \(slow && trouble\)/if (0)/' "test_slow"
try "never sends less over a slow link"     session.c  's/if \(slow && trouble\)/if (0)/' "test_slow"
try "goes on sending less afterwards"       session.c  's/s->send_every \/= 2;/;/' "test_slow"
# Colours and treasures in the lobby.
try "told limit above the own one"         session.c  's/ \|\| cc\.max_rollback > limit//' "test_client"
try "own limit told, not the lower one"    session.c  's/cfg->told_rollback \? cfg->told_rollback : limit/limit/' "test_client"
try "plans with the limit nobody was told" rollback.c 's/rb->cfg\.peer_rollback\[rb->cfg\.local_slot\] -/rb->cfg.max_rollback -/' "test_sim:mixed"
try "a lost choice is not repeated"        client.c   's/now - c->colour_at >= CHOICE_MS/0/' "test_client"
try "no pause between two choices"         client.c   's/!c->colour_sent \|\| now - c->colour_at >= CHOICE_MS/1/' "test_client"
try "a choice waits for the next poll"     client.c   's/c->colour_picks\[slot\]\+\+;\n    send_choices\(c, now\);/c->colour_picks[slot]++;/' "test_client"
try "START_REQ does not wait for colours"  client.c   's/ && colour_known\(c\) && treasures_known\(c\)//' "test_client"
try "own colour only after the answer"     client.c   's/int own = slot == c->slot && !colour_known\(c\);/int own = 0;/' "test_client"
try "a save's change counts as a pick"     client.c   's/            \(int16_t\)\(l->colour_seq\[i\] - c->lobby\.colour_seq\[i\]\) > 0 && /            /' "test_client"
try "colours of LOBBY in a game"           client.c   's/    if \(c->state == KN_PLAYING\)\n        return c->start_colour\[slot\];\n//' "test_client"
try "host: any player's treasures count"   host.c     's/    if \(s == save_owner\(h\)\)/    memcpy(h->treasures, c->treasures, 36);\n    if (s == save_owner(h))/; s/    look_at_treasures\(h\);\n//' "test_client"
try "host: paint not looked up"            host.c     's/kn_has_paint\(h->has_treasures \? h->treasures : NULL, h->c\[i\]\.colour\)/h->c[i].colour < KN_PAINTS/' "test_client test_host"
try "host: old choices count"              host.c     's/\(int16_t\)\(m->u\.colour\.seq - c->colour_seq\) <= 0/0/' "test_client"
try "host: tells every choice at once"     host.c     's/now - h->c\[s\]\.told_at < CHOICE_MS/0/' "test_client"
try "host: tells choices with the next LOBBY" host.c  's/h->c\[s\]\.told_at = now;\n    send_lobby\(h, now\);/h->c[s].told_at = now;/' "test_client"
try "host: colours change in a game"       host.c     's/memcpy\(m\.u\.start\.colour, h->colours, sizeof h->colours\);/for (int k = 0; k < KN_SLOTS; k++) m.u.start.colour[k] = h->c[k].is ? 255 : 255;/' "test_client"
try "extra paints need a save"             proto.c    's/return colour < KN_PAINTS;/return treasures \&\& colour < KN_PAINTS;/' "test_proto test_client"
try "one paint too many"                   proto.c    's/return colour < KN_PAINTS;/return colour <= KN_PAINTS;/' "test_proto"
try "one paint too few"                    proto.c    's/return colour < KN_PAINTS;/return colour < KN_PAINTS - 1;/' "test_proto"
try "the save decides about paint 14"      proto.c    's/colour >= KN_SAVE_PAINTS/colour > KN_SAVE_PAINTS/' "test_proto"
try "paint 13 for everybody"               proto.c    's/colour >= KN_SAVE_PAINTS/colour >= KN_SAVE_PAINTS - 1/' "test_proto"
try "LOBBY with paint 24"                  proto.c    's/return colour < KN_PAINTS \|\|/return colour <= KN_PAINTS ||/' "test_proto"
try "paints read from the wrong place"     proto.c    's/treasures \+ 20|treasures\[20/treasures[21/' "test_proto"
# The relay of host.c. The server's own tests find what these games do not (server/tests/test_host.py).
try "host: input passed on with a wrong token" host.c 's/copy\[8 \+ b\] = \(uint8_t\)\(h->c\[i\]\.token/copy[8 + b] = (uint8_t)(h->c[s].token/' "test_sim"
try "host: CPU frame one too late"         host.c     's/m\.u\.drop\.cpu_frame = gone->next;/m.u.drop.cpu_frame = gone->next + 1;/' "test_sim"
try "host: DROP is not repeated"           host.c     's/if \(c->is == KN_HOST_GONE && c->drop_waits/if (0 \&\& c->drop_waits/' "test_sim"
try "host: START is not repeated"          host.c     's/&& !c->started && now - c->last_start >= RESEND_MS/\&\& 0/' "test_client"
try "host: chunks are not sent again"      host.c     's/CHUNK_RESEND_MS = 500/CHUNK_RESEND_MS = 100000000/' "test_client"
try "host: limits are not passed on"       host.c     's/memcpy\(m\.u\.start\.max_rollback, h->limits, sizeof h->limits\);//' "test_sim"
try "host: checksums are never compared"   host.c     's/if \(!mask \|\| h->desync_sent/if (1 || h->desync_sent/' "test_sim"
try "host: any PONG counts"                host.c     's/!c->pings\[k\]\.open \|\| c->pings\[k\]\.stamp != stamp/0/' "test_client"
try "host: latency of the wrong player"    host.c     's/ping_ms\[i\] = \(uint16_t\)h->c\[i\]\.rtt_ms/ping_ms[i] = (uint16_t)h->c[leader(h)].rtt_ms/' "test_client"
try "host: wrong reason for a player gone" host.c     's/m\.u\.drop\.reason = gone->why;/m.u.drop.reason = KN_GONE_TIMED_OUT;/' "test_client"
[ $missed = 0 ] && echo "mutants: ok, every injected bug was caught" || { echo "mutants: some were missed"; exit 1; }
