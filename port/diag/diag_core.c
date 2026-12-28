/* The game's side: every call packs a few words and publishes them. No locks, no allocation, no
 * formatting, no system calls except the clock. */
#include <stdlib.h>
#include <string.h>
#include "diag_int.h"

struct globals diag_g;
static __thread struct thread_slot *tls;

int copy_text(char *dst, size_t cap, const char *src)
{
    size_t n = 0;
    if (src)
        while (n + 1 < cap && src[n]) { dst[n] = src[n]; n++; }
    dst[n] = 0;
    return (int)n;
}

/* ---- rings: one producer (the owning thread), one consumer (the writer) */

int ring_push(struct ring *r, const uint32_t *w, uint32_t n, uint32_t reserve, int essential)
{
    uint32_t h = r->head, mask = r->size - 1;
    if (r->size - (h - r->tail_seen) < n + reserve) {
        r->tail_seen = ALOAD(&r->tail);
        if (r->size - (h - r->tail_seen) < n + reserve) {
            RSTORE(&r->drops[essential], r->drops[essential] + 1);
            return 0;
        }
    }
    for (uint32_t i = 0; i < n; i++) r->buf[(h + i) & mask] = w[i];
    ASTORE(&r->head, h + n);
    return 1;
}

static struct thread_slot *claim(void)
{
    for (int i = 1; i < THREADS; i++)
        if (!RLOAD(&G.slot[i].owner) && acas(&G.slot[i].owner, 0, 1)) {
            tls = &G.slot[i];
            port_thread_enter(tls);
            return tls;
        }
    AADD(&G.misuse, 1);
    return 0;
}

struct thread_slot *diag_self(void) { return tls ? tls : claim(); }

/* Slot 0 belongs to the game thread. */
static struct thread_slot *frame_self(void)
{
    if (tls == &G.slot[0]) return tls;
    if (!acas(&G.slot[0].owner, 0, 1)) { AADD(&G.misuse, 1); return 0; }
    if (tls) ASTORE(&tls->owner, 0);
    tls = &G.slot[0];
    port_thread_enter(tls);
    return tls;
}

void diag_second_stack(const void *base, uint32_t size)
{
    RSTORE(&G.stack2_size, 0);
    RSTORE(&G.stack2, (uintptr_t)base + size);
    ASTORE(&G.stack2_size, size);
}

void diag_thread_done(void)
{
    if (!tls) return;
    memset(tls->depth, 0, sizeof tls->depth);
    RSTORE(&tls->active, 0);
    ASTORE(&tls->owner, 0);
    tls = 0;
}

void diag_free_memory(uint32_t kb) { RSTORE(&G.app_free_kb, kb); }

static inline uint32_t stamp(void) { return (uint32_t)(port_time() >> port_time_shift); }
#define HEAD(type, words, arg) ((uint32_t)(type) | (uint32_t)(words) << 8 | (uint32_t)(arg) << 16)

/* ---- frames */

void diag_frame_begin(uint32_t frame)
{
    if (!RLOAD(&G.on)) return;
    struct thread_slot *s = frame_self();
    if (!s) return;
    if (!s->has_last) { /* the first one of a session: what the menus and the loading took is not its time */
        memset(s->time, 0, sizeof s->time);
        for (int i = 0; i < DIAG_T_COUNT; i++) AXCHG(&G.ext_time[i], 0);
    }
    s->begun = (uint32_t)port_time();
    s->frame = frame;
    s->in_frame = 1;
    RSTORE(&s->stack_hint, (uintptr_t)__builtin_frame_address(0));
    RSTORE(&G.frame, frame);
    RSTORE(&G.beat, G.beat + 1);
}

static void capture_piece(uint32_t want)
{
    uint32_t len = 0;
    G.capture_frame = G.frame;
    if (want == 1) {
        if (G.supplier.state)
            len = G.supplier.state(G.supplier.user, G.staging, G.staging_cap, &G.capture_frame);
    } else {
        int which = (int)want - 2, ok;
        ok = G.supplier.screen ? G.supplier.screen(G.supplier.user, which, (uint16_t *)G.staging)
                               : port_default_screen(which, (uint16_t *)G.staging);
        len = ok ? (which ? 320 : 400) * 240 * 2 : 0;
    }
    G.capture_len = len <= G.staging_cap ? len : 0;
    ASTORE(&G.capture, want | 0x100);
}

/* Counters of which a frame keeps the last value. */
static int keeps_last(int c)
{
    return c == DIAG_C_PACING_US || c == DIAG_C_RTT_MS || c == DIAG_C_OBJECTS || c == DIAG_C_WAITS_FOR
        || c == DIAG_C_UNCONFIRMED || c == DIAG_C_DELAY_MS || c == DIAG_C_SEND_EVERY;
}

void diag_frame_end(void)
{
    struct thread_slot *s = tls;
    if (!RLOAD(&G.on) || s != &G.slot[0] || !s->in_frame) return;
    uint64_t t = port_time();
    uint32_t now = (uint32_t)t, w[4 + DIAG_T_COUNT + 1 + DIAG_C_COUNT];

    if (RLOAD(&G.ext_dirty) && AXCHG(&G.ext_dirty, 0)) {
        for (int i = 0; i < DIAG_T_COUNT; i++) s->time[i] += AXCHG(&G.ext_time[i], 0);
        uint32_t m = AXCHG(&G.ext_count_mask, 0);
        for (int i = 0; m; i++, m >>= 1)
            if (m & 1) {
                int gauge = keeps_last(i) || i == DIAG_C_AUDIO_FILL || i == DIAG_C_ROLLBACK_DEPTH;
                diag_count((enum diag_counter)i, gauge ? RLOAD(&G.ext_count[i]) : AXCHG(&G.ext_count[i], 0));
            }
    }
    s->time[DIAG_T_FRAME] = now - s->begun;
    w[0] = HEAD(R_FRAME, sizeof w / 4, 0);
    w[1] = (uint32_t)(t >> port_time_shift);
    w[2] = s->frame;
    w[3] = s->has_last ? s->begun - s->last_begin : 0;
    for (int i = 0; i < DIAG_T_COUNT; i++) { w[4 + i] = s->time[i]; s->time[i] = 0; }
    w[4 + DIAG_T_COUNT] = s->count_mask;
    for (int i = 0; i < DIAG_C_COUNT; i++) { w[5 + DIAG_T_COUNT + i] = (uint32_t)s->count[i]; s->count[i] = 0; }
    s->count_mask = 0;
    s->last_begin = s->begun;
    s->has_last = 1;
    s->in_frame = 0;
    ring_push(&s->ring, w, sizeof w / 4, 0, 0);

    uint32_t want = ALOAD(&G.capture);
    if (want && !(want & 0x300) && acas(&G.capture, want, want | 0x200)) capture_piece(want);
}

void diag_timer_start(enum diag_timer t)
{
    if (!RLOAD(&G.on) || (unsigned)t >= DIAG_T_COUNT || t == DIAG_T_FRAME) return;
    struct thread_slot *s = diag_self();
    if (!s || s->depth[t]++) return;
    RSTORE(&s->active, s->active | 1u << t);
    s->start[t] = (uint32_t)port_time();
}

void diag_timer_stop(enum diag_timer t)
{
    struct thread_slot *s = tls;
    if (!s || (unsigned)t >= DIAG_T_COUNT || !s->depth[t] || --s->depth[t]) return;
    uint32_t d = (uint32_t)port_time() - s->start[t];
    RSTORE(&s->active, s->active & ~(1u << t));
    if (s == &G.slot[0]) s->time[t] += d;
    else { AADD(&G.ext_time[t], d); ASTORE(&G.ext_dirty, 1); }
}

void diag_count(enum diag_counter c, int32_t v)
{
    if (!RLOAD(&G.on) || (unsigned)c >= DIAG_C_COUNT) return;
    struct thread_slot *s = diag_self();
    if (!s) return;
    int last = keeps_last(c);
    if (s != &G.slot[0]) {
        if (last || c == DIAG_C_AUDIO_FILL || c == DIAG_C_ROLLBACK_DEPTH) RSTORE(&G.ext_count[c], v);
        else AADD(&G.ext_count[c], v);
        __atomic_fetch_or(&G.ext_count_mask, 1u << c, __ATOMIC_ACQ_REL);
        ASTORE(&G.ext_dirty, 1);
        return;
    }
    int32_t *p = &s->count[c];
    if (!(s->count_mask & 1u << c) || last) *p = v;
    else if (c == DIAG_C_ROLLBACK_DEPTH) { if (v > *p) *p = v; }
    else if (c == DIAG_C_AUDIO_FILL) { if (v < *p) *p = v; }
    else *p += v;
    s->count_mask |= 1u << c;
}

/* ---- the replay stream */

static void push(uint32_t *w, uint32_t n, uint32_t type, uint32_t arg, int essential)
{
    struct thread_slot *s = diag_self();
    if (!s) return;
    w[0] = HEAD(type, n, arg);
    w[1] = stamp();
    /* Unimportant records may not use the last quarter, so a flood of them cannot push out inputs. */
    ring_push(&s->ring, w, n, essential ? 0 : s->ring.size / 4, essential);
}

void diag_input(uint32_t frame, const uint16_t keys[4], uint8_t cpu_mask)
{
    uint32_t w[5];
    if (!RLOAD(&G.on)) return;
    w[2] = frame;
    w[3] = keys[0] | (uint32_t)keys[1] << 16;
    w[4] = keys[2] | (uint32_t)keys[3] << 16;
    push(w, 5, R_INPUT, cpu_mask, 1);
}

void diag_remote_input(uint32_t local_frame, uint8_t slot, uint32_t frame, uint16_t keys)
{
    uint32_t w[5];
    if (!RLOAD(&G.on)) return;
    w[2] = local_frame;
    w[3] = frame;
    w[4] = keys;
    push(w, 5, R_REMOTE, slot & 3, 1);
}

void diag_step(enum diag_step kind, uint32_t local_frame, uint32_t frame, int32_t value)
{
    uint32_t w[5];
    if (!RLOAD(&G.on)) return;
    w[2] = local_frame;
    w[3] = frame;
    w[4] = (uint32_t)value;
    push(w, 5, R_STEP, kind, 1);
}

void diag_hash(uint32_t frame, uint64_t total, const uint32_t *regions, int n)
{
    uint32_t w[5 + MAX_REGIONS];
    if (!RLOAD(&G.on)) return;
    if (!regions || n < 0) n = 0;
    if (n > MAX_REGIONS) n = MAX_REGIONS;
    w[2] = frame;
    w[3] = (uint32_t)total;
    w[4] = (uint32_t)(total >> 32);
    for (int i = 0; i < n; i++) w[5 + i] = regions[i];
    push(w, 5 + (uint32_t)n, R_HASH, (uint32_t)n, 1);
}

void diag_event(enum diag_event e, int32_t a, int32_t b, const char *text)
{
    uint32_t w[6];
    if (!RLOAD(&G.on)) return;
    if (G.on_event) G.on_event(e, a, b, text);
    uint64_t p = (uintptr_t)text;
    w[2] = (uint32_t)a;
    w[3] = (uint32_t)b;
    w[4] = (uint32_t)p;
    w[5] = (uint32_t)(p >> 32);
    push(w, 6, R_EVENT, e, e == DIAG_E_DESYNC || e == DIAG_E_CPU_SWITCH || e == DIAG_E_ASSERT);
}

void diag_report(const char *reason)
{
    uint32_t w[18];
    if (!RLOAD(&G.on)) return;
    memset(w, 0, sizeof w);
    copy_text((char *)&w[2], 64, reason ? reason : "report");
    RSTORE(&G.report_status, DIAG_REPORT_SAVING);
    push(w, 18, R_REPORT, 0, 1);
    AADD(&G.report_seq, 1);
}

int diag_report_status(void) { return (int)RLOAD(&G.report_status); }
int diag_ready(void) { uint32_t r = ALOAD(&G.ready); return r == 2 ? -1 : (int)r; }
int diag_last_run_failed(void) { return (int)RLOAD(&G.last_run_failed); }
void diag_pause(int on) { set_paused(1, on); }

/* ---- sessions: the only calls that may wait, and only if the previous one is still being written */

/* Only waits if the writer has fallen SESSIONS changes behind. */
static struct session_slot *session_claim(void)
{
    for (int k = 0; k < 300; k++) {
        for (int i = 0; i < SESSIONS; i++)
            if (acas(&G.session[i].busy, 0, 1)) { __atomic_fetch_add(&G.session_pending, 1, __ATOMIC_ACQ_REL); return &G.session[i]; }
        port_sleep_ms(10);
    }
    return 0;
}
static void session_send(struct session_slot *n)
{
    uint32_t w[2] = { HEAD(R_SESSION, 2, n - G.session), stamp() };
    struct thread_slot *s = tls;
    for (int i = 0; i < 300; i++) {
        uint32_t lost = s->ring.drops[1];
        if (ring_push(&s->ring, w, 2, 0, 1)) return;
        RSTORE(&s->ring.drops[1], lost);        /* not lost: tried again */
        port_sleep_ms(10);
    }
    __atomic_fetch_sub(&G.session_pending, 1, __ATOMIC_ACQ_REL);
    ASTORE(&n->busy, 0);
}

void diag_session_start(const struct diag_session *in)
{
    struct session_slot *n;
    if (!RLOAD(&G.on) || !in || !frame_self() || !(n = session_claim())) return;
    n->is_end = 0;
    n->s = *in;
    memset(n->rom_sha1, 0, 20);
    if (in->rom_sha1) memcpy(n->rom_sha1, in->rom_sha1, 20);
    if (!in->save || in->save_size > MAX_SAVE) n->s.save_size = 0;
    if (n->s.save_size > n->save_cap) {
        free(n->save);
        n->save = malloc(n->s.save_size);
        n->save_cap = n->save ? n->s.save_size : 0;
        if (!n->save) n->s.save_size = 0;
    }
    if (n->s.save_size) memcpy(n->save, in->save, n->s.save_size);
    if (!in->regions || in->region_count > MAX_REGIONS) n->s.region_count = 0;
    for (uint32_t i = 0; i < n->s.region_count; i++) copy_text(n->regions[i], sizeof n->regions[i], in->regions[i]);
    copy_text(n->settings, sizeof n->settings, in->settings);
    G.slot[0].has_last = 0;
    session_send(n);
}

void diag_session_end(const char *reason)
{
    struct session_slot *n;
    if (!RLOAD(&G.on) || !frame_self() || !(n = session_claim())) return;
    n->is_end = 1;
    copy_text(n->reason, sizeof n->reason, reason ? reason : "end");
    session_send(n);
}
