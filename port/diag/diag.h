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
    DIAG_C_PKT_LOST, DIAG_C_RTT_MS, DIAG_C_OBJECTS, DIAG_C_COUNT };
enum diag_event { DIAG_E_APP_STATE, DIAG_E_LOBBY, DIAG_E_ROOM, DIAG_E_DEATH, DIAG_E_BOSS,
    DIAG_E_SAVE, DIAG_E_STUB, DIAG_E_BAD_DMA, DIAG_E_ASSERT, DIAG_E_HOME, DIAG_E_SLEEP,
    DIAG_E_WIFI, DIAG_E_DESYNC, DIAG_E_CPU_SWITCH, DIAG_E_REPORT, DIAG_E_NOTE, DIAG_E_COUNT };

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
#ifdef __cplusplus
}
#endif
#endif
