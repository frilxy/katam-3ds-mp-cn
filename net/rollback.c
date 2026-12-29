#include "rollback.h"

#include <string.h>

#define NONE UINT32_MAX
#define AT(f) ((f) % KN_RB_HISTORY)

enum { SKEW_ONE = 4096, SKEW_SMOOTH = 32, SKEW_SILENT = 3, PACE_PER_FRAME = 10000, PACE_LIMIT = 30000 };
/* What a console that runs ahead keeps free below its own limit; with 2 frames the Old 3DS shows the wait less often still. */
enum { LEAD_MARGIN = SKEW_ONE };

static void trace(const kn_rollback *rb, kn_trace *ev, kn_trace_type type, uint32_t frame)
{
    ev->type = type;
    ev->local_frame = rb->frame;
    ev->frame = frame;
    rb->cfg.trace(rb->cfg.trace_user, ev);
}

static int is_player(const kn_rollback *rb, int s)
{
    return rb->cfg.player_mask >> s & 1;
}

static int is_live(const kn_rollback *rb, int s)
{
    return rb->live_mask >> s & 1;
}

int kn_rb_slots_needed(const kn_rb_config *cfg)
{
    if (cfg->sync_test)
        return cfg->sync_test + 1;
    int r = cfg->max_rollback ? cfg->max_rollback : KN_RB_DEFAULT_ROLLBACK;
    int k = cfg->save_interval ? cfg->save_interval : KN_RB_DEFAULT_INTERVAL;
    return r + k - 1;
}

int kn_rb_init(kn_rollback *rb, const kn_rb_config *cfg)
{
    memset(rb, 0, sizeof *rb);
    rb->cfg = *cfg;
    if (!rb->cfg.max_rollback)
        rb->cfg.max_rollback = KN_RB_DEFAULT_ROLLBACK;
    if (!rb->cfg.save_interval)
        rb->cfg.save_interval = KN_RB_DEFAULT_INTERVAL;
    for (int i = 0; i < KN_SLOTS; i++)
        if (!rb->cfg.peer_rollback[i])
            rb->cfg.peer_rollback[i] = rb->cfg.max_rollback;
    if (cfg->local_slot >= KN_SLOTS || cfg->player_mask > 15 ||
        !(cfg->player_mask >> cfg->local_slot & 1) ||
        rb->cfg.max_rollback > KN_RB_MAX_ROLLBACK || rb->cfg.save_interval > KN_RB_MAX_INTERVAL ||
        cfg->sync_test > KN_RB_MAX_ROLLBACK ||
        !cfg->cb.save || !cfg->cb.load || !cfg->cb.advance || !cfg->cb.checksum)
        return -1;
    rb->slots = kn_rb_slots_needed(&rb->cfg);
    rb->live_mask = cfg->player_mask;
    rb->first_bad = NONE;
    rb->next_check = KN_RB_CHECK_INTERVAL;
    for (int i = 0; i < KN_SLOTS; i++)
        rb->cpu_from[i] = is_player(rb, i) ? NONE : 0;
    for (int i = 0; i < KN_RB_MAX_SLOTS; i++)
        rb->snap_frame[i] = NONE;
    return 0;
}

/* ---- snapshots ---- */

static int has_snapshot(const kn_rollback *rb, uint32_t f)
{
    return rb->snap_frame[f % (uint32_t)rb->slots] == f;
}

/* Newest valid snapshot at or before f, or NONE. */
static uint32_t snapshot_before(const kn_rollback *rb, uint32_t f)
{
    uint32_t best = NONE;
    for (int i = 0; i < rb->slots; i++) {
        uint32_t s = rb->snap_frame[i];
        if (s != NONE && s <= f && (best == NONE || s > best))
            best = s;
    }
    return best;
}

static void take_snapshot(kn_rollback *rb, uint32_t f)
{
    int slot = (int)(f % (uint32_t)rb->slots);
    rb->cfg.cb.save(rb->cfg.cb.user, slot);
    rb->snap_frame[slot] = f;
    rb->stats.saves++;
}

/* Snapshots after f were made from states that are about to be recomputed. */
static void forget_after(kn_rollback *rb, uint32_t f)
{
    for (int i = 0; i < rb->slots; i++)
        if (rb->snap_frame[i] != NONE && rb->snap_frame[i] > f)
            rb->snap_frame[i] = NONE;
}

/* ---- simulation ---- */

static void simulate(kn_rollback *rb, uint32_t f, int is_replay)
{
    uint16_t in[KN_SLOTS];
    uint8_t cpu = 0;
    int guessed = 0;
    for (int s = 0; s < KN_SLOTS; s++) {
        in[s] = 0;
        if (f >= rb->cpu_from[s]) {
            cpu |= (uint8_t)(1u << s);
        } else if (f < rb->next[s]) {
            in[s] = rb->input[s][AT(f)];
        } else {
            guessed = 1;
            if (rb->next[s] > 0)
                in[s] = rb->input[s][AT(rb->next[s] - 1)];
        }
        rb->used[s][AT(f)] = in[s];
    }

    int wanted = f > 0 && f % KN_RB_CHECK_INTERVAL == 0;
    if (guessed) {
        /* On multiples of the interval, so that the 60th frames add no saves. */
        uint32_t s = snapshot_before(rb, f), k = rb->cfg.save_interval;
        wanted |= f % k == 0 || s == NONE || f - s >= k;
    }
    if (wanted && !has_snapshot(rb, f))
        take_snapshot(rb, f);

    if (rb->cfg.trace && !is_replay) {
        kn_trace ev = { .value = kn_rb_pace_ppm(rb), .cpu_mask = cpu };
        memcpy(ev.keys, in, sizeof ev.keys);
        trace(rb, &ev, KN_TR_FRAME, f);
    }
    rb->cfg.cb.advance(rb->cfg.cb.user, in, cpu, is_replay);
}

static uint32_t compute_confirmed(const kn_rollback *rb)
{
    uint32_t c = rb->frame;
    for (int s = 0; s < KN_SLOTS; s++)
        if (s != rb->cfg.local_slot && is_live(rb, s) && rb->next[s] < c)
            c = rb->next[s];
    return c;
}

static void roll_back(kn_rollback *rb)
{
    uint32_t bad = rb->first_bad;
    rb->first_bad = NONE;
    rb->last_depth = 0;
    if (bad == NONE || bad >= rb->frame)
        return;
    /* Every guessed frame was saved or lies within save_interval of a save,
     * and the ring is long enough to keep it, so this always finds one. */
    uint32_t from = snapshot_before(rb, bad);
    if (rb->cfg.trace) {
        kn_trace ev = { .value = (int32_t)(rb->frame - from) };
        trace(rb, &ev, KN_TR_ROLLBACK, from);
    }
    rb->cfg.cb.load(rb->cfg.cb.user, (int)(from % (uint32_t)rb->slots));
    rb->stats.loads++;
    forget_after(rb, from);
    for (uint32_t f = from; f < rb->frame; f++)
        simulate(rb, f, 1);

    uint32_t depth = rb->frame - from;
    rb->last_depth = depth;
    rb->stats.rollbacks++;
    rb->stats.replayed_frames += depth;
    if (depth > rb->stats.max_depth)
        rb->stats.max_depth = depth;
}

static void make_checksums(kn_rollback *rb)
{
    while (rb->next_check <= rb->confirmed && rb->next_check < rb->frame) {
        uint32_t f = rb->next_check;
        rb->next_check += KN_RB_CHECK_INTERVAL;
        if (!has_snapshot(rb, f))
            continue;
        uint64_t h = rb->cfg.cb.checksum(rb->cfg.cb.user, (int)(f % (uint32_t)rb->slots));
        rb->stats.checksums++;
        if (rb->check_count == KN_RB_CHECK_QUEUE) {     /* nobody is reading them */
            rb->check_head = (rb->check_head + 1) % KN_RB_CHECK_QUEUE;
            rb->check_count--;
        }
        unsigned tail = (rb->check_head + rb->check_count++) % KN_RB_CHECK_QUEUE;
        rb->checks[tail].frame = f - 1;     /* on the wire: the last frame that ran */
        rb->checks[tail].hash = h;
        if (rb->cfg.trace) {
            kn_trace ev = { .hash = h };
            trace(rb, &ev, KN_TR_HASH, f - 1);
        }
    }
}

/* ---- pacing ---- */

/* Our lead over a peer is half the difference between our lead as we see it
 * and the peer's lead as it sees it: the network delay is in both and cancels.
 * Not while a peer is silent for longer than jitter explains: our view of it ages
 * then, and it would seem to fall behind. */
static void update_skew(kn_rollback *rb)
{
    for (int s = 0; s < KN_SLOTS; s++) {
        if (s == rb->cfg.local_slot || !is_live(rb, s) || !(rb->heard_mask >> s & 1))
            continue;
        if (++rb->silent[s] > SKEW_SILENT)
            continue;
        int ours = (int)(rb->next[rb->cfg.local_slot] - rb->next[s]);
        int theirs = rb->cfg.pace == KN_PACE_FIELD ? rb->peer_field[s] : rb->peer_ahead[s];
        int32_t sample = (ours - theirs) * (SKEW_ONE / 2);
        rb->skew[s] += (sample - rb->skew[s]) / SKEW_SMOOTH;
        int32_t age = (ours + theirs) * (SKEW_ONE / 2);
        rb->delay[s] += (age - rb->delay[s]) / SKEW_SMOOTH;
    }
}

/* How far to run ahead of a peer on purpose, frames * SKEW_ONE. A correction goes
 * back as many frames as the network delay plus our lead. If one console can go
 * back less far than the other, the other runs ahead by half the difference, but
 * by no more than the delay: with that lead its inputs arrive just in time and
 * the slower one has nothing left to correct. 0 between equal consoles. Both sides work
 * with the limits in peer_rollback, our own among them, so that their plans match. */
static int32_t planned_lead(const kn_rollback *rb, int s)
{
    int me = rb->cfg.local_slot;
    int32_t half = (rb->cfg.peer_rollback[me] - rb->cfg.peer_rollback[s]) * (SKEW_ONE / 2);
    int32_t most = rb->delay[s] > 0 ? rb->delay[s] : 0;
    /* Whoever runs ahead goes back by the delay plus its lead: no further than its own limit allows,
     * or it would wait instead of the other correcting. Both sides know that limit. */
    int big = half > 0 ? rb->cfg.peer_rollback[me] : rb->cfg.peer_rollback[s];
    int32_t room = big * SKEW_ONE - LEAD_MARGIN - most;
    int32_t least = (half > 0 ? half : -half) / 2; /* never less than half the planned lead: the weaker one still needs it */
    if (room < least)
        room = least;
    if (most > room)
        most = room;
    return half > most ? most : half < -most ? -most : half;
}

int32_t kn_rb_pace_ppm(const kn_rollback *rb)
{
    int64_t sum = 0;
    int peers = 0;
    uint32_t newest = 0;
    if (rb->cfg.pace == KN_PACE_OFF)
        return 0;
    for (int s = 0; s < KN_SLOTS; s++) {
        if (s == rb->cfg.local_slot || !is_live(rb, s) || !(rb->heard_mask >> s & 1))
            continue;
        if (rb->cfg.pace == KN_PACE_FIELD) {    /* furthest-ahead peer only */
            if (peers == 0 || rb->next[s] > newest) {
                newest = rb->next[s];
                sum = rb->skew[s];
            }
            peers = 1;
        } else {
            sum += rb->skew[s] - planned_lead(rb, s);
            peers++;
        }
    }
    if (!peers)
        return 0;
    int64_t ppm = sum * PACE_PER_FRAME / (peers * (int64_t)SKEW_ONE);
    if (ppm > PACE_LIMIT)
        ppm = PACE_LIMIT;
    if (ppm < -PACE_LIMIT)
        ppm = -PACE_LIMIT;
    return (int32_t)ppm;
}

/* ---- one tick ---- */

/* First local frame some live peer still lacks. */
static uint32_t first_unacked(const kn_rollback *rb)
{
    uint32_t mine = rb->next[rb->cfg.local_slot], first = mine;
    int alone = 1;
    for (int s = 0; s < KN_SLOTS; s++) {
        if (s == rb->cfg.local_slot || !is_live(rb, s))
            continue;
        alone = 0;
        if (rb->peer_ack[s] < first)
            first = rb->peer_ack[s];
    }
    /* Nobody left to ack: overlap a little so the server sees no gap. */
    if (alone)
        first = mine > 8 ? mine - 8 : 0;
    return first;
}

int kn_rb_must_wait(const kn_rollback *rb)
{
    return rb->frame - compute_confirmed(rb) >= rb->cfg.max_rollback ||
           rb->next[rb->cfg.local_slot] - first_unacked(rb) >= KN_MAX_KEYS;
}

int kn_rb_begin(kn_rollback *rb, const uint16_t *keys)
{
    int me = rb->cfg.local_slot;
    rb->will_advance = 0;
    if (keys) {
        if (kn_rb_must_wait(rb)) {
            rb->stats.stalls++;
        } else {
            rb->input[me][AT(rb->frame)] = *keys & KN_KEYS_VALID;
            rb->next[me] = rb->frame + 1;
            rb->will_advance = 1;
        }
    }
    if (rb->cfg.trace && !rb->will_advance) {
        kn_trace ev = { 0 };
        trace(rb, &ev, keys ? KN_TR_STALL : KN_TR_HOLD, rb->frame);
    }
    update_skew(rb);
    return rb->will_advance;
}

int kn_rb_fill_input(kn_rollback *rb, kn_input_msg *out)
{
    int me = rb->cfg.local_slot;
    uint32_t mine = rb->next[me], first = first_unacked(rb), ahead = 0;
    int heard = 0;
    if (mine == 0)
        return 0;
    if (first == mine)
        first = mine - 1;       /* an INPUT needs one frame; it still carries acks */

    memset(out, 0, sizeof *out);
    out->first_frame = first;
    out->count = (uint8_t)(mine - first);
    for (uint32_t f = first; f < mine; f++)
        out->keys[f - first] = rb->input[me][AT(f)];
    for (int s = 0; s < KN_SLOTS; s++) {
        if (s != me && is_live(rb, s)) {        /* own, empty and dropped slots stay 0 */
            out->ack[s] = rb->next[s];
            heard = 1;
            if (rb->next[s] > ahead)
                ahead = rb->next[s];
        }
    }
    int adv = heard ? (int)(mine - ahead) : 0;
    out->advantage = (int8_t)(adv > 127 ? 127 : adv < -128 ? -128 : adv);
    return 1;
}

int kn_rb_run(kn_rollback *rb)
{
    uint32_t replayed = rb->stats.replayed_frames, saves = rb->stats.saves;

    roll_back(rb);
    rb->confirmed = compute_confirmed(rb);
    make_checksums(rb);         /* before a new snapshot can reuse the slot */

    int advanced = rb->will_advance;
    rb->will_advance = 0;
    if (advanced) {
        simulate(rb, rb->frame, 0);
        rb->frame++;
        rb->stats.frames++;
        rb->confirmed = compute_confirmed(rb);
    }

    uint32_t advances = rb->stats.replayed_frames - replayed + (uint32_t)advanced;
    if (advances > rb->stats.worst_advances)
        rb->stats.worst_advances = advances;
    if (rb->stats.saves - saves > rb->stats.worst_saves)
        rb->stats.worst_saves = rb->stats.saves - saves;
    return advanced;
}

/* ---- from the network ---- */

/* Adds one confirmed input in order and notes whether we had guessed wrong. */
static void confirm(kn_rollback *rb, int s, uint32_t f, uint16_t keys)
{
    rb->input[s][AT(f)] = keys;
    rb->next[s] = f + 1;
    if (rb->cfg.trace) {
        kn_trace ev = { .slot = (uint8_t)s, .keys = { keys } };
        trace(rb, &ev, KN_TR_REMOTE, f);
    }
    if (f < rb->frame && rb->used[s][AT(f)] != keys && f < rb->first_bad)
        rb->first_bad = f;
}

int kn_rb_remote_input(kn_rollback *rb, int s, const kn_input_msg *in)
{
    int me = rb->cfg.local_slot;
    if (s < 0 || s >= KN_SLOTS || s == me || !is_player(rb, s) || in->count > KN_MAX_KEYS)
        return -1;
    if (!is_live(rb, s))
        return 0;               /* late packet; DROP already gave us everything */
    if (in->first_frame > rb->next[s])
        return -1;
    uint32_t end = in->first_frame + in->count;
    for (uint32_t f = rb->next[s]; f < end; f++) {
        if (f >= rb->frame + KN_RB_HISTORY / 2)
            return -1;
        confirm(rb, s, f, in->keys[f - in->first_frame] & KN_KEYS_VALID);
    }

    uint32_t ack = in->ack[me];
    if (ack > rb->next[me])
        ack = rb->next[me];             /* nobody can hold what we have not sent */
    if (ack > rb->peer_ack[s])
        rb->peer_ack[s] = ack;
    if (end >= rb->peer_newest[s]) {
        int ahead = (int)(end - ack);   /* both are near our own frame here */
        rb->peer_newest[s] = end;
        rb->peer_ahead[s] = ahead > 127 ? 127 : ahead < -128 ? -128 : ahead;
        rb->peer_field[s] = in->advantage;
        rb->heard_mask |= (uint8_t)(1u << s);
        rb->silent[s] = 0;
    }
    return 0;
}

int kn_rb_drop(kn_rollback *rb, const kn_drop_msg *d)
{
    int s = d->slot;
    if (s >= KN_SLOTS || s == rb->cfg.local_slot || !is_player(rb, s) || d->count > KN_MAX_KEYS)
        return -1;
    if (!is_live(rb, s))
        return d->cpu_frame == rb->cpu_from[s] ? 0 : -1;
    if (rb->next[s] > d->cpu_frame || d->first_frame > rb->next[s] ||
        d->cpu_frame - d->first_frame != d->count ||
        d->cpu_frame > rb->frame + KN_RB_HISTORY / 2)
        return -1;
    for (uint32_t f = rb->next[s]; f < d->cpu_frame; f++)
        confirm(rb, s, f, d->keys[f - d->first_frame] & KN_KEYS_VALID);
    rb->cpu_from[s] = d->cpu_frame;
    rb->live_mask &= (uint8_t)~(1u << s);
    if (rb->cfg.trace) {
        kn_trace ev = { .slot = (uint8_t)s };
        trace(rb, &ev, KN_TR_CPU_SWITCH, d->cpu_frame);
    }
    /* Frames from cpu_frame on ran with this slot as a person: redo them even
     * if the guessed buttons were 0, because the CPU flag itself was wrong. */
    if (d->cpu_frame < rb->frame && d->cpu_frame < rb->first_bad)
        rb->first_bad = d->cpu_frame;
    return 0;
}

/* ---- queries ---- */

uint32_t kn_rb_frame(const kn_rollback *rb) { return rb->frame; }
uint32_t kn_rb_confirmed_frame(const kn_rollback *rb) { return rb->confirmed; }
uint32_t kn_rb_last_depth(const kn_rollback *rb) { return rb->last_depth; }

uint32_t kn_rb_pending(const kn_rollback *rb)
{
    return rb->first_bad < rb->frame ? rb->frame - snapshot_before(rb, rb->first_bad) : 0;
}

int kn_rb_confirmed_snapshot(const kn_rollback *rb, uint32_t *frame)
{
    uint32_t f = snapshot_before(rb, rb->confirmed);
    if (f == NONE)
        return -1;
    if (frame)
        *frame = f;
    return (int)(f % (uint32_t)rb->slots);
}

int kn_rb_pop_checksum(kn_rollback *rb, uint32_t *frame, uint64_t *hash)
{
    if (!rb->check_count)
        return 0;
    *frame = rb->checks[rb->check_head].frame;
    *hash = rb->checks[rb->check_head].hash;
    rb->check_head = (rb->check_head + 1) % KN_RB_CHECK_QUEUE;
    rb->check_count--;
    return 1;
}

/* ---- replaying a trace ---- */

int kn_rb_replay_event(kn_rollback *rb, const kn_trace *ev)
{
    int me = rb->cfg.local_slot, s = ev->slot;
    if (ev->local_frame != rb->frame)
        return -1;
    switch (ev->type) {
    case KN_TR_REMOTE:
        if (s >= KN_SLOTS || s == me || !is_live(rb, s) || ev->frame != rb->next[s] ||
            ev->frame >= rb->frame + KN_RB_HISTORY / 2)
            return -1;
        confirm(rb, s, ev->frame, ev->keys[0] & KN_KEYS_VALID);
        rb->peer_ack[s] = rb->next[me];     /* acks are not recorded; they only limit resending */
        return 0;
    case KN_TR_CPU_SWITCH: {
        kn_drop_msg d = { .slot = ev->slot, .cpu_frame = ev->frame, .first_frame = ev->frame };
        return kn_rb_drop(rb, &d);
    }
    case KN_TR_STALL:
    case KN_TR_HOLD:
        if (kn_rb_begin(rb, ev->type == KN_TR_STALL ? ev->keys : NULL) != 0)
            return -1;
        kn_rb_run(rb);
        return 0;
    case KN_TR_FRAME:
        if (kn_rb_begin(rb, &ev->keys[me]) != 1)
            return -1;
        kn_rb_run(rb);
        return 0;
    default:
        return 0;
    }
}

/* ---- offline sync test ---- */

int kn_rb_sync_test_tick(kn_rollback *rb, const uint16_t keys[KN_SLOTS])
{
    const kn_rb_callbacks *cb = &rb->cfg.cb;
    uint32_t n = rb->cfg.sync_test, slots = (uint32_t)rb->slots;
    uint16_t in[KN_SLOTS];
    uint8_t cpu = (uint8_t)(~rb->cfg.player_mask & 15);
    int bad = 0;
    if (!n)
        return -1;
    if (rb->frame == 0) {
        take_snapshot(rb, 0);
        rb->sync_hash[0] = cb->checksum(cb->user, 0);
        rb->stats.checksums++;
    }
    for (int s = 0; s < KN_SLOTS; s++) {
        in[s] = is_player(rb, s) ? keys[s] & KN_KEYS_VALID : 0;
        rb->input[s][AT(rb->frame)] = in[s];
    }
    cb->advance(cb->user, in, cpu, 0);
    rb->frame++;
    rb->stats.frames++;
    /* Hash the live result first, so a live/replay difference is caught too. */
    take_snapshot(rb, rb->frame);
    rb->sync_hash[rb->frame % slots] = cb->checksum(cb->user, (int)(rb->frame % slots));
    rb->stats.checksums++;

    if (rb->frame >= n) {
        uint32_t from = rb->frame - n;
        cb->load(cb->user, (int)(from % slots));
        rb->stats.loads++;
        rb->stats.rollbacks++;
        for (uint32_t f = from; f < rb->frame; f++) {
            for (int s = 0; s < KN_SLOTS; s++)
                in[s] = rb->input[s][AT(f)];
            cb->advance(cb->user, in, cpu, 1);
            rb->stats.replayed_frames++;
            take_snapshot(rb, f + 1);
            uint64_t h = cb->checksum(cb->user, (int)((f + 1) % slots));
            rb->stats.checksums++;
            if (h != rb->sync_hash[(f + 1) % slots]) {
                if (!rb->stats.sync_mismatches++)
                    rb->stats.sync_first_mismatch = f + 1;
                bad = 1;
            }
        }
        if (n > rb->stats.max_depth)
            rb->stats.max_depth = n;
    }
    rb->confirmed = rb->frame;
    return bad ? -1 : 0;
}
