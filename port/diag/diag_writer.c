/* Writer thread: drains the rings, writes chunks, keeps the folder within its limit, notices trouble
 * and saves reports. Everything slow happens here. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "diag_int.h"

enum { TICK_MS = 25, FLUSH_US = 1000000, SYNC_US = 2000000, HANG_US = 3000000, MAX_FILES = 2048,
    KEEP_FILES = 30, KEEP_GAMES = 3, FAVOUR = 6, TIDY_US = 250000, TIDY_PLAY_US = 2000000,
    ENC_SIZE = 8192, ENC_FULL = ENC_SIZE - 1024, HISTORY = 256 * 1024, BLOB_PART = 32768,
    SLOW_FRAMES = 10, UNDERRUNS = 3, MANUAL_REPORTS = 12, AUTO_REPORTS = 6, MAX_STRINGS = 32,
    FLOOD_KINDS = 64, FLOOD_MAX = 16,
    PROMISED = 8 << 20, RESERVE = 10 << 20, LOOK_BYTES = 1 << 20, LOOK_US = 60000000 };

/* ---- encoder: one per ring, plus one for frame timings and one for the writer's own records */

struct enc {
    uint8_t raw[FMT_CHUNK_HEADER + ENC_SIZE], *p;   /* p = NULL: empty */
    uint64_t begun_us, last_us;
    uint32_t frame, input_frame, run, local[2], remote_frame[4], strings;
    const char *string[MAX_STRINGS];
    uint16_t keys[4], remote_keys[4];
    uint8_t cpu, thread, detail;
};
enum { ENC_DETAIL = THREADS, ENC_OWN, ENCODERS };
static struct enc enc[ENCODERS];

static void put_u(struct enc *e, uint64_t v)
{
    while (v > 127) { *e->p++ = (uint8_t)(v | 128); v >>= 7; }
    *e->p++ = (uint8_t)v;
}
static void put_s(struct enc *e, int64_t v) { put_u(e, (uint64_t)v << 1 ^ (uint64_t)(v >> 63)); }
static void put_u32(uint8_t *p, uint32_t v)
{ p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void put_raw32(struct enc *e, uint32_t v) { put_u32(e->p, v); e->p += 4; }

/* ---- the open file and its neighbours */

enum { HAS_KDG = 1, HAS_REP = 2, HAS_SNT = 4, HAS_RUN = 8 };
struct entry { uint32_t number, uid, size; uint8_t kind, has; };
static struct entry files[MAX_FILES];       /* all but the open one, in no order */
static uint32_t file_count, next_number;
static uint64_t others_total, last_tidy;
static struct session_slot *ses;            /* the running session */
static const char *const kinds[] = { "app", "game", "crash" };
static const char *const exts[] = { ".kdg", ".rep", ".snt", ".run" };
static struct { int fd; uint32_t number, size, seq, is_game, failed, truncated, manual, automatic, wanted; char leaf[40]; } cur;   /* wanted: sent without a report too */
static uint32_t cur_number, cur_size;       /* for the link thread */
static uint64_t start_time, now_us, last_sync;
static uint32_t disk_errors;
uint32_t writer_online, writer_playing;

static uint8_t *history;
static uint32_t hist_head, hist_tail;       /* free running */

static struct { uint32_t stage, id, is_unsafe; uint64_t since; } rep;
static uint64_t slow_at[SLOW_FRAMES], underrun_at[UNDERRUNS], quiet_until, auto_after;
static uint32_t slow_n, underrun_n;

static uint64_t ticks_us(uint64_t t) { return t / port_tick_hz * 1000000 + t % port_tick_hz * 1000000 / port_tick_hz; }
static uint64_t clock_us(void)
{
    uint64_t t = port_time();
    return t > start_time ? ticks_us(t - start_time) : 0;      /* start_time is from another core's clock */
}

void writer_make_name(char *out, size_t cap, const char *leaf) { snprintf(out, cap, "%s/%s", G.dir, leaf); }

static void side_name(char *out, size_t cap, const char *leaf, const char *ext)
{
    snprintf(out, cap, "%s/%.*s%s", G.dir, (int)strlen(leaf) - 4, leaf, ext);
}

static void touch(const char *leaf, const char *ext)
{
    char path[192];
    side_name(path, sizeof path, leaf, ext);
    DISK();
    int fd = open(path, O_WRONLY | O_CREAT, 0644);
    if (fd >= 0) close(fd);
}

/* 00012-game-1a2b3c4d.kdg -> number, kind, id and which of the four files it is. */
static int parse_name(const char *p, struct entry *e)
{
    memset(e, 0, sizeof *e);
    for (int i = 0; i < 5; i++, p++) {
        if (*p < '0' || *p > '9') return 0;
        e->number = e->number * 10 + (uint32_t)(*p - '0');
    }
    if (*p++ != '-') return 0;
    for (; e->kind < 3 && strncmp(p, kinds[e->kind], strlen(kinds[e->kind])); e->kind++) { }
    if (e->kind == 3) return 0;
    p += strlen(kinds[e->kind]);
    if (*p++ != '-') return 0;
    for (int i = 0; i < 8; i++, p++) {
        int v = *p >= '0' && *p <= '9' ? *p - '0' : *p >= 'a' && *p <= 'f' ? *p - 'a' + 10 : -1;
        if (v < 0) return 0;
        e->uid = e->uid << 4 | (uint32_t)v;
    }
    for (int i = 0; i < 4; i++) if (!strcmp(p, exts[i])) e->has = (uint8_t)(1 << i);
    return e->has != 0;
}

static void leaf_of(char *out, size_t cap, const struct entry *e)
{ snprintf(out, cap, "%05lu-%s-%08lx.kdg", (unsigned long)e->number, kinds[e->kind], (unsigned long)e->uid); }

static void add_entry(const struct entry *e)
{
    if (file_count == MAX_FILES) return;    /* the next start sees it */
    files[file_count++] = *e;
    others_total += e->size;
}

static void remove_file(uint32_t i)
{
    char path[192], leaf[40];
    struct entry e = files[i];
    leaf_of(leaf, sizeof leaf, &e);
    if (e.has & HAS_REP) e.has |= HAS_SNT;  /* the link renames .rep to .snt when it was sent */
    for (int k = 0; k < 4; k++) {
        if (!(e.has >> k & 1)) continue;
        side_name(path, sizeof path, leaf, exts[k]);
        DISK();
        unlink(path);
    }
    others_total -= e.size;
    files[i] = files[--file_count];
}

/* What goes first: markers without a log, then the oldest log. A report that was not sent counts as FAVOUR files
 * younger. The logs of the last KEEP_GAMES sessions, with a crash log among them, go last of all: only for space
 * that must be free, or for the limit on all logs together. */
enum { MARKER, LOG, KEPT };

static uint32_t kept_from(void)             /* number of the oldest game log to keep */
{
    uint32_t newest[KEEP_GAMES] = { 0 };
    for (uint32_t i = 0; i < file_count; i++) {
        uint32_t n = files[i].number;
        if (files[i].kind != 1 || !(files[i].has & HAS_KDG)) continue;
        for (int k = 0; k < KEEP_GAMES; k++) if (n > newest[k]) { uint32_t t = newest[k]; newest[k] = n; n = t; }
    }
    return newest[KEEP_GAMES - 1];
}

/* Returns file_count if there is none up to that rank. Never the file being sent. */
static uint32_t pick_victim(uint32_t up_to)
{
    uint32_t best = file_count, best_rank = 0, best_age = 0, sending = RLOAD(&link_sending), from = kept_from();
    for (uint32_t i = 0; i < file_count; i++) {
        const struct entry *e = &files[i];
        uint32_t rank = !(e->has & HAS_KDG) ? MARKER : e->kind && e->number >= from ? KEPT : LOG;
        uint32_t age = e->number + ((e->has & (HAS_REP | HAS_SNT)) == HAS_REP ? FAVOUR : 0);
        if (e->number == sending || rank > up_to) continue;
        if (best == file_count || rank < best_rank || (rank == best_rank && age < best_age)) {
            best = i;
            best_rank = rank;
            best_age = age;
        }
    }
    return best;
}

/* Over the limit, frees what is about to be written, not more: after an old backlog the rest is left to tidy(). */
static void make_room(uint32_t need)
{
    uint64_t start = others_total;
    for (int n = 0; n < 8 && others_total + cur.size + need > G.total_limit && start - others_total < need; n++) {
        uint32_t i = pick_victim(KEPT);
        if (i == file_count) return;
        remove_file(i);
    }
}

/* ---- space on the card. The game must always be able to save, so the log leaves RESERVE free. That is 2 MB more
 * than the 8 MB it promises, for what the byte count does not see: partly used clusters, the markers, and other
 * programs between two looks. */

static int64_t room;                        /* what the log may still write; negative: it is in the reserve */
static uint32_t room_known, since_look, told;
static uint64_t last_look;

static void look_at_space(void)
{
    uint64_t bytes = 0;
    room_known = !port_free_bytes(&bytes);
    room = room_known ? (int64_t)bytes - RESERVE : INT64_MAX / 2;
    since_look = 0;
    last_look = now_us;
}

/* Deletes old logs, up to the given rank, until there is room again. Unknown room: all of them. */
static int give_back(int64_t need, uint32_t up_to)
{
    int gone = 0;
    while (!room_known || room < need) {
        uint32_t i = pick_victim(up_to);
        if (i == file_count) break;
        room += files[i].size;
        remove_file(i);
        gone = 1;
    }
    if (gone) look_at_space();
    return room_known && room >= need;
}

/* What was promised to the game comes before every old log, whoever took the space. */
static void watch_space(void)
{
    if (since_look > LOOK_BYTES || now_us - last_look > LOOK_US) look_at_space();
    if (room_known && room < PROMISED - RESERVE) give_back(PROMISED - RESERVE, KEPT);
}

static int have_room(uint32_t need)
{
    watch_space();
    return !room_known || room >= need || give_back(need, LOG);
}

static void tell_player(void)
{
    if (told) return;
    told = 1;
    if (G.on_event) G.on_event(DIAG_E_NOTE, 0, 0, "SD card nearly full: logging stopped");
}

/* At most one old file at a time, seldom during a game, never during an online one. */
static void tidy(void)
{
    if (now_us - last_tidy < (cur.is_game ? TIDY_PLAY_US : TIDY_US) || RLOAD(&writer_online)) return;
    last_tidy = now_us;
    int over = others_total + cur.size > G.total_limit;
    uint32_t i = pick_victim(over ? KEPT : LOG);
    if (i < file_count && (over || !(files[i].has & HAS_KDG) || file_count >= KEEP_FILES)) remove_file(i);
}

static int make_dirs(char *path)
{
    struct stat st;
    DISK();
    if (!stat(path, &st)) return 0;
    for (char *p = path + 1; *p; p++)
        if (*p == '/' && p[-1] != ':') { *p = 0; DISK(); mkdir(path, 0755); *p = '/'; }
    DISK();
    mkdir(path, 0755);
    return stat(path, &st) ? -1 : 0;
}

static void scan_name(void *user, const char *name, uint32_t size)
{
    struct entry e;
    (void)user;
    if (!parse_name(name, &e)) return;
    if (e.number >= next_number) next_number = e.number + 1;
    for (uint32_t i = file_count; i-- > 0;)
        if (files[i].uid == e.uid && files[i].number == e.number && files[i].kind == e.kind) {
            files[i].has |= e.has;
            if (e.has & HAS_KDG) files[i].size = size;
            return;
        }
    if (file_count == MAX_FILES) return;
    e.size = e.has & HAS_KDG ? size : 0;
    files[file_count++] = e;
}

/* One pass over the folder. The rings wait meanwhile: the frame thread's holds at least 13 seconds. */
static int scan(void)
{
    char path[192], to[192], leaf[40];
    next_number = 1;
    if (make_dirs(G.dir) || port_list(G.dir, scan_name, 0)) return -1;
    for (uint32_t i = 0; i < file_count; i++) {
        struct entry *e = &files[i];
        if (e->has & HAS_RUN && e->has & HAS_KDG) {     /* power cut, or a crash that took everything down */
            leaf_of(leaf, sizeof leaf, e);
            side_name(path, sizeof path, leaf, ".run");
            side_name(to, sizeof to, leaf, ".rep");
            DISK();
            if (e->has & HAS_REP) unlink(path);
            else rename(path, to);
            e->has = (uint8_t)((e->has & ~HAS_RUN) | HAS_REP);
            RSTORE(&G.last_run_failed, 1);
        }
        others_total += e->size;
    }
    if (next_number > 99999) next_number = 1;
    AADD(&G.reported, 1);
    return 0;
}

static int write_all(const void *data, uint32_t len)
{
    const uint8_t *p = data;
    DISK();
    room -= len;
    since_look += len;
    errno = 0;
    while (len) {
        int n = (int)write(cur.fd, p, len);
        if (n <= 0) return 0;
        p += n; len -= (uint32_t)n; cur.size += (uint32_t)n;
    }
    return 1;
}

/* ---- chunks */

static uint32_t hist_byte(uint32_t at) { return history[at % HISTORY]; }

static void history_add(const uint8_t *h, const uint8_t *body, uint32_t len)
{
    uint32_t n = FMT_CHUNK_HEADER + len;
    if (!history || n > HISTORY) return;
    while (HISTORY - (hist_head - hist_tail) < n)
        hist_tail += FMT_CHUNK_HEADER + (hist_byte(hist_tail + 12) | hist_byte(hist_tail + 13) << 8);
    for (uint32_t i = 0; i < n; i++)
        history[(hist_head + i) % HISTORY] = i < FMT_CHUNK_HEADER ? h[i] : body[i - FMT_CHUNK_HEADER];
    hist_head += n;
}

static void open_file(const char *kind);

enum { NORMAL, DETAIL, MUST };
static void chunk_header(uint8_t *h, int type, uint32_t thread, int importance, const uint8_t *body, uint32_t len)
{
    put_u32(h, FMT_SYNC);
    h[4] = (uint8_t)type;
    h[5] = (uint8_t)thread;
    h[6] = importance == DETAIL ? CHF_DETAIL : 0;
    h[7] = 0;
    put_u32(h + 8, cur.seq++);
    put_u32(h + 12, len);
    put_u32(h + 16, diag_crc32(diag_crc32(0, h, 16), body, len));
}

/* No more logging until the next session. keep: the file ends properly and stays. */
static void stop_log(int keep)
{
    char path[192], t[80];
    uint8_t h[FMT_CHUNK_HEADER];
    struct entry e;
    if (cur.fd < 0) return;
    if (keep) {
        uint32_t n = (uint32_t)snprintf(t, sizeof t, "reason=SD card nearly full\ntruncated=1\n");
        chunk_header(h, CH_END, 0, MUST, (uint8_t *)t, n);
        if (write_all(h, sizeof h)) write_all(t, n);
        DISK();
        fsync(cur.fd);
    }
    ASTORE(&cur_number, 0);
    close(cur.fd);
    cur.fd = -1;
    cur.failed = 1;
    for (int k = 0; k < 4; k++) {
        if (keep && 1 << k != HAS_RUN) continue;
        side_name(path, sizeof path, cur.leaf, exts[k]);
        DISK();
        unlink(path);
    }
    if (keep && parse_name(cur.leaf, &e)) {
        e.size = cur.size;
        if (cur.manual || cur.automatic || cur.wanted) { e.has |= HAS_REP; AADD(&G.reported, 1); }
        add_entry(&e);
    }
    cur.size = 0;
    hist_tail = hist_head;
    tell_player();
}

/* Too little space, also when the card just takes fewer bytes without an error: old logs go, oldest first, then
 * this one. Another error, such as a card that was taken out: deleting would not help, so give up after a while.
 * The reader skips the torn chunk. */
static void write_failed(void)
{
    int full = errno == ENOSPC || !errno;
    disk_errors++;
    look_at_space();
    if (full || (room_known && room < 0)) {
        int wrong = room >= LOOK_BYTES;             /* full, but the number says otherwise: trust the error */
        if (wrong) room_known = 0;
        if (!give_back(LOOK_BYTES, KEPT) || wrong) stop_log(0);
    } else if (disk_errors > 20) {
        ASTORE(&cur_number, 0);
        close(cur.fd);
        cur.fd = -1;
        cur.failed = 1;
    }
}

static void emit(int type, uint32_t thread, int importance, const uint8_t *body, uint32_t len)
{
    uint8_t h[FMT_CHUNK_HEADER];
    if (cur.fd < 0 && !cur.failed && type != CH_HEADER) open_file("app");
    chunk_header(h, type, thread, importance, body, len);
    if (type != CH_BLOB) {
        static uint8_t whole[FMT_CHUNK_HEADER + 20000];
        if (len + FMT_CHUNK_HEADER <= sizeof whole) {
            memcpy(whole, h, sizeof h);
            memcpy(whole + sizeof h, body, len);
            link_live(whole, len + FMT_CHUNK_HEADER);
        }
    }
    uint64_t after = (uint64_t)cur.size + len + FMT_CHUNK_HEADER, limit = G.total_limit;
    if (cur.fd < 0) return;
    if (importance == DETAIL && (after > limit * 3 / 8 || hist_head != hist_tail)) { history_add(h, body, len); return; }
    if (after > (importance == MUST ? limit * 3 / 4 : limit * 5 / 8)) { cur.truncated = 1; return; }
    make_room(len + FMT_CHUNK_HEADER);
    if (!have_room(len + FMT_CHUNK_HEADER)) { stop_log(1); return; }
    if (!write_all(h, sizeof h) || !write_all(body, len)) write_failed();
}

static void end_run(struct enc *e)
{
    if (!e->run) return;
    *e->p++ = R_INPUT | 16;
    put_u(e, e->run);
    e->input_frame += e->run;
    e->run = 0;
}

static void enc_flush(struct enc *e)
{
    if (!e->p) return;
    end_run(e);
    uint8_t *body = e->raw + FMT_CHUNK_HEADER;
    uint32_t len = (uint32_t)(e->p - body);
    e->p = 0;
    emit(CH_RECORDS, e->thread, e->detail ? DETAIL : NORMAL, body, len);
}

static void flush_all(void) { for (int i = 0; i < ENCODERS; i++) enc_flush(&enc[i]); }

/* Every chunk starts from zero, so each can be read without the others. */
static void enc_open(struct enc *e, uint64_t us)
{
    if (e->p) return;
    e->p = e->raw + FMT_CHUNK_HEADER;
    e->begun_us = now_us;
    e->last_us = us;
    e->frame = e->input_frame = e->run = e->strings = e->local[0] = e->local[1] = 0;
    memset(e->remote_frame, 0, sizeof e->remote_frame);
    memset(e->keys, 0, sizeof e->keys);
    memset(e->remote_keys, 0, sizeof e->remote_keys);
    e->cpu = 0;
    put_u(e, us);
}

static void put_time(struct enc *e, uint64_t us) { put_s(e, (int64_t)(us - e->last_us)); e->last_us = us; }

static void sync_file(void)
{
    if (cur.fd >= 0) { DISK(); fsync(cur.fd); }
    ASTORE(&cur_size, cur.size);
    last_sync = now_us;
}

static uint32_t text_line(char *out, uint32_t at, uint32_t cap, const char *key, const char *value)
{
    int n = snprintf(out + at, cap - at, "%s=%s\n", key, value);
    return n < 0 || at + (uint32_t)n >= cap ? at : at + (uint32_t)n;
}
static uint32_t number_line(char *out, uint32_t at, uint32_t cap, const char *key, unsigned long v)
{
    char t[24];
    snprintf(t, sizeof t, "%lu", v);
    return text_line(out, at, cap, key, t);
}
static uint32_t block(char *out, uint32_t at, uint32_t cap, const char *text)
{
    at += (uint32_t)copy_text(out + at, cap - at - 1, text);
    if (at && out[at - 1] != '\n') out[at++] = '\n';
    return at;
}
static void hex(char *out, const uint8_t *p, int n)
{
    for (int i = 0; i < n; i++) snprintf(out + 2 * i, 3, "%02x", p[i]);
}

static void write_blob(int kind, const uint8_t *data, uint32_t len, uint32_t w, uint32_t h, uint32_t frame, uint32_t id);

static void write_header(const char *kind, uint32_t uid)
{
    static char t[6144];
    char v[80], k[24];
    uint32_t n = 0, cap = sizeof t;
    n = text_line(t, n, cap, "kind", kind);
    snprintf(v, sizeof v, "%08lx", (unsigned long)uid);
    n = text_line(t, n, cap, "uid", v);
    hex(v, G.build_hash, 16);
    n = text_line(t, n, cap, "build_hash", v);
    n = text_line(t, n, cap, "git_commit", G.git_commit);
    snprintf(v, sizeof v, "0x%llx", (unsigned long long)(uintptr_t)&diag_init);
    n = text_line(t, n, cap, "anchor_diag_init", v);
    n = number_line(t, n, cap, "start_us", (unsigned long)now_us);
    n = number_line(t, n, cap, "slow_frame_us", G.slow_us);
    if (cur.is_game) {
        const struct diag_session *s = &ses->s;
        hex(v, ses->rom_sha1, 20);
        n = text_line(t, n, cap, "rom_sha1", v);
        n = number_line(t, n, cap, "seed", s->seed);
        n = number_line(t, n, cap, "game_id", s->game_id);
        n = number_line(t, n, cap, "player_mask", s->player_mask);
        n = number_line(t, n, cap, "local_slot", s->local_slot);
        n = number_line(t, n, cap, "online", s->online);
        n = number_line(t, n, cap, "save_size", s->save_size);
        for (uint32_t i = 0; i < s->region_count; i++) {
            snprintf(k, sizeof k, "region.%lu", (unsigned long)i);
            n = text_line(t, n, cap, k, ses->regions[i]);
        }
        n = block(t, n, cap, ses->settings);
    }
    n = block(t, n, cap, G.settings);
    port_describe(t + n, cap - n);
    n += (uint32_t)strlen(t + n);
    emit(CH_HEADER, 0, MUST, (uint8_t *)t, n);
    if (cur.is_game && ses->s.save_size)
        write_blob(BLOB_SAVE, ses->save, ses->s.save_size, 0, 0, 0, 0);
}

static void open_file(const char *kind)
{
    char path[192];
    uint8_t h[FMT_FILE_HEADER + 1] = FMT_FILE_MAGIC;
    struct entry e = { .kind = (uint8_t)(!strcmp(kind, "game") ? 1 : !strcmp(kind, "crash") ? 2 : 0) };
    memset(&cur, 0, sizeof cur);
    cur.fd = -1;
    cur.is_game = e.kind == 1;
    make_room(1 << 20);
    look_at_space();
    if (!have_room(1 << 18)) { cur.failed = 1; tell_player(); return; }
    for (int tries = 0; cur.fd < 0 && tries < 8; tries++) {     /* never an existing file */
        uint64_t t = port_time();
        if (port_random(&e.uid, 4)) e.uid = diag_crc32((uint32_t)t, &t, 8);
        if (next_number > 99999) next_number = 1;
        e.number = next_number++;
        leaf_of(cur.leaf, sizeof cur.leaf, &e);
        writer_make_name(path, sizeof path, cur.leaf);
        DISK();
        cur.fd = open(path, O_RDWR | O_CREAT | O_EXCL, 0644);
        if (cur.fd < 0 && errno != EEXIST) break;
    }
    cur.number = e.number;
    if (cur.fd < 0) { cur.failed = 1; disk_errors++; return; }
    disk_errors = 0;
    touch(cur.leaf, ".run");
    cur.wanted = cur.is_game && ses->s.online;
    if (cur.wanted) touch(cur.leaf, ".rep");
    h[8] = FMT_VERSION;
    h[10] = FMT_FILE_HEADER;
    put_u32(h + 12, e.uid);
    if (!write_all(h, FMT_FILE_HEADER)) { write_failed(); if (cur.fd < 0) return; }
    hist_head = hist_tail = 0;
    ASTORE(&cur_size, 0);
    ASTORE(&cur_number, cur.number);
    write_header(kind, e.uid);
    sync_file();
}

static void history_dump(void)
{
    static uint8_t t[FMT_CHUNK_HEADER + ENC_SIZE];
    while (hist_tail != hist_head && cur.fd >= 0) {
        uint32_t n = FMT_CHUNK_HEADER + (hist_byte(hist_tail + 12) | hist_byte(hist_tail + 13) << 8);
        for (uint32_t i = 0; i < n; i++) t[i] = history[(hist_tail + i) % HISTORY];
        if (cur.size + n > (uint64_t)G.total_limit * 3 / 4) break;
        make_room(n);
        if (!have_room(n)) { stop_log(1); break; }
        if (!write_all(t, n)) { write_failed(); break; }
        hist_tail += n;
    }
    hist_tail = hist_head;
}

static void close_file(const char *reason)
{
    if (cur.fd >= 0) {
        char t[256];
        int n = snprintf(t, sizeof t, "reason=%.80s\nmisuse=%lu\ndisk_errors=%lu\ntruncated=%lu\n", reason,
            (unsigned long)RLOAD(&G.misuse), (unsigned long)disk_errors, (unsigned long)cur.truncated);
        emit(CH_END, 0, MUST, (uint8_t *)t, (uint32_t)n);
    }
    if (cur.fd >= 0) {
        char path[192];
        sync_file();
        ASTORE(&cur_number, 0);
        close(cur.fd);
        side_name(path, sizeof path, cur.leaf, ".run");
        DISK();
        unlink(path);
        struct entry e;
        if (parse_name(cur.leaf, &e)) {
            e.size = cur.size;
            if (cur.manual || cur.automatic || cur.wanted) { e.has |= HAS_REP; AADD(&G.reported, 1); }
            add_entry(&e);
        }
    }
    memset(&cur, 0, sizeof cur);
    cur.fd = -1;
    rep.stage = 0;
}

/* ---- state, screens and the save */

static uint32_t rle16(const uint8_t *in, uint32_t len, uint8_t *out, uint32_t cap)
{
    static struct enc e;
    uint32_t n = len / 2, i = 0;
    e.p = out;
    #define AT(k) ((uint32_t)in[2 * (k)] | (uint32_t)in[2 * (k) + 1] << 8)
    while (i < n) {
        uint32_t r = 1, lit = i;
        while (i + r < n && AT(i + r) == AT(i)) r++;
        if (r < 3) {
            while (lit < n && !(lit + 2 < n && AT(lit) == AT(lit + 1) && AT(lit) == AT(lit + 2))) lit++;
            r = lit - i;
            if ((uint32_t)(e.p - out) + 2 * r + 5 > cap) return 0;
            put_u(&e, (uint64_t)r << 1);
            memcpy(e.p, in + 2 * i, 2 * r);
            e.p += 2 * r;
        } else {
            if ((uint32_t)(e.p - out) + 7 > cap) return 0;
            put_u(&e, (uint64_t)r << 1 | 1);
            *e.p++ = in[2 * i];
            *e.p++ = in[2 * i + 1];
        }
        i += r;
    }
    #undef AT
    return (uint32_t)(e.p - out);
}

static void write_blob(int kind, const uint8_t *data, uint32_t len, uint32_t w, uint32_t h, uint32_t frame, uint32_t id)
{
    static uint8_t t[32 + BLOB_PART];
    for (uint32_t at = 0; at < len; at += BLOB_PART) {
        uint32_t raw = len - at < BLOB_PART ? len - at : BLOB_PART;
        uint32_t n = raw & 1 ? 0 : rle16(data + at, raw, t + 32, raw - 1);
        t[0] = (uint8_t)kind;
        t[1] = n ? CODEC_RLE16 : CODEC_RAW;
        t[2] = (uint8_t)rep.is_unsafe;
        t[3] = 0;
        put_u32(t + 4, w | h << 16);
        put_u32(t + 8, frame);
        put_u32(t + 12, id);
        put_u32(t + 16, len);
        put_u32(t + 20, at);
        put_u32(t + 24, raw);
        put_u32(t + 28, 0);
        if (!n) { memcpy(t + 32, data + at, raw); n = raw; }
        emit(CH_BLOB, 0, MUST, t, 32 + n);
    }
}

static void write_piece(uint32_t piece)
{
    if (!G.capture_len) return;
    if (piece == 1) write_blob(BLOB_STATE, G.staging, G.capture_len, 0, 0, G.capture_frame, rep.id);
    else write_blob(piece == 2 ? BLOB_SCREEN_TOP : BLOB_SCREEN_BOTTOM, G.staging, G.capture_len,
        piece == 2 ? 400 : 320, 240, G.capture_frame, rep.id);
}

/* After a crash or in a hang nobody else will do it. The picture may be half drawn and the state half
 * a frame old, so they are marked. */
static void capture_unsafe(void)
{
    rep.is_unsafe = 1;
    for (uint32_t piece = 1; piece <= 3; piece++) {
        int which = (int)piece - 2;
        G.capture_len = 0;
        G.capture_frame = RLOAD(&G.frame);
        if (piece == 1) {
            if (G.supplier.state)
                G.capture_len = G.supplier.state(G.supplier.user, G.staging, G.staging_cap, &G.capture_frame);
        } else if (G.supplier.screen ? G.supplier.screen(G.supplier.user, which, (uint16_t *)G.staging)
                                     : port_default_screen(which, (uint16_t *)G.staging))
            G.capture_len = (which ? 320 : 400) * 240 * 2;
        if (G.capture_len > G.staging_cap) G.capture_len = 0;
        write_piece(piece);
    }
    rep.is_unsafe = 0;
}

/* ---- reports */

static void report_begin(const char *reason, int automatic)
{
    char t[256];
    flush_all();
    if (rep.stage) return;          /* already saving: the request is in the log */
    if (automatic && (now_us < auto_after || cur.automatic >= AUTO_REPORTS)) return;
    if (cur.fd < 0 && !cur.failed) open_file("app");
    if (cur.fd < 0 || (!automatic && cur.manual >= MANUAL_REPORTS)) {
        RSTORE(&G.report_status, DIAG_REPORT_FAILED);
        return;
    }
    if (automatic) { auto_after = now_us + 60000000; cur.automatic++; }
    else cur.manual++;
    history_dump();
    rep.id = cur.manual + cur.automatic;
    int n = snprintf(t, sizeof t, "id=%lu\nautomatic=%d\nreason=%.64s\nframe=%lu\ntime_us=%llu\n",
        (unsigned long)rep.id, automatic, reason, (unsigned long)RLOAD(&G.frame), (unsigned long long)now_us);
    emit(CH_REPORT, 0, MUST, (uint8_t *)t, (uint32_t)n);
    if (cur.fd < 0) { RSTORE(&G.report_status, DIAG_REPORT_FAILED); return; }
    sync_file();
    touch(cur.leaf, ".rep");
    AADD(&G.reported, 1);
    RSTORE(&G.report_status, DIAG_REPORT_SAVING);
    rep.stage = 1;
    rep.since = now_us;
    ASTORE(&G.capture, 1);
}

static void report_step(void)
{
    if (!rep.stage) return;
    uint32_t c = ALOAD(&G.capture);
    if (c & 0x100) {
        write_piece(rep.stage);
        ASTORE(&G.capture, 0);
    } else if (now_us - rep.since < 1000000 || (c & 0x200) || !acas(&G.capture, c, 0)) return;
    if (++rep.stage > 3) {
        rep.stage = 0;
        sync_file();
        RSTORE(&G.report_status, cur.fd < 0 || disk_errors ? DIAG_REPORT_FAILED : DIAG_REPORT_SAVED);
        return;
    }
    rep.since = now_us;
    ASTORE(&G.capture, rep.stage);
}

/* ---- ring records -> file records */

/* The full time of a stamp: at most about an hour old, or a little ahead, as another core's clock can be. */
static uint64_t record_us(uint32_t t)
{
    uint64_t ahead = (port_time() + port_tick_hz) >> port_time_shift;
    uint64_t full = (ahead - (uint32_t)((uint32_t)ahead - t)) << port_time_shift;
    return full > start_time ? ticks_us(full - start_time) : 0;
}

static int burst(uint64_t *at, uint32_t *n, uint32_t size, uint64_t us)
{
    uint64_t old = at[(*n + 1) % size];
    at[(*n)++ % size] = us;
    return *n >= size && us - old < 1000000;
}

static uint32_t to_us(uint32_t t) { return (uint32_t)((uint64_t)t * 1000000 / port_tick_hz); }

static const char *want_report;     /* automatic report asked for while draining */

static void put_frame(const uint32_t *w, uint64_t us)
{
    struct enc *e = &enc[ENC_DETAIL];
    uint32_t mask = 0, work, idle = to_us(w[4 + DIAG_T_IDLE]), period = to_us(w[3]);
    enc_open(e, us);
    *e->p++ = R_FRAME;
    put_time(e, us);
    put_s(e, (int32_t)(w[2] - e->frame - 1));
    e->frame = w[2];
    put_u(e, period);
    for (int i = 0; i < DIAG_T_COUNT; i++) if (w[4 + i]) mask |= 1u << i;
    put_u(e, mask);
    for (int i = 0; i < DIAG_T_COUNT; i++) if (w[4 + i]) put_u(e, to_us(w[4 + i]));
    mask = w[4 + DIAG_T_COUNT];
    put_u(e, mask);
    for (int i = 0; i < DIAG_C_COUNT; i++) if (mask & 1u << i) put_s(e, (int32_t)w[5 + DIAG_T_COUNT + i]);

    work = to_us(w[4 + DIAG_T_FRAME]);
    work = work > idle ? work - idle : 0;
    if (us < quiet_until || RLOAD(&G.paused)) return;
    if ((work > G.slow_us || period > G.slow_us + 8300) && burst(slow_at, &slow_n, SLOW_FRAMES, us))
        want_report = "automatic: 10 slow frames within a second";
    int32_t under = mask & 1u << DIAG_C_AUDIO_UNDERRUN ? (int32_t)w[5 + DIAG_T_COUNT + DIAG_C_AUDIO_UNDERRUN] : 0;
    for (int i = 0; i < under && i < UNDERRUNS; i++)
        if (burst(underrun_at, &underrun_n, UNDERRUNS, us)) want_report = "automatic: audio underruns";
}

static void put_input(struct enc *e, const uint32_t *w)
{
    uint16_t k[4] = { (uint16_t)w[3], (uint16_t)(w[3] >> 16), (uint16_t)w[4], (uint16_t)(w[4] >> 16) };
    uint8_t cpu = (uint8_t)(w[0] >> 16), changed = 0;
    for (int i = 0; i < 4; i++) if (k[i] != e->keys[i]) changed |= (uint8_t)(1 << i);
    if (cpu != e->cpu) changed |= 16;
    if (!changed && w[2] == e->input_frame + e->run + 1) { e->run++; return; }
    end_run(e);
    *e->p++ = R_INPUT;
    put_s(e, (int32_t)(w[2] - e->input_frame - 1));
    *e->p++ = changed;
    for (int i = 0; i < 4; i++) if (changed & 1 << i) { put_u(e, k[i]); e->keys[i] = k[i]; }
    if (changed & 16) *e->p++ = e->cpu = cpu;
    e->input_frame = w[2];
}

/* more: this many further ones of the same kind were left out */
static void put_event(struct enc *e, uint64_t us, uint32_t event, int32_t a, int32_t b, const char *text, int more)
{
    uint32_t i = 0, n = 0;
    enc_open(e, us);
    *e->p++ = (uint8_t)(R_EVENT | (more ? 16 : 0));
    put_time(e, us);
    *e->p++ = (uint8_t)event;
    put_s(e, a);
    put_s(e, b);
    if (!text) { put_u(e, 0); return; }
    while (i < e->strings && i < MAX_STRINGS && e->string[i] != text) i++;
    if (i < e->strings && i < MAX_STRINGS) { put_u(e, i + 1); return; }
    if (e->strings < MAX_STRINGS) e->string[e->strings] = text;
    put_u(e, ++e->strings);
    while (n < 160 && text[n]) n++;
    put_u(e, n);
    memcpy(e->p, text, n);
    e->p += n;
}

static void note(int event, int32_t a, int32_t b, const char *text)
{ put_event(&enc[ENC_OWN], now_us, (uint32_t)event, a, b, text, 0); }

/* A stub reached every frame must not fill the card: 16 a second of each kind, then a count. */
static struct flood { const char *text; uint32_t event, count; uint64_t since; } flood[FLOOD_KINDS];

static void flood_end(struct flood *f)
{
    if (f->count > FLOOD_MAX)
        put_event(&enc[ENC_OWN], now_us, f->event, (int32_t)(f->count - FLOOD_MAX), 0, f->text, 1);
    f->count = 0;
}

static int flooded(uint32_t event, const char *text)
{
    struct flood *f = &flood[(((uintptr_t)text >> 2) + event * 7) % FLOOD_KINDS];
    if (f->text != text || f->event != event || now_us - f->since > 1000000) {
        flood_end(f);
        f->text = text; f->event = event; f->since = now_us;
    }
    return ++f->count > FLOOD_MAX;
}

static void session_change(int from, uint32_t time, uint32_t which);

/* Returns 0 at a session marker. */
static int put_record(int slot, const uint32_t *w)
{
    uint32_t type = w[0] & 255, arg = w[0] >> 16;
    uint64_t us = record_us(w[1]);
    struct enc *e = &enc[slot];
    if (type == R_SESSION) return 0;
    if (type == R_FRAME) {
        put_frame(w, us);
        if (enc[ENC_DETAIL].p - enc[ENC_DETAIL].raw > ENC_FULL) enc_flush(&enc[ENC_DETAIL]);
        return 1;
    }
    enc_open(e, us);
    switch (type) {
    case R_INPUT: put_input(e, w); break;
    case R_REMOTE: {
        uint32_t s = arg & 3, seq = w[3] == e->remote_frame[s] + 1, same = w[4] == e->remote_keys[s];
        *e->p++ = (uint8_t)(R_REMOTE | s << 4 | same << 6 | seq << 7);
        put_s(e, (int32_t)(w[2] - e->local[0]));
        if (!seq) put_s(e, (int32_t)(w[3] - e->remote_frame[s] - 1));
        if (!same) put_u(e, w[4]);
        e->local[0] = w[2];
        e->remote_frame[s] = w[3];
        e->remote_keys[s] = (uint16_t)w[4];
        break;
    }
    case R_STEP:
        *e->p++ = (uint8_t)(R_STEP | arg << 4);
        put_s(e, (int32_t)(w[2] - e->local[1]));
        put_u(e, w[3]);
        put_s(e, (int32_t)w[4]);
        e->local[1] = w[2];
        break;
    case R_HASH:
        *e->p++ = R_HASH;
        put_time(e, us);
        put_u(e, w[2]);
        put_raw32(e, w[3]);
        put_raw32(e, w[4]);
        *e->p++ = (uint8_t)arg;
        for (uint32_t i = 0; i < arg; i++) put_raw32(e, w[5 + i]);
        break;
    case R_EVENT: {
        const char *text = (const char *)(uintptr_t)(w[4] | (uint64_t)w[5] << 32);
        if (arg != DIAG_E_CPU_SWITCH && arg != DIAG_E_DESYNC && flooded(arg, text)) break;
        put_event(e, us, arg, (int32_t)w[2], (int32_t)w[3], text, 0);
        if (arg == DIAG_E_DESYNC) want_report = "automatic: desync";
        if (arg == DIAG_E_ASSERT) want_report = "automatic: assert";
        break;
    }
    case R_REPORT: {
        char text[64];
        memcpy(text, &w[2], 64);
        text[63] = 0;
        report_begin(text, 0);
        break;
    }
    }
    if (e->p && e->p - e->raw > ENC_FULL) enc_flush(e);
    return 1;
}

/* A session marker is on its way in the frame thread's ring: what other threads recorded waits for it, or it
 * could end up in the file of the session before. until: the marker's time, NULL = no marker in hand. */
static void drain_until(int slot, const uint32_t *until)
{
    struct ring *r = &G.slot[slot].ring;
    uint32_t w[REC_MAX], head = ALOAD(&r->head), mask = r->size - 1;
    if (slot && !until && ALOAD(&G.session_pending) && ALOAD(&G.crash_state) != 1) return;
    while (r->tail != head) {
        uint32_t n = r->buf[r->tail & mask] >> 8 & 255;
        if (n < 2 || n > REC_MAX || n > head - r->tail) { ASTORE(&r->tail, head); break; }  /* corrupted memory */
        for (uint32_t i = 0; i < n; i++) w[i] = r->buf[(r->tail + i) & mask];
        if (until && (int32_t)(w[1] - *until) >= 0) return;
        ASTORE(&r->tail, r->tail + n);
        if (!put_record(slot, w)) session_change(slot, w[1], w[0] >> 16);
    }
    uint32_t d0 = RLOAD(&r->drops[0]), d1 = RLOAD(&r->drops[1]);
    if (d0 != r->drops_seen[0] || d1 != r->drops_seen[1]) {
        struct enc *e = &enc[ENC_OWN];
        enc_open(e, now_us);
        *e->p++ = R_DROPS;
        put_time(e, now_us);
        *e->p++ = (uint8_t)slot;
        put_u(e, d0 - r->drops_seen[0]);
        put_u(e, d1 - r->drops_seen[1]);
        r->drops_seen[0] = d0;
        r->drops_seen[1] = d1;
    }
}

static void drain(int slot) { drain_until(slot, 0); }

/* The marker sits in the game thread's ring: what came before it belongs to the old file. */
static void session_change(int from, uint32_t time, uint32_t which)
{
    static int inside;
    if (inside || which >= SESSIONS) return;
    inside = 1;
    for (int i = 0; i < THREADS; i++) if (i != from) drain_until(i, &time);
    inside = 0;
    for (int i = 0; i < FLOOD_KINDS; i++) flood_end(&flood[i]);
    flush_all();
    struct session_slot *n = &G.session[which];
    close_file(n->is_end ? n->reason : cur.is_game ? "another session started" : "game started");
    RSTORE(&writer_online, !n->is_end && n->s.online);
    RSTORE(&writer_playing, !n->is_end);
    slow_n = underrun_n = 0;
    auto_after = 0;
    quiet_until = now_us + 2000000;
    ses = n;
    if (!n->is_end) open_file("game");
    __atomic_fetch_sub(&G.session_pending, 1, __ATOMIC_ACQ_REL);
    ASTORE(&n->busy, 0);
}

/* ---- crash and hang */

static void put_u64(uint8_t *p, uint64_t v) { put_u32(p, (uint32_t)v); put_u32(p + 4, (uint32_t)(v >> 32)); }

static void write_crash(const struct crash_info *c)
{
    static uint8_t t[56 + 33 * 8 + sizeof G.crash.stack];
    const uint32_t f[12] = { c->kind, c->thread, c->type, c->fsr, c->far, c->fpexc, c->fpinst, c->fpinst2,
        c->frame, c->active, c->reg_count, c->stack_len };
    uint32_t n = 0, s = c->stack_len <= sizeof c->stack ? c->stack_len : 0;
    for (int i = 0; i < 12; i++, n += 4) put_u32(t + n, f[i]);
    put_u64(t + n, c->stack_addr); n += 8;
    for (uint32_t i = 0; i < c->reg_count && i < 33; i++, n += 8) put_u64(t + n, c->regs[i]);
    memcpy(t + n, c->stack, s);
    emit(CH_CRASH, c->thread, MUST, t, n + s);
}

static void failure_report(const struct crash_info *c, const char *reason)
{
    flush_all();
    if (cur.fd < 0 && !cur.failed) open_file("app");
    write_crash(c);
    if (c->kind == 2 && ALOAD(&G.stack2_size)) {    /* its live part is at the end */
        struct crash_info *w = &G.crash;            /* we hold the claim */
        w->kind = 3;
        w->reg_count = 0;
        w->stack_len = G.stack2_size < sizeof w->stack ? G.stack2_size : sizeof w->stack;
        w->stack_addr = G.stack2 - w->stack_len;
        port_copy_raw(w->stack, (uintptr_t)w->stack_addr, w->stack_len);
        write_crash(w);
    }
    sync_file();                    /* the essentials are safe from here on */
    rep.stage = 0;
    ASTORE(&G.capture, 0);
    auto_after = 0;
    if (cur.automatic >= AUTO_REPORTS) cur.automatic = AUTO_REPORTS - 1;
    report_begin(reason, 1);
    ASTORE(&G.capture, 0);          /* not from the game thread this time */
    rep.stage = 0;
    capture_unsafe();
    sync_file();
    RSTORE(&G.report_status, cur.fd < 0 ? DIAG_REPORT_FAILED : DIAG_REPORT_SAVED);
}

static uint32_t wd_beat, wd_hung, wd_resumed;
static uint64_t wd_since;
static void watchdog(void)
{
    uint32_t b = RLOAD(&G.beat);
    uint32_t paused = ALOAD(&G.paused), resumed = RLOAD(&G.resumed);
    if (b != wd_beat || !b || paused || resumed != wd_resumed) {
        if (wd_hung && b != wd_beat)
            note(DIAG_E_NOTE, (int32_t)((now_us - wd_since) / 1000), 0, "recovered from a hang (ms)");
        wd_hung = 0; wd_beat = b; wd_resumed = resumed;
        wd_since = clock_us();      /* now_us may be from before this thread slept */
        return;
    }
    if (wd_hung || now_us < wd_since + HANG_US) return;
    struct crash_info *c = &G.crash;
    wd_hung = 1;
    if (!acas(&G.crash_claim, 0, 1)) return;
    memset(c, 0, offsetof(struct crash_info, stack));
    c->kind = 2;
    c->frame = RLOAD(&G.frame);
    c->active = RLOAD(&G.slot[0].active);
    c->stack_len = port_copy_stack(&G.slot[0], c->stack, sizeof c->stack, &c->stack_addr);
    failure_report(c, "automatic: hang, no frame for 3 s");
    ASTORE(&G.crash_claim, 0);
}

void writer_emergency(void)
{
    ASTORE(&cur_number, 0);
    cur.fd = -1;
    file_count = 0;   /* the table may be what broke: delete nothing */
    others_total = 0;
    open_file("crash");
    write_crash(&G.crash);
    sync_file();
    if (cur.fd >= 0) touch(cur.leaf, ".rep");
}

/* ---- the link asks for parts of the open file here */

static struct { uint32_t state, number, offset, len; int result; void *dst; } rd;   /* 0 free 1 asked 2 busy 3 done */

uint32_t writer_current(uint32_t *size) { *size = ALOAD(&cur_size); return ALOAD(&cur_number); }

int writer_read_current(uint32_t number, uint32_t offset, void *dst, uint32_t len)
{
    rd.number = number; rd.offset = offset; rd.dst = dst; rd.len = len; rd.result = -1;
    ASTORE(&rd.state, 1);
    for (int i = 0; ALOAD(&rd.state) != 3; i++) {
        if ((i > 400 || ALOAD(&G.stop_link)) && acas(&rd.state, 1, 0)) return -1;
        port_sleep_ms(5);
    }
    ASTORE(&rd.state, 0);
    return rd.result;
}

static void serve_link(void)
{
    if (ALOAD(&rd.state) != 1 || !acas(&rd.state, 1, 2)) return;
    if (cur.fd >= 0 && rd.number == cur.number && rd.offset <= cur.size && rd.len <= cur.size - rd.offset
        && lseek(cur.fd, (off_t)rd.offset, SEEK_SET) >= 0) {
        uint32_t got = 0;
        while (got < rd.len) {
            int n = (int)read(cur.fd, (uint8_t *)rd.dst + got, rd.len - got);
            if (n <= 0) break;
            got += (uint32_t)n;
        }
        rd.result = (int)got;
    }
    if (cur.fd >= 0) lseek(cur.fd, 0, SEEK_END);
    ASTORE(&rd.state, 3);
}

/* ---- main loop */

static uint64_t last_sample;
static void sample(void)
{
    int32_t wifi = -1, battery = -1;
    uint32_t free_kb = 0;
    struct enc *e = &enc[ENC_OWN];
    last_sample = now_us;
    if (cur.fd < 0) return;
    port_sample(&wifi, &battery, &free_kb);
    enc_open(e, now_us);
    *e->p++ = R_SYS;
    put_time(e, now_us);
    put_s(e, wifi);
    put_s(e, battery);
    put_u(e, free_kb + RLOAD(&G.app_free_kb));
}

static void pass(void)
{
    now_us = clock_us();
    for (int i = 1; i < THREADS; i++) drain(i);
    drain(0);
    if (now_us - last_sample > 2000000) sample();
    for (int i = 0; i < FLOOD_KINDS; i++)
        if (flood[i].count > FLOOD_MAX && now_us - flood[i].since > 1000000) flood_end(&flood[i]);
    if (want_report) {
        const char *r = want_report;
        want_report = 0;
        report_begin(r, 1);
    }
    for (int i = 0; i < ENCODERS; i++)
        if (enc[i].p && (now_us - enc[i].begun_us > FLUSH_US || enc[i].p - enc[i].raw > ENC_FULL)) enc_flush(&enc[i]);
    report_step();
    watchdog();
    watch_space();
    tidy();
    serve_link();
    if (now_us - last_sync > SYNC_US) sync_file();
}

void writer_main(void)
{
    port_thread_enter(0);
    ASTORE(&G.ready, scan() ? 2 : 1);
    while (!ALOAD(&G.stop_writer)) {
        if (ALOAD(&G.crash_state) == 1) {
            now_us = clock_us();
            for (int i = 1; i < THREADS; i++) drain(i);
            drain(0);
            failure_report(&G.crash, "automatic: crash");
            ASTORE(&G.crash_state, 2);
        }
        pass();
        port_sleep_ms(TICK_MS);
    }
    pass();
    for (int i = 0; i < FLOOD_KINDS; i++) flood_end(&flood[i]);
    flush_all();
    if (cur.fd >= 0) close_file("shutdown");
}

/* ---- life cycle */

int diag_init(const struct diag_config *c)
{
    static const struct diag_config none;
    static uint32_t *words;
    if (RLOAD(&G.on)) return -1;
    if (!c) c = &none;
    copy_text(G.dir, sizeof G.dir, c->dir ? c->dir : port_default_dir());
    copy_text(G.git_commit, sizeof G.git_commit, c->git_commit ? c->git_commit : "unknown");
    copy_text(G.settings, sizeof G.settings, c->settings);
    memset(G.build_hash, 0, 16);
    if (c->build_hash) memcpy(G.build_hash, c->build_hash, 16);
    G.total_limit = c->total_limit ? c->total_limit : 64u << 20;
    G.slow_us = c->slow_frame_us ? c->slow_frame_us : 16700;
    G.on_event = c->on_event;
    G.dev_link = c->dev_link;
    G.core = c->core;
    memset(&G.supplier, 0, sizeof G.supplier);
    if (c->supplier) G.supplier = *c->supplier;

    if (!words) words = calloc(RING_FRAME + RING_OTHER * (THREADS - 1), 4);
    if (!history) history = malloc(HISTORY);
    free(G.staging);
    G.staging_cap = G.supplier.state_capacity > 192000 ? G.supplier.state_capacity : 192000;
    G.staging = malloc(G.staging_cap);
    if (!words || !G.staging) return -1;
    for (int i = 0; i < THREADS; i++) {
        struct ring *r = &G.slot[i].ring;
        r->buf = i ? words + RING_FRAME + (i - 1) * RING_OTHER : words;
        r->size = i ? RING_OTHER : RING_FRAME;
        r->tail = r->head;          /* nothing left over from before */
    }
    if (port_init()) return -1;
    start_time = port_time();
    now_us = last_sync = last_sample = auto_after = 0;
    file_count = 0;
    others_total = last_tidy = last_look = 0;
    room_known = since_look = 0;
    next_number = 1;
    ses = &G.session[0];
    for (int i = 0; i < SESSIONS; i++) G.session[i].busy = 0;
    G.ready = G.last_run_failed = G.misuse = G.report_status = G.capture = G.paused = G.beat = 0;
    G.stack2_size = 0;
    G.session_pending = G.crash_claim = G.crash_state = G.stop_writer = 0;
    disk_errors = slow_n = underrun_n = told = 0;
    wd_beat = wd_hung = 0;
    wd_since = 0;
    memset(&cur, 0, sizeof cur);
    memset(&rep, 0, sizeof rep);
    memset(flood, 0, sizeof flood);
    memset(&rd, 0, sizeof rd);
    cur.fd = -1;
    quiet_until = 2000000;
    want_report = 0;
    RSTORE(&writer_online, 0);
    RSTORE(&writer_playing, 0);
    ASTORE(&cur_number, 0);
    for (int i = 0; i < ENCODERS; i++) {
        enc[i].p = 0;
        enc[i].thread = i < THREADS ? (uint8_t)i : i == ENC_DETAIL ? 0 : 255;
        enc[i].detail = i == ENC_DETAIL;
    }
    if (port_start_thread(0, writer_main, G.core)) { port_exit(); return -1; }
    ASTORE(&G.on, 1);
    diag_self();                    /* crashes of this thread are caught from here on */
    return 0;
}

void diag_shutdown(void)
{
    if (!RLOAD(&G.on)) return;
    diag_link_stop();
    ASTORE(&G.on, 0);
    ASTORE(&G.stop_writer, 1);
    port_join_thread(0, FOREVER);
    port_exit();
}
