/* Diagnostics: see docs/DIAGNOSTICS.md. Safe to call from any thread; never blocks. */
#ifndef KATAM_DIAG_H
#define KATAM_DIAG_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum diag_timer { DIAG_T_FRAME, DIAG_T_SIM, DIAG_T_REPLAY, DIAG_T_SNAPSHOT, DIAG_T_RESTORE,
    DIAG_T_DRAW, DIAG_T_MIX, DIAG_T_PRESENT, DIAG_T_NET, DIAG_T_IDLE, DIAG_T_COUNT };
enum diag_counter { DIAG_C_ROLLBACK_DEPTH, DIAG_C_REPLAYED, DIAG_C_STALL, DIAG_C_PACING_US,
    DIAG_C_AUDIO_FILL, DIAG_C_AUDIO_UNDERRUN, DIAG_C_PKT_IN, DIAG_C_PKT_OUT, DIAG_C_PKT_LATE,
    DIAG_C_PKT_LOST, DIAG_C_RTT_MS, DIAG_C_OBJECTS,
    DIAG_C_WAITS_FOR, DIAG_C_UNCONFIRMED, DIAG_C_DELAY_MS, DIAG_C_SEND_EVERY, DIAG_C_LEFT_OUT, DIAG_C_NET_ERRORS, DIAG_C_COUNT };
enum diag_event { DIAG_E_APP_STATE, DIAG_E_LOBBY, DIAG_E_ROOM, DIAG_E_DEATH, DIAG_E_BOSS,
    DIAG_E_SAVE, DIAG_E_STUB, DIAG_E_BAD_DMA, DIAG_E_ASSERT, DIAG_E_HOME, DIAG_E_SLEEP,
    DIAG_E_WIFI, DIAG_E_DESYNC, DIAG_E_CPU_SWITCH, DIAG_E_REPORT, DIAG_E_NOTE, DIAG_E_COUNT };

#ifndef DIAG_DISABLED   /* -DDIAG_DISABLED turns every call into an empty inline (diag_off.h) */

/* Game thread, once per displayed frame. */
void diag_frame_begin(uint32_t frame);
void diag_frame_end(void);
/* Nestable per timer; time adds up within a frame. */
void diag_timer_start(enum diag_timer t);
void diag_timer_stop(enum diag_timer t);
void diag_count(enum diag_counter c, int32_t value);

/* Replay stream. Call input for each first-run frame, remote when a peer's input is delivered. */
void diag_input(uint32_t frame, const uint16_t keys[4], uint8_t cpu_mask);
void diag_remote_input(uint32_t local_frame, uint8_t slot, uint32_t frame, uint16_t keys);
void diag_hash(uint32_t frame, uint64_t total, const uint32_t *regions, int region_count);

/* text must be a string literal: only its address is stored. */
void diag_event(enum diag_event e, int32_t a, int32_t b, const char *text);
/* Ask for a problem bundle; returns at once. */
void diag_report(const char *reason);

#endif /* !DIAG_DISABLED */

/* ------------------------------------------------------------------------------------------
 * Additions. What the arguments mean, precisely:
 *
 *  - Every function may be called before diag_init or after diag_shutdown; it does nothing.
 *  - Counters. Added up within a frame: REPLAYED, STALL, AUDIO_UNDERRUN, PKT_*, LEFT_OUT, NET_ERRORS.
 *    Largest of the frame: ROLLBACK_DEPTH. Smallest: AUDIO_FILL. Last value: PACING_US, RTT_MS, OBJECTS,
 *    WAITS_FOR, UNCONFIRMED, DELAY_MS, SEND_EVERY.
 *  - Online game, as in kn_link_info (net/session.h). WAITS_FOR: slot whose inputs are the oldest, -1 nobody.
 *    UNCONFIRMED: own inputs that some player has not confirmed. DELAY_MS: last round trip to the server, -1
 *    unknown. SEND_EVERY: 1, more while the own link is slow. LEFT_OUT: INPUT packets not sent. NET_ERRORS:
 *    failed calls of the socket.
 *  - Timers and counters used on another thread (mixer, network) join the next displayed frame.
 *  - DIAG_T_FRAME is measured by diag_frame_begin/end themselves; no need to start it. Time spent
 *    waiting for the display belongs in DIAG_T_IDLE, or every frame looks full.
 *  - diag_hash: the state BEFORE frame `frame` runs, as in net/rollback.h, confirmed frames only.
 *    Send one for frame 0 too: it proves that a replay started from the same state.
 *  - Event arguments:  ROOM slot, room.  DEATH slot, 0.  BOSS boss, phase.  CPU_SWITCH slot, first
 *    CPU frame.  DESYNC frame, slots compared.  STUB/BAD_DMA/ASSERT value or address, line.
 *    WIFI bars before (-1 = at the start), bars now (0 = lost).  HOME/SLEEP 1 = entered 0 = back.
 *  - diag_report copies `reason` (63 bytes), so it need not be a literal. No names or addresses.
 */

/* What the rollback session did, in order. net/ users: see diag_net_trace.h. */
enum diag_step { DIAG_S_STALL, DIAG_S_HOLD, DIAG_S_ROLLBACK, DIAG_S_CPU };

/* All of these are optional; NULL members are skipped. Called on the game thread inside
 * diag_frame_end, one per frame, only after a report was asked for. After a crash or hang they are
 * called once from the writer thread, when everything else is already on the card. */
struct diag_supplier {
    void *user;
    uint32_t state_capacity;    /* bytes to set aside for state() */
    /* Copy the simulation state (the newest snapshot is ideal). Returns bytes, 0 = none. */
    uint32_t (*state)(void *user, void *dst, uint32_t capacity, uint32_t *frame);
    /* which: 0 top 400x240, 1 bottom 320x240. RGB565, rows from the top. Returns 1 if filled.
     * NULL on the 3DS = read the gfx framebuffers. */
    int (*screen)(void *user, int which, uint16_t *dst);
};

struct diag_config {            /* everything is copied; zero or NULL = default */
    const char *dir;            /* folder for the files, created if missing */
    const uint8_t *build_hash;  /* 16 bytes */
    const char *git_commit;
    const char *settings;       /* "key=value" lines; no personal data */
    const struct diag_supplier *supplier;
    uint32_t total_limit;       /* bytes on the card for all logs together, default 64 MB */
    uint32_t slow_frame_us;     /* work above this is a slow frame, default 16700 */
    uint32_t dev_link;          /* 0 = link code never runs. The user still has to switch the link on */
    int32_t core;               /* 3DS core of the writer: 1..3, or 0 = try 2, then 1, then 0 */
    /* Sees every diag_event while diagnostics run, on the caller's thread, and one line from the
     * writer thread if the card is nearly full: for a log on the screen. Must be quick. */
    void (*on_event)(enum diag_event e, int32_t a, int32_t b, const char *text);
};

struct diag_session {
    const uint8_t *rom_sha1;    /* 20 bytes */
    const uint8_t *save;        /* the save the game starts from */
    uint32_t save_size;
    uint32_t seed, game_id;
    uint32_t player_mask, local_slot;
    uint32_t online;            /* 1: started with KatamStartSession; bundles wait until it ends */
    const char *const *regions; /* names for the diag_hash regions */
    uint32_t region_count;
    const char *settings;       /* more "key=value" lines */
};

enum { DIAG_REPORT_NONE, DIAG_REPORT_SAVING, DIAG_REPORT_SAVED, DIAG_REPORT_FAILED };
enum { DIAG_LINK_OFF, DIAG_LINK_UNPAIRED, DIAG_LINK_SEARCHING, DIAG_LINK_PAIRING, DIAG_LINK_CONNECTED,
    DIAG_LINK_REFUSED, DIAG_LINK_CONFIRM, DIAG_LINK_PAUSED };

#ifndef DIAG_DISABLED
/* Life cycle. Call these from the game thread, outside the frame loop. */
int diag_init(const struct diag_config *config);    /* 0 = running. Does not touch the card. */
/* The folder is looked through on another thread. 0 = not finished, 1 = done, -1 = it cannot be used, nothing
 * will be saved. What is recorded before that is kept in memory and written afterwards. */
int diag_ready(void);
void diag_session_start(const struct diag_session *session);
void diag_session_end(const char *reason);
void diag_shutdown(void);                           /* waits until everything is on the card */

/* 1 while no frames are expected (loading, waiting): the hang watchdog holds off. HOME and sleep do
 * the same by themselves. */
void diag_pause(int on);
/* If the frame loop runs code on a stack of its own (a coroutine): that memory, so that a hang report shows
 * the calls on it too. NULL, 0 = none. Call it after diag_init; the memory must stay valid. */
void diag_second_stack(const void *base, uint32_t size);
/* Optional: last call of a thread that used diag, so its ring can be reused. */
void diag_thread_done(void);
/* The app's free memory that only its own thread may ask for (linear memory, which has no lock), in KB; now and then. */
void diag_free_memory(uint32_t kb);
void diag_step(enum diag_step kind, uint32_t local_frame, uint32_t frame, int32_t value);

int diag_report_status(void);
int diag_last_run_failed(void);     /* 1: the previous run did not end cleanly; its log is kept. 0 until diag_ready */

/* Wireless link to tools/devlink.py on a computer in the same network. It finds the computer by itself. The first
 * time the status becomes CONFIRM: show diag_link_number() as six digits and pass on what the player says.
 * After that it connects without a question. Call start after socInit and stop before socExit; stop waits
 * for the thread, normally below 0.1 s. The other calls return at once. */
void diag_link_start(void);
void diag_link_stop(void);
/* Waits at most ms. 1: it has ended or was off. 0: still ending; the status is not OFF, start does nothing, and
 * a later stop finishes it. The network must stay up until then. */
int diag_link_stop_within(uint32_t ms);
int diag_link_status(void);
const char *diag_link_text(void);                   /* the status as one short sentence */
int32_t diag_link_number(void);                     /* 0..999999, or -1: nothing to confirm */
void diag_link_answer(int32_t number, int same);    /* the number that was on the screen; 1 = same on the computer */
void diag_link_forget(void);                        /* pair again */
void diag_link_online(int allowed);                 /* 0, the default: no traffic at all during an online game */
#else
#include "diag_off.h"
#endif

#ifdef __cplusplus
}
#endif
#endif
