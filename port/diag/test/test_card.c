/* The log on an SD card with little space: it must never take the space the game needs for saving.
 *
 *   test_card small|reserve|squeezed|filled|blind|wrong|faulty|order|asleep DIR
 *   test_card clock DIR UPTIME SKEW     seconds since the start, and how far the game's core is ahead in ms
 *
 * The card is the folder DIR and has `card` bytes; `others` of them belong to files that are not really there. */
#undef write
#undef statvfs
#undef clock_gettime
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "../diag_int.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)
enum { SAVE = 0x8000, WANTED = 8 << 20, MARGIN = 2 << 20 };   /* WANTED: what must stay free */

static char root[200], logs[250];
static long card = 64 << 20, others, least = 1L << 40;
static int blind, faulty, wrong, told, stall_ms;

static long used(const char *dir)
{
    long n = 0;
    DIR *d = opendir(dir);
    for (struct dirent *e; d && (e = readdir(d));) {
        char p[600];
        struct stat st;
        if (e->d_name[0] == '.') continue;
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (stat(p, &st)) continue;
        n += S_ISDIR(st.st_mode) ? used(p) : (long)st.st_size;
    }
    if (d) closedir(d);
    return n;
}
static int64_t clock_add;
static _Thread_local int64_t clock_skew;
int card_clock(clockid_t id, struct timespec *t)
{
    int r = clock_gettime(id, t);
    int64_t ns = t->tv_sec * 1000000000LL + t->tv_nsec + __atomic_load_n(&clock_add, __ATOMIC_ACQUIRE) + clock_skew;
    t->tv_sec = ns / 1000000000;
    t->tv_nsec = ns % 1000000000;
    return r;
}
static void later(int64_t seconds) { __atomic_fetch_add(&clock_add, seconds * 1000000000, __ATOMIC_ACQ_REL); }

static long space(void) { return card - RLOAD(&others) - used(root); }

ssize_t card_write(int fd, const void *p, size_t n)
{
    int ms = AXCHG(&stall_ms, 0);
    if (ms) port_sleep_ms((uint32_t)ms);
    if (RLOAD(&faulty)) { errno = EIO; return -1; }
    if (space() < (long)n) { errno = wrong ? 0 : ENOSPC; return -1; }
    ssize_t r = write(fd, p, n);
    long left = space();
    if (left < least) least = left;
    return r;
}

int card_space(const char *path, struct statvfs *s)
{
    long left = wrong ? card : space();
    CHECK(!strncmp(path, root, strlen(root)));
    if (blind) return -1;
    memset(s, 0, sizeof *s);
    s->f_frsize = 4096;
    s->f_bavail = left > 0 ? (fsblkcnt_t)(left / 4096) : 0;
    return 0;
}

static int save_game(void)
{
    static uint8_t save[SAVE];
    char path[250];
    snprintf(path, sizeof path, "%s/online.sav", root);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    save[0]++;
    int ok = fd >= 0 && space() >= SAVE && write(fd, save, SAVE) == SAVE;
    if (fd >= 0) close(fd);
    return ok;
}

static void put(const char *leaf, long size)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", logs, leaf);
    int fd = open(path, O_WRONLY | O_CREAT, 0644);
    CHECK(fd >= 0 && !ftruncate(fd, size));
    close(fd);
}
static int there(const char *leaf)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", logs, leaf);
    return !access(path, F_OK);
}
static int count(const char *ext)
{
    int n = 0;
    DIR *d = opendir(logs);
    for (struct dirent *e; d && (e = readdir(d));) n += strlen(e->d_name) > 4 && !strcmp(e->d_name + strlen(e->d_name) - 4, ext);
    if (d) closedir(d);
    return n;
}

static void line(enum diag_event e, int32_t a, int32_t b, const char *text)
{
    (void)a; (void)b;
    if (e == DIAG_E_NOTE && text && strstr(text, "SD card")) { CHECK(strlen(text) < 45); AADD(&told, 1); }
}

static void begin(void)
{
    static const uint8_t save[SAVE];
    const struct diag_session s = { .save = save, .save_size = SAVE, .player_mask = 1 };
    diag_session_start(&s);
}

/* Faster than real, and with many events. Returns how many saves failed. */
static int play(int minutes)
{
    static uint32_t f;
    int failed = 0;
    for (int i = 0; i < minutes * 3600; i++, f++) {
        const uint16_t keys[4] = { (uint16_t)(rand() & 0x3FF) };
        diag_frame_begin(f);
        diag_input(f, keys, 0xE);
        for (int k = 0; k < 6; k++) { diag_timer_start(k % 3); diag_timer_stop(k % 3); }
        for (int k = 0; k < 4; k++) diag_event(DIAG_E_NOTE, rand(), rand(), "note");
        diag_frame_end();
        if (i % 10 == 0) port_sleep_ms(1);
        if (i % 3600 == 3599) failed += !save_game();
    }
    port_sleep_ms(1200);                /* everything is written now */
    return failed;
}

/* Many reports, and games without one after them. */
static void order(void)
{
    static const int gone[] = { 1, 3, 5, 7, 2, 9, 4 };     /* a report counts as six files younger */
    const struct diag_config c = { .dir = logs, .slow_frame_us = 1000000000 };
    char leaf[40];
    for (int i = 1; i <= 36; i++) {
        snprintf(leaf, sizeof leaf, "%05d-%s-000000aa.kdg", i, i % 3 ? "game" : "app");
        put(leaf, 1000);
        memcpy(leaf + strlen(leaf) - 4, ".rep", 4);
        if (i % 2 == 0 && i < 34) put(leaf, 0);
    }
    CHECK(!diag_init(&c));
    port_sleep_ms(4000);
    for (int i = 1; i <= 36; i++) {
        int is_gone = 0;
        for (int k = 0; k < 7; k++) is_gone |= gone[k] == i;
        snprintf(leaf, sizeof leaf, "%05d-%s-000000aa.kdg", i, i % 3 ? "game" : "app");
        CHECK(there(leaf) == !is_gone);
    }
    diag_shutdown();
    for (int i = 6; i <= 34; i++) {     /* now every old one is a report, and three games follow */
        snprintf(leaf, sizeof leaf, "%05d-%s-000000aa.rep", i, i % 3 ? "game" : "app");
        put(leaf, 0);
    }
    CHECK(!diag_init(&c));
    for (int i = 0; i < 3; i++) { begin(); port_sleep_ms(50); diag_session_end("done"); port_sleep_ms(50); }
    port_sleep_ms(4000);
    int games = 0;
    DIR *d = opendir(logs);
    for (struct dirent *e; d && (e = readdir(d));)
        games += strstr(e->d_name, "-game-") && strstr(e->d_name, ".kdg") && atoi(e->d_name) > 36;
    if (d) closedir(d);
    CHECK(games == 3);
    CHECK(count(".kdg") < 32);
    diag_shutdown();
}

/* The writer stands still for the whole of a pause, as in sleep, and runs again before the next frame. */
static void asleep(void)
{
    const struct diag_config c = { .dir = logs, .slow_frame_us = 1000000000 };
    CHECK(!diag_init(&c));
    begin();
    CHECK(play(1) == 0);
    for (uint32_t f = 3600; f < 3610; f++) { diag_frame_begin(f); diag_event(DIAG_E_NOTE, 0, 0, "note"); diag_frame_end(); }
    ASTORE(&stall_ms, 4500);
    for (int i = 0; ALOAD(&stall_ms); i++) { CHECK(i < 300); port_sleep_ms(10); }
    diag_pause(1);
    port_sleep_ms(4000);
    diag_pause(0);
    port_sleep_ms(1500);
    CHECK(count(".rep") == 0 && diag_report_status() == DIAG_REPORT_NONE);
    port_sleep_ms(3500);                /* but a hang after waking up is one */
    CHECK(count(".rep") == 1);
    diag_session_end("done");
    diag_shutdown();
}

/* Two games, with a short and a long sleep in the first. The time stamps wrap more than once. */
static void clocks(int uptime, int skew_ms)
{
    const struct diag_config c = { .dir = logs, .slow_frame_us = 1000000000 };
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    later(uptime - t.tv_sec);
    clock_skew = skew_ms * 1000000LL;
    CHECK(!diag_init(&c));
    for (int game = 0; game < 2; game++) {
        begin();
        for (int part = 0; part < 3; part++) {
            for (uint32_t f = 0; f < 30; f++) {
                diag_frame_begin(part * 30 + f);
                if (f == 0) diag_event(DIAG_E_NOTE, part, 0, "part");
                diag_frame_end();
                port_sleep_ms(5);
            }
            port_sleep_ms(300);
            if (game || part == 2) continue;
            diag_pause(1);
            later(part ? 36000 : 2400);
            diag_pause(0);
        }
        diag_session_end("done");
    }
    diag_shutdown();
}

int main(int argc, char **argv)
{
    if (argc < 3) return 2;
    #define IS(x) (!strcmp(argv[1], x))
    snprintf(root, sizeof root, "%s", argv[2]);
    snprintf(logs, sizeof logs, "%s/diag", root);
    mkdir(root, 0755);
    mkdir(logs, 0755);
    if (IS("order")) { order(); return 0; }
    if (IS("asleep")) { asleep(); return 0; }
    if (IS("clock")) { CHECK(argc == 5); clocks(atoi(argv[3]), atoi(argv[4])); return 0; }
    const struct diag_config c = { .dir = logs, .on_event = line, .slow_frame_us = 1000000000 };
    int old = !IS("small");
    if (old) {
        put("00001-game-0000000a.kdg", 300000);
        put("00002-game-0000000b.kdg", 300000);
        put("00002-game-0000000b.rep", 0);
        for (int i = 3; i <= 5; i++) {
            char leaf[40];
            snprintf(leaf, sizeof leaf, "%05d-game-0000000c.kdg", i);
            put(leaf, IS("squeezed") ? 1500000 : 1000);
        }
        put("photo.jpg", 1000);         /* not ours */
    }
    if (IS("small")) card = 1000000;
    if (IS("reserve")) others = card - used(root) - WANTED - MARGIN - 50000;
    if (IS("squeezed")) others = card - used(root) - 5000000;       /* already less than what must stay free */
    blind = IS("blind");                /* the free space is not known, */
    wrong = IS("wrong");                /* or wrong, and a failed write has no error code */
    CHECK(!diag_init(&c));
    begin();
    CHECK(play(2) == 0);

    if (IS("small")) {                  /* less than the reserve from the beginning */
        CHECK(play(20) == 0);
        CHECK(count(".kdg") == 0 && told == 1);
    } else if (IS("reserve")) {
        CHECK(play(20) == 0);
        CHECK(told == 1 && least >= WANTED);
        CHECK(!there("00001-game-0000000a.kdg") && !there("00002-game-0000000b.kdg"));  /* went for the new one */
        for (int i = 3; i <= 5; i++) CHECK(there(i == 3 ? "00003-game-0000000c.kdg" : i == 4 ? "00004-game-0000000c.kdg"
            : "00005-game-0000000c.kdg"));                      /* the last three do not */
        CHECK(count(".kdg") == 4 && count(".rep") == 0 && count(".run") == 0);
        diag_report("too late");
        CHECK(play(1) == 0 && diag_report_status() == DIAG_REPORT_FAILED);
        diag_session_end("done");
        begin();
        CHECK(play(3) == 0 && told == 1 && least >= WANTED);
        CHECK(count(".kdg") <= 4 && there("00005-game-0000000c.kdg"));
    } else if (IS("squeezed")) {        /* what must stay free comes before the last three */
        CHECK(told == 1 && space() >= WANTED && count(".rep") == 0);
        CHECK(!there("00004-game-0000000c.kdg") && there("00005-game-0000000c.kdg"));
    } else if (IS("faulty")) {          /* deleting would not help */
        ASTORE(&faulty, 1);
        play(4);
        CHECK(there("00001-game-0000000a.kdg") && there("00002-game-0000000b.kdg"));
        ASTORE(&faulty, 0);
    } else {                            /* something else takes the rest of the card */
        CHECK(count(".kdg") == 6);
        ASTORE(&others, card - used(root) - 10000);
        CHECK(play(6) == 0);
        CHECK(count(".kdg") == 0 && count(".rep") == 0 && count(".run") == 0 && told == 1);
        ASTORE(&others, 0);             /* and gives it back: the next session is logged again */
        diag_session_end("done");
        begin();
        CHECK(play(1) == 0 && count(".kdg") == 1 && told == 1);
    }
    CHECK(!old || there("photo.jpg"));
    diag_session_end("done");
    diag_shutdown();
    CHECK(save_game());
    return 0;
}
