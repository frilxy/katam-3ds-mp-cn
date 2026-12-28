/* Shared by the parts of the library. The app includes diag.h only.
 *
 *   diag_core.c    the calls the game makes: write records into a ring, nothing else
 *   diag_writer.c  writer thread: rings -> file, rotation, triggers, reports, watchdog
 *   diag_link.c    wireless link thread
 *   diag_hash.c    CRC-32, SHA-256, HMAC, X25519
 *   diag_ctr.c / diag_host.c   everything that depends on the machine
 */
#ifndef KATAM_DIAG_INT_H
#define KATAM_DIAG_INT_H
#include <stddef.h>
#include <stdint.h>
#include "diag.h"

/* ---- small atomics; the 3DS side is ARMv6K, where these are plain loads/stores plus a barrier */
#define ALOAD(p) __atomic_load_n(p, __ATOMIC_ACQUIRE)
#define ASTORE(p, v) __atomic_store_n(p, v, __ATOMIC_RELEASE)
#define RLOAD(p) __atomic_load_n(p, __ATOMIC_RELAXED)
#define RSTORE(p, v) __atomic_store_n(p, v, __ATOMIC_RELAXED)
#define AADD(p, v) __atomic_fetch_add(p, v, __ATOMIC_RELAXED)
#define AXCHG(p, v) __atomic_exchange_n(p, v, __ATOMIC_ACQ_REL)
static inline int acas(uint32_t *p, uint32_t from, uint32_t to)
{ return __atomic_compare_exchange_n(p, &from, to, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE); }

/* ---- file format; port/diag/FORMAT.md describes it, tools/diag.py reads it */
enum { FMT_VERSION = 1, FMT_FILE_HEADER = 16, FMT_CHUNK_HEADER = 20, FMT_MAX_PAYLOAD = 65536 };
#define FMT_FILE_MAGIC "KATAMDIA"
#define FMT_SYNC 0x6347444Bu    /* "KDGc" */
enum { CH_HEADER = 1, CH_RECORDS, CH_BLOB, CH_CRASH, CH_REPORT, CH_END };
enum { CHF_DETAIL = 1 };            /* frame timings; may be missing in very long sessions */
enum { BLOB_SAVE = 1, BLOB_STATE, BLOB_SCREEN_TOP, BLOB_SCREEN_BOTTOM };
enum { CODEC_RAW, CODEC_RLE16 };

/* Ring records: word 0 = type | words << 8 | arg << 16, word 1 = time. */
enum { R_FRAME = 1, R_INPUT, R_REMOTE, R_HASH, R_EVENT, R_STEP, R_REPORT, R_DROPS, R_SYS,
    R_SESSION = 15 };

enum { THREADS = 8, RING_FRAME = 1 << 16, RING_OTHER = 1 << 12, MAX_REGIONS = 32, MAX_SAVE = 131072, REC_MAX = 48 };

struct ring {
    uint32_t *buf, size;            /* words, power of two */
    uint32_t head __attribute__((aligned(64)));     /* producer */
    uint32_t tail_seen, drops[2];   /* [1]: input, remote, hash and step records */
    uint32_t tail __attribute__((aligned(64)));     /* writer */
    uint32_t drops_seen[2];
};

struct thread_slot {
    struct ring ring;
    uint32_t owner;                 /* 0 free, 1 used */
    uint32_t active;                /* bit per running timer; read by watchdog and crash handler */
    uint8_t depth[DIAG_T_COUNT];
    uint32_t start[DIAG_T_COUNT];
    /* frame thread only */
    uint32_t time[DIAG_T_COUNT], count_mask;
    int32_t count[DIAG_C_COUNT];
    uint32_t frame, begun, last_begin, has_last, in_frame;
    /* set by port_thread_enter */
    uintptr_t stack_hint;           /* sp at the last diag_frame_begin */
    struct port_thread *port;
};

struct crash_info {                 /* filled by the exception handler */
    uint32_t kind, thread, type, fsr, far, fpexc, fpinst, fpinst2;  /* kind 1 crash, 2 hang, 3 second stack */
    uint32_t frame, active, reg_count, stack_len;
    uint64_t regs[33];              /* ARM: r0-r12, sp, lr, pc, cpsr */
    uint64_t stack_addr;
    uint8_t stack[8192];
};

enum { SESSIONS = 4 };              /* session changes that can wait for a slow card */
struct session_slot {               /* a session start or end on its way to the writer */
    uint32_t busy, is_end, save_cap;
    struct diag_session s;
    uint8_t rom_sha1[20], *save;
    char settings[1024], regions[MAX_REGIONS][24], reason[64];
};

struct globals {
    uint32_t on;                    /* producers may write */
    uint32_t report_seq;            /* +1 per diag_report */
    uint32_t report_status, last_run_failed;
    uint32_t paused;                /* bit 0 the app, bit 1 HOME or sleep */
    uint32_t resumed;               /* +1 each time one of them ends */
    uint32_t beat, frame;           /* newest frame begun */
    uint32_t app_free_kb;           /* from diag_free_memory */
    uint32_t misuse;                /* calls lost because no slot was free */
    /* sums from threads other than the frame thread */
    uint32_t ext_dirty, ext_time[DIAG_T_COUNT];
    uint32_t ext_count_mask;
    int32_t ext_count[DIAG_C_COUNT];
    /* capture handshake: 0 idle, 1..3 wanted piece, | 0x200 frame thread at work, | 0x100 done */
    uint32_t capture;
    uint32_t capture_len, capture_frame;
    uint8_t *staging;
    uint32_t staging_cap;
    struct diag_supplier supplier;
    struct session_slot session[SESSIONS];
    uint32_t session_pending;       /* markers not yet reached by the writer */
    uint32_t ready;                 /* 0 the folder is being read, 1 done, 2 unusable */
    uint32_t reported;              /* +1 when a file becomes ready to be sent */
    /* config copies */
    char dir[128], git_commit[48], settings[1024];
    uint8_t build_hash[16];
    uint32_t total_limit, slow_us, dev_link;
    void (*on_event)(enum diag_event, int32_t, int32_t, const char *);
    int32_t core;
    /* crash hand-over: 0 none, 1 filled, 2 written */
    uint32_t crash_claim, crash_state;
    uintptr_t stack2;               /* end of the frame thread's second stack */
    uint32_t stack2_size;
    struct crash_info crash;
    uint32_t stop_writer, stop_link;
    struct thread_slot slot[THREADS];
};
extern struct globals diag_g;
#define G diag_g

static inline void set_paused(uint32_t bit, int on)
{
    if (on) { __atomic_fetch_or(&G.paused, bit, __ATOMIC_RELEASE); return; }
    AADD(&G.resumed, 1);            /* first: whoever sees the pause gone sees this too */
    __atomic_fetch_and(&G.paused, ~bit, __ATOMIC_RELEASE);
}

/* ---- the machine: diag_ctr.c, diag_host.c */
struct port_thread;
#ifdef __3DS__
enum { port_tick_hz = 268111856, port_time_shift = 8 };     /* the same at 268 and 804 MHz */
#else
enum { port_tick_hz = 10000000, port_time_shift = 3 };      /* 100 ns */
#endif
uint64_t port_time(void);
void port_sleep_ms(uint32_t ms);
int port_init(void);
void port_exit(void);
int port_start_thread(int which, void (*fn)(void), int core);  /* 0 writer, 1 link */
enum { FOREVER = -1 };
int port_join_thread(int which, int ms);         /* 1 = it has ended, or there is none; 0 = still running after ms */
void port_thread_enter(struct thread_slot *s);  /* exception handler, stack limits */
/* Copies up to cap bytes of stack around the thread's last known position. */
uint32_t port_copy_stack(struct thread_slot *s, void *dst, uint32_t cap, uint64_t *addr);
void port_copy_raw(void *dst, uintptr_t from, uint32_t len);    /* memory in use by another thread */
int port_random(void *dst, size_t len);         /* 0 = good randomness, or fail */
void port_describe(char *out, size_t cap);      /* key=value lines: model, clock, ... */
void port_sample(int32_t *wifi, int32_t *battery, uint32_t *free_kb);
int port_default_screen(int which, uint16_t *dst);
int port_net_allowed(uint32_t ip_host_order);   /* on our own local network? */
/* Where to look for the computer: the broadcast address of our network, host order. Returns how many. */
struct port_place { uint32_t ip; uint16_t port; };
int port_places(struct port_place *out, int cap, uint16_t port);
const char *port_default_dir(void);
int port_free_bytes(uint64_t *bytes);           /* on the card; 0 = known */
/* Calls fn for each file in the folder, in any order, with its size, from the listing alone where the system
 * allows it: on the 3DS every look-up by name takes milliseconds. -1 = cannot be read. */
int port_list(const char *dir, void (*fn)(void *user, const char *name, uint32_t size), void *user);
#ifdef __3DS__
#define DISK() ((void)0)
#else
void port_disk(void);               /* tests: before each file operation, to play a slow card */
#define DISK() port_disk()
#endif

/* ---- diag_hash.c */
struct sha256 { uint32_t h[8]; uint64_t len; uint8_t buf[64]; };
uint32_t diag_crc32(uint32_t crc, const void *data, size_t len);
void sha256_init(struct sha256 *s);
void sha256_add(struct sha256 *s, const void *data, size_t len);
void sha256_end(struct sha256 *s, uint8_t out[32]);
struct hmac { struct sha256 in, out; };
void hmac_init(struct hmac *h, const void *key, size_t len);
void hmac_add(struct hmac *h, const void *data, size_t len);
void hmac_end(struct hmac *h, uint8_t out[32]);
/* RFC 7748. -1 = the result is zero: the other side sent a useless key. */
int x25519(uint8_t out[32], const uint8_t secret[32], const uint8_t point[32]);
int same_bytes(const void *a, const void *b, size_t len);   /* constant time */

/* ---- diag_writer.c */
void writer_main(void);
void writer_emergency(void);            /* the writer itself crashed: write what we can */
void writer_make_name(char *out, size_t cap, const char *leaf);
/* Link side of the file being written: only the writer touches its descriptor. */
int writer_read_current(uint32_t number, uint32_t offset, void *dst, uint32_t len); /* bytes, -1 */
uint32_t writer_current(uint32_t *size);    /* number of the open file, 0 none */
extern uint32_t writer_online;              /* an online game is running */
extern uint32_t writer_playing;             /* any game is running */

/* ---- diag_link.c */
void link_main(void);
void link_live(const uint8_t *chunk, uint32_t len);     /* writer thread: offer a chunk */
extern uint32_t link_sending;               /* file number being sent: do not delete */
extern uint32_t link_status;

/* ---- diag_core.c */
struct thread_slot *diag_self(void);
int ring_push(struct ring *r, const uint32_t *w, uint32_t n, uint32_t reserve, int essential);
int copy_text(char *dst, size_t cap, const char *src);
#endif
