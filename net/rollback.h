/* Game-agnostic rollback session. No sockets, clocks or allocation.
 *
 * Vocabulary
 *   Frame f takes the state "at f" to the state "at f+1".
 *   kn_rb_frame() = F  : the next frame to simulate; the live state is "at F".
 *   confirmed frame C  : every input below C is final, so the state "at C" is
 *                        final on every console. C <= F.
 *
 * Per displayed frame:   kn_rb_begin(keys)  -> records the local input for F
 *                        kn_rb_fill_input() -> send it now, before the slow part
 *                        kn_rb_run()        -> roll back, replay, then run F
 * The local input always goes into frame F itself: there is no input delay.
 *
 * Only frames simulated with a guessed input are saved, plus every 60th frame:
 * a frame whose inputs were all known can never be a rollback target. Of the
 * guessed ones, every K-th is enough (K = save_interval). A correction then
 * starts up to K-1 frames early, which pays off when a save costs more than a
 * frame without picture and sound.
 *
 * Consoles may have different limits. The one that can go back further then runs
 * ahead of the other (kn_rb_pace_ppm), so that the slower one gets inputs in time
 * and rarely has to correct anything. Nobody's own input waits for that.
 *
 * Most calls in one kn_rb_run(), R = max_rollback = 12:
 *                         load  replay    save       new frame  checksum
 *   nothing predicted      0     0         0 (1)      1          0 (1)
 *   predicted, all right   0     0         1          1          0 (1)
 *   deepest correction     1     R+K-1     see below  1          0 (1)
 *   the same when stalled  1     R+K-1     one less   0          0 (1)
 *                                          at most
 * (1) = on one frame in 60, for the desync check.
 *
 *   deepest correction   K = 1   K = 2   K = 3   K = 4
 *     replays              12      13      14      15
 *     saves                12       6       4       3
 *     slots                12      13      14      15
 * With K > 2 one more save is possible, but only if guessing began off the
 * multiples of K and the next multiple has run again with known inputs since.
 *
 * The calls of the deepest correction with the defaults, R = 12 and K = 3, in
 * order. This is what a speed test should time:
 *     load(slot A)
 *     3 x  advance(is_replay = 1)
 *     3 x  { save(next slot), 3 x advance(is_replay = 1) }
 *     save(next slot), 2 x advance(is_replay = 1)
 *     checksum(slot)                    in one tick of 60
 *     advance(is_replay = 0)            the new frame, with picture and sound
 * That is 1 load, 14 replays, 4 saves and the new frame. The 14 slots are used
 * in turn: a save goes 3 slots after the one before, modulo 14. A game that
 * hashes the live state while saving does so in one of these saves when it is
 * for a 60th frame, at most once per tick.
 * In general: load, K replays, then a save before every K-th frame up to the
 * new one. With K = 1: load, replay, 11 x { save, replay }, save, new frame.
 */
#ifndef KN_ROLLBACK_H
#define KN_ROLLBACK_H

#include "proto.h"

enum {
    KN_RB_DEFAULT_ROLLBACK = 12,
    KN_RB_MAX_ROLLBACK = KN_MAX_ROLLBACK,   /* keeps unacked inputs below 64 */
    KN_RB_DEFAULT_INTERVAL = 3,
    KN_RB_MAX_INTERVAL = 8,
    KN_RB_MAX_SLOTS = 32,
    KN_RB_HISTORY = 256,
    KN_RB_CHECK_INTERVAL = 60,
    KN_RB_CHECK_QUEUE = 8
};

typedef struct {
    void (*save)(void *user, int slot);
    void (*load)(void *user, int slot);
    /* Run one frame. A slot whose cpu_mask bit is set gets inputs[slot] = 0 and
     * must be driven by the game. is_replay: no drawing, no audio output. */
    void (*advance)(void *user, const uint16_t inputs[KN_SLOTS], uint8_t cpu_mask, int is_replay);
    uint64_t (*checksum)(void *user, int slot);
    void *user;
} kn_rb_callbacks;

/* Optional trace for diagnostics. Unset, each event costs one branch. Called on
 * the game thread in the exact order things happened. Feeding REMOTE,
 * CPU_SWITCH, STALL, HOLD and FRAME events back in that order (see
 * kn_rb_replay_event) repeats the session exactly, rollbacks included. */
typedef enum {
    KN_TR_REMOTE,       /* a new input arrived: slot, frame, keys[0] */
    KN_TR_CPU_SWITCH,   /* slot is CPU-controlled from frame on */
    KN_TR_STALL,        /* this tick could not advance */
    KN_TR_HOLD,         /* the caller held this tick */
    KN_TR_ROLLBACK,     /* loaded the state at frame, replays value frames */
    KN_TR_HASH,         /* confirmed checksum: hash after frame has run (59, 119, ...) */
    KN_TR_FRAME,        /* first run of frame: keys[] as used, cpu_mask, value = pace ppm */
    KN_TR_DESYNC        /* the server reports different hashes: frame, cpu_mask = slots compared */
} kn_trace_type;

typedef struct {
    kn_trace_type type;
    uint32_t local_frame;       /* next frame to simulate when this happened */
    uint32_t frame;
    uint64_t hash;
    int32_t value;
    uint16_t keys[KN_SLOTS];
    uint8_t slot, cpu_mask;
} kn_trace;

typedef void (*kn_trace_fn)(void *user, const kn_trace *ev);

typedef enum {
    /* Compares how far each side is ahead of the other, pair by pair, using
     * the ack fields. Correct when players are at different distances. */
    KN_PACE_PAIRWISE = 0,
    /* Uses only the packet's advantage field. Same result for 2 players, but
     * biased for 3 or 4 players at unequal distances. */
    KN_PACE_FIELD,
    KN_PACE_OFF
} kn_pace_mode;

typedef struct {
    uint8_t local_slot, player_mask;    /* slots not in player_mask are CPU from frame 0 */
    uint8_t max_rollback;               /* 0 = default 12 */
    uint8_t peer_rollback[KN_SLOTS];    /* everybody's limit as told to all, also ours, 0 = max_rollback. Only for pacing */
    uint8_t save_interval;              /* K, 0 = default 3. Players may use different values */
    uint8_t sync_test;                  /* N > 0: offline sync test, see kn_rb_sync_test_tick */
    kn_pace_mode pace;
    kn_rb_callbacks cb;
    kn_trace_fn trace;                  /* optional */
    void *trace_user;
} kn_rb_config;

typedef struct {
    uint32_t frames;            /* frames simulated for the first time */
    uint32_t stalls;            /* ticks that could not advance */
    uint32_t rollbacks, replayed_frames, max_depth;     /* up to max_rollback + save_interval - 1 */
    uint32_t saves, loads, checksums;
    uint32_t worst_advances, worst_saves;   /* in a single kn_rb_run */
    uint32_t sync_mismatches, sync_first_mismatch;
} kn_rb_stats;

typedef struct {
    kn_rb_config cfg;
    kn_rb_stats stats;
    int slots;
    uint32_t frame, confirmed;
    int will_advance;
    uint32_t first_bad;                     /* earliest wrongly simulated frame, or NONE */
    uint32_t last_depth;

    uint8_t live_mask;                      /* players not dropped, including us */
    uint32_t cpu_from[KN_SLOTS];            /* first CPU frame of a dropped slot */
    uint32_t next[KN_SLOTS];                /* one past the newest input held */
    uint32_t peer_ack[KN_SLOTS];            /* what each peer holds of ours */
    uint16_t input[KN_SLOTS][KN_RB_HISTORY];
    uint16_t used[KN_SLOTS][KN_RB_HISTORY]; /* what the simulation was given */

    uint32_t snap_frame[KN_RB_MAX_SLOTS];

    uint32_t next_check;
    struct { uint32_t frame; uint64_t hash; } checks[KN_RB_CHECK_QUEUE];
    unsigned check_head, check_count;

    uint8_t heard_mask;
    uint32_t silent[KN_SLOTS];          /* ticks since the peer was last heard */
    uint32_t peer_newest[KN_SLOTS];
    int peer_ahead[KN_SLOTS];               /* the peer's lead over us as it saw it */
    int peer_field[KN_SLOTS];               /* the packet's advantage field */
    int32_t skew[KN_SLOTS];                 /* smoothed lead over the peer, frames * 4096 */
    int32_t delay[KN_SLOTS];                /* smoothed age of its newest input, without the lead, same unit */

    uint64_t sync_hash[KN_RB_MAX_SLOTS];
} kn_rollback;

/* Snapshot slots the game must provide: max_rollback + save_interval - 1. */
int kn_rb_slots_needed(const kn_rb_config *cfg);

/* The live game state must be "at frame 0". Returns 0, or -1 for a bad config. */
int kn_rb_init(kn_rollback *rb, const kn_rb_config *cfg);

/* Records the local input for this frame. Returns 1 if kn_rb_run will advance,
 * 0 if stalled at the rollback limit (the input is not consumed; read the
 * buttons again next time). keys = NULL holds on purpose, without counting a
 * stall: corrections are still applied but no new frame runs. */
int kn_rb_begin(kn_rollback *rb, const uint16_t *keys);

/* Builds the INPUT body for this tick (all but game_id). Returns 0 if there is
 * nothing to send yet. Call on every tick, also when stalled or holding. */
int kn_rb_fill_input(kn_rollback *rb, kn_input_msg *out);

/* Applies corrections, then advances if kn_rb_begin returned 1. Returns that. */
int kn_rb_run(kn_rollback *rb);

/* A peer's INPUT. Out-of-order, repeated and stale packets are fine.
 * Returns -1 if it was unusable (unknown slot, gap, absurd range). */
int kn_rb_remote_input(kn_rollback *rb, int slot, const kn_input_msg *in);

/* The server's DROP: slot is CPU-controlled from cpu_frame, which may be in
 * the past. Returns 0 (also when repeated), or -1 if it contradicts what we
 * hold, which means the session cannot continue in sync. */
int kn_rb_drop(kn_rollback *rb, const kn_drop_msg *d);

uint32_t kn_rb_frame(const kn_rollback *rb);

/* Write cartridge saves only from state at or before this frame. */
uint32_t kn_rb_confirmed_frame(const kn_rollback *rb);

/* Newest snapshot slot holding confirmed state, and its frame; -1 if none.
 * When kn_rb_confirmed_frame() == kn_rb_frame(), the live state is confirmed. */
int kn_rb_confirmed_snapshot(const kn_rollback *rb, uint32_t *frame);

/* Next checksum to send, oldest first: the state after *frame has run, for
 * frames 59, 119, 179 and so on. Returns 0 when there is none. */
int kn_rb_pop_checksum(kn_rollback *rb, uint32_t *frame, uint64_t *hash);

/* Suggested change of the time per frame, in parts per million, within
 * +-30000. Positive: we are further ahead than planned, run slower. Advice only. A caller locked to
 * the display can add this up and hold one frame each time it reaches 1000000.
 * Ignoring negative values is fine: players ahead slow down to meet the rest. */
int32_t kn_rb_pace_ppm(const kn_rollback *rb);

/* 1 if kn_rb_begin with keys would not advance now: the others' inputs are max_rollback frames
 * behind, or our own are not acknowledged. Changes nothing, counts nothing. */
int kn_rb_must_wait(const kn_rollback *rb);

/* Replays done by the last kn_rb_run; 0 if it did not roll back. */
uint32_t kn_rb_last_depth(const kn_rollback *rb);

/* Replays the next kn_rb_run will do, given what has arrived so far. Exact as
 * long as nothing more arrives: ask before deciding what to draw. */
uint32_t kn_rb_pending(const kn_rollback *rb);

/* Replays a recorded trace on a fresh session: call for every event in order.
 * Events that are results (ROLLBACK, HASH, DESYNC) are skipped; compare them
 * with what this session's own trace reports. Returns 0, or -1 if the event
 * does not fit, which means the recording or the game differs. */
int kn_rb_replay_event(kn_rollback *rb, const kn_trace *ev);

/* Offline test (cfg.sync_test = N, 1..24, needs N+1 slots): runs one frame with
 * the given inputs for all players, goes back N frames, replays them and
 * compares every checksum. Returns 0, or -1 on a mismatch. Costs N+1 advances,
 * N+1 saves, N+1 checksums and 1 load per call. */
int kn_rb_sync_test_tick(kn_rollback *rb, const uint16_t keys[KN_SLOTS]);

#endif
