/* The calls of one frame, for cost.py: compiled for the 3DS with the library's own flags. */
#include "../diag_int.h"

static uint32_t words[65536];
uint32_t link_sending, link_status, writer_online, writer_playing;
static uint64_t now;
uint64_t port_time(void) { return now += 2681; }
void port_thread_enter(struct thread_slot *s) { (void)s; }
void port_sleep_ms(uint32_t ms) { (void)ms; }
int port_default_screen(int which, uint16_t *dst) { (void)which; (void)dst; return 0; }
void *memset(void *d, int c, size_t n) { uint8_t *p = d; while (n--) *p++ = (uint8_t)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { uint8_t *p = d; const uint8_t *q = s; while (n--) *p++ = *q++; return d; }

void setup(void)
{
    G.slot[0].ring.buf = words;
    G.slot[0].ring.size = 65536;
    G.on = 1;
    diag_frame_begin(0);
    diag_frame_end();
}

static const enum diag_timer parts[] = { DIAG_T_SIM, DIAG_T_DRAW, DIAG_T_MIX, DIAG_T_NET, DIAG_T_PRESENT, DIAG_T_IDLE };

static void common(uint32_t f, int peers, int rolled)
{
    uint16_t k[4] = { 1, 2, 3, 4 };
    diag_frame_begin(f);
    for (int s = 1; s <= peers; s++) diag_remote_input(f, (uint8_t)s, f - 3, 5);
    if (rolled) {
        diag_step(DIAG_S_ROLLBACK, f, f - (uint32_t)rolled, rolled);
        diag_timer_start(DIAG_T_RESTORE); diag_timer_stop(DIAG_T_RESTORE);
        diag_timer_start(DIAG_T_REPLAY);
        for (int i = 0; i < rolled; i++) { diag_timer_start(DIAG_T_SNAPSHOT); diag_timer_stop(DIAG_T_SNAPSHOT); }
        diag_timer_stop(DIAG_T_REPLAY);
        diag_count(DIAG_C_ROLLBACK_DEPTH, rolled);
        diag_count(DIAG_C_REPLAYED, rolled);
    }
    diag_input(f, k, 0);
    for (unsigned i = 0; i < sizeof parts / sizeof *parts; i++) { diag_timer_start(parts[i]); diag_timer_stop(parts[i]); }
    diag_count(DIAG_C_AUDIO_FILL, 800);
    diag_count(DIAG_C_OBJECTS, 40);
    if (peers) {
        diag_count(DIAG_C_PACING_US, 1); diag_count(DIAG_C_PKT_IN, peers); diag_count(DIAG_C_PKT_OUT, 1);
        diag_count(DIAG_C_RTT_MS, 90);
    }
}

void frame_offline(void) { common(1, 0, 0); diag_frame_end(); }
void frame_online(void) { common(2, 1, 3); diag_frame_end(); }
void frame_worst(void)      /* 4 players, 12 replays with a snapshot each, hash and events */
{
    static const uint32_t regions[12];
    common(3, 3, 12);
    diag_hash(3, 1, regions, 12);
    diag_event(DIAG_E_ROOM, 0, 1, 0);
    diag_event(DIAG_E_STUB, 0, 1, "x");
    diag_frame_end();
}
void one_event(void) { diag_event(DIAG_E_ROOM, 0, 1, 0); }
void one_timer(void) { diag_timer_start(DIAG_T_SIM); diag_timer_stop(DIAG_T_SIM); }
void one_count(void) { diag_count(DIAG_C_OBJECTS, 1); }
uint32_t written(void) { return G.slot[0].ring.head; }
