/* The log on an SD card with little space: it must never take the space the game needs for saving.
 *
 *   test_card small|reserve|filled|blind|wrong|faulty DIR
 *
 * The card is the folder DIR and has `card` bytes; `others` of them belong to files that are not really there. */
#undef write
#undef statvfs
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
static int blind, faulty, wrong, told;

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
static long space(void) { return card - RLOAD(&others) - used(root); }

ssize_t card_write(int fd, const void *p, size_t n)
{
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

int main(int argc, char **argv)
{
    if (argc < 3) return 2;
    #define IS(x) (!strcmp(argv[1], x))
    snprintf(root, sizeof root, "%s", argv[2]);
    snprintf(logs, sizeof logs, "%s/diag", root);
    mkdir(root, 0755);
    mkdir(logs, 0755);
    const struct diag_config c = { .dir = logs, .on_event = line, .slow_frame_us = 1000000000 };
    int old = !IS("small");
    if (old) {
        put("00001-game-0000000a.kdg", 300000);
        put("00002-game-0000000b.kdg", 300000);
        put("00002-game-0000000b.rep", 0);
        put("photo.jpg", 1000);         /* not ours */
    }
    if (IS("small")) card = 1000000;
    if (IS("reserve")) others = card - used(root) - WANTED - MARGIN - 400000;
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
        CHECK(!there("00001-game-0000000a.kdg"));       /* went for the new one */
        CHECK(there("00002-game-0000000b.kdg") && there("00002-game-0000000b.rep"));    /* a report does not */
        CHECK(count(".kdg") == 2 && count(".run") == 0);
        diag_report("too late");
        CHECK(play(1) == 0 && diag_report_status() == DIAG_REPORT_FAILED);
        diag_session_end("done");
        begin();
        CHECK(play(3) == 0 && told == 1 && least >= WANTED);
        CHECK(there("00002-game-0000000b.kdg") && count(".kdg") == 2);  /* replaced the last one */
    } else if (IS("faulty")) {          /* deleting would not help */
        ASTORE(&faulty, 1);
        play(4);
        CHECK(there("00001-game-0000000a.kdg") && there("00002-game-0000000b.kdg"));
        ASTORE(&faulty, 0);
    } else {                            /* something else takes the rest of the card */
        CHECK(count(".kdg") == 3);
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
