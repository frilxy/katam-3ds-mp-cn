// The list of saves against a simple model of what it must hold: saves_test <scratch folder, gets emptied>
// The files that write are compiled with cut.h, so the power can go before every single change on the card.
#define CUT_TEST
#include "cut.h"
#include "../source/savelist.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

#define SIZE KATAM_SAVE_SIZE
int cut_after;
bool cut_only_full;
static unsigned checks, wrong;
#define CHECK(c) (checks++, (c) ? (void)0 : (void)(wrong++ < 20 && printf("FAIL line %d: %s\n", __LINE__, #c)))

static uint32_t seed = 1;
static uint32_t rnd(uint32_t n) {
    seed = seed * 1103515245u + 12345u;
    return (seed >> 16) % n;
}

// --- Games -----------------------------------------------------------------------------

enum { PART = 788, FILES = 24, CHESTS = 0x2DE, SHARDS = CHESTS + 16, STORY = 0x30A };
static void sum(uint8_t *at, int n) {
    unsigned s = 0;
    for (int i = 0; i < n; i += 2) s += at[8 + i] | (unsigned)at[9 + i] << 8;
    const unsigned w[4] = {s, ~s, ~s + 1, 0};
    for (int i = 0; i < 4; i++) at[2 * i] = (uint8_t)w[i], at[2 * i + 1] = (uint8_t)(w[i] >> 8);
}
// Puts a game into a file. n tells it from all others; chests and shards are to be found again.
static void game(uint8_t *image, int file, unsigned n, int chests, int shards) {
    katam_save_repair(image);
    uint8_t *at = image + FILES + 2 * PART * file, *d = at + 8;
    memset(d, 0, PART - 8);
    d[STORY] = 100;
    d[0x24] = (uint8_t)n, d[0x25] = (uint8_t)(n >> 8), d[0x26] = (uint8_t)(n >> 16), d[0x27] = 1;
    for (int i = 0; i < chests; i++) d[CHESTS + i / 8] |= (uint8_t)(1 << i % 8);
    for (int i = 0; i < shards; i++) d[SHARDS] |= (uint8_t)(1 << i);
    sum(at, PART - 8);
    memcpy(at + PART, at, PART);
}
static unsigned number(const uint8_t *image, int file) { // 0: none
    const uint8_t *d = image + FILES + 2 * PART * file + 8;
    return d[0x27] == 1 ? d[0x24] | (unsigned)d[0x25] << 8 | (unsigned)d[0x26] << 16 : 0;
}
static void spoil(uint8_t *image, int file) { image[FILES + 2 * PART * file + 40] ^= 1, image[FILES + 2 * PART * file + PART + 40] ^= 1; }

// --- Files -----------------------------------------------------------------------------

static char base[80];
static void wipe(void) {
    char c[200];
    snprintf(c, sizeof c, "rm -rf '%s'/* 2>/dev/null", base);
    if (system(c)) {}
}
static void put(const char *path, const void *data, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(data, 1, n, f) != n) printf("cannot write %s\n", path), exit(1);
    fclose(f);
}
static uint32_t tree(const char *dir) { // everything in a folder, names and contents
    static uint8_t buf[1 << 17];
    uint32_t all = 0;
    DIR *d = opendir(dir);
    for (struct dirent *e; d && (e = readdir(d));) {
        char p[400];
        struct stat st;
        if (e->d_name[0] == '.') continue;
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (stat(p, &st)) continue;
        uint32_t one = save_crc(e->d_name, strlen(e->d_name));
        if (S_ISDIR(st.st_mode)) {
            one ^= tree(p) * 3;
        } else {
            FILE *f = fopen(p, "rb");
            one = one * 31 + save_crc(buf, fread(buf, 1, sizeof buf, f));
            fclose(f);
        }
        all += one;
    }
    if (d) closedir(d);
    return all;
}

typedef struct { char dir[100], single[100], hosted[100], joined[100]; OldSaves old; } Card;
static void card(Card *c, int n) {
    char p[100];
    snprintf(p, sizeof p, "%s/%d", base, n);
    mkdir(p, 0777);
    snprintf(c->dir, 100, "%s/%d/saves", base, n);
    snprintf(c->single, 100, "%s/%d/single.sav", base, n);
    snprintf(c->hosted, 100, "%s/%d/online.sav", base, n);
    snprintf(c->joined, 100, "%s/%d/online-guest.sav", base, n);
    c->old = (OldSaves){c->single, c->hosted, c->joined};
}

static uint8_t im[SIZE], im2[SIZE];
static const uint8_t *image_of(unsigned n) { // one game, in the first file
    memset(im2, 0xFF, SIZE);
    game(im2, 0, n, (int)(n % 85), (int)(n % 9));
    return im2;
}
static SaveList list, other;

static unsigned game_in(const Card *c, int id) { return savelist_load(c->dir, id, im) == SAVE_DONE ? number(im, 0) : 0; }

// --- One thing after another -------------------------------------------------------------

static void test_simple(void) {
    Card c;
    SaveEntry e, made;
    const char *why;
    wipe(), card(&c, 1);
    savelist_look(c.dir, &c.old, &list);
    CHECK(!list.count && !list.unreadable && !list.incomplete && list.next_id == 1);
    savelist_new(&list, &e);
    CHECK(!strcmp(e.name, "Save 1") && e.id == 1);
    snprintf(e.who, sizeof e.who, "Ann, Ben and Cleo"), e.when = 1798000000;
    CHECK(savelist_write(c.dir, &e, image_of(12345)));
    savelist_look(c.dir, &c.old, &list);
    CHECK(list.count == 1 && list.entry[0].id == 1 && list.entry[0].chests == 12345 % 85 && list.entry[0].shards == 12345 % 9 && !list.entry[0].damaged);
    CHECK(!memcmp(list.entry[0].treasures, image_of(12345) + FILES + 8 + CHESTS, KATAM_SAVE_TREASURES) && list.entry[0].treasures[0] == 0xFF);
    CHECK(!strcmp(list.entry[0].who, "Ann, Ben and Cleo") && list.entry[0].when == 1798000000 && game_in(&c, 1) == 12345);
    for (int i = KATAM_SAVE_USED; i < SIZE; i++) CHECK(im[i] == 0xFF); // no names reach the game or the network
    CHECK(savelist_rename(c.dir, 1, "ABCDEFGHIJKLMNOP") == SAVE_DONE && savelist_rename(c.dir, 1, "ABCDEFGHIJKLMNOPQ") != SAVE_DONE);
    savelist_look(c.dir, &c.old, &list);
    CHECK(!strcmp(list.entry[0].name, "ABCDEFGHIJKLMNOP") && list.entry[0].when == 1798000000 && game_in(&c, 1) == 12345);
    CHECK(savelist_copy(c.dir, &list, 1, &made) == SAVE_DONE && made.id == 2 && !strcmp(made.name, "ABCDEFGHIJKL (2)"));
    CHECK(savelist_copy(c.dir, &list, 1, &made) == SAVE_NOT_WRITTEN); // the list is out of date, and the number taken
    savelist_look(c.dir, &c.old, &list);
    CHECK(list.count == 2 && list.entry[0].id == 2 && game_in(&c, 2) == 12345);
    CHECK(savelist_copy(c.dir, &list, 2, &made) == SAVE_DONE && !strcmp(made.name, "ABCDEFGHIJKL (3)"));
    CHECK(savelist_delete(c.dir, 3) && savelist_delete(c.dir, 1) && !savelist_delete(c.dir, 1) && !savelist_delete(c.dir, 7));
    savelist_look(c.dir, &c.old, &list);
    CHECK(list.count == 1 && list.entry[0].id == 2 && list.next_id == 4); // the number of a deleted one is not used again
    char p[200], q[200];
    snprintf(p, sizeof p, "%s/deleted/save-0001.sav", c.dir), snprintf(q, sizeof q, "%s/save-0001.sav", c.dir);
    CHECK(rename(p, q) == 0); // put back by hand
    savelist_look(c.dir, &c.old, &list);
    CHECK(list.count == 2 && game_in(&c, 1) == 12345);
    // Names
    CHECK(savelist_name_ok("Ann & Ben!", &why) && !savelist_name_ok("", &why) && !savelist_name_ok(" a", &why) && !savelist_name_ok("a/b", &why) && *why);
    // Damaged, short, unknown
    snprintf(p, sizeof p, "%s/save-0009.sav", c.dir), put(p, "short", 5);
    memcpy(im, image_of(77), SIZE), spoil(im, 0);
    snprintf(p, sizeof p, "%s/save-0008.sav", c.dir), put(p, im, SIZE);
    snprintf(p, sizeof p, "%s/save-0007.sav", c.dir), put(p, image_of(78), SIZE); // from somewhere else, without our part
    snprintf(p, sizeof p, "%s/._save-0006.sav", c.dir), put(p, "x", 1);
    savelist_look(c.dir, &c.old, &list);
    CHECK(list.count == 5 && list.entry[savelist_find(&list, 9)].damaged && list.entry[savelist_find(&list, 8)].damaged && list.next_id == 10);
    CHECK(!strcmp(list.entry[savelist_find(&list, 7)].name, "Save 7") && game_in(&c, 7) == 78);
    CHECK(savelist_load(c.dir, 8, im) == SAVE_IS_DAMAGED && savelist_load(c.dir, 9, im) == SAVE_IS_DAMAGED && savelist_load(c.dir, 5, im) == SAVE_NOT_READ);
    CHECK(savelist_copy(c.dir, &list, 8, &made) == SAVE_IS_DAMAGED && savelist_delete(c.dir, 8));
    snprintf(p, sizeof p, "%s/save-0007.sav.bak", c.dir), put(p, image_of(79), SIZE); // left by an interrupted write
    snprintf(p, sizeof p, "%s/save-0007.sav.new", c.dir), put(p, image_of(80), SIZE);
    CHECK(savelist_delete(c.dir, 7));
    savelist_look(c.dir, &c.old, &list);
    CHECK(savelist_find(&list, 7) < 0 && list.count == 3);
    // Two games in one save, and a damaged file beside a good one
    game(im, 0, 501, 3, 1), game(im, 1, 502, 4, 2), game(im, 2, 503, 5, 3);
    snprintf(p, sizeof p, "%s/save-0010.sav", c.dir), put(p, im, SIZE);
    spoil(im, 1);
    snprintf(p, sizeof p, "%s/save-0011.sav", c.dir), put(p, im, SIZE);
    memset(im, 0xFF, SIZE), game(im, 2, 504, 0, 0);
    snprintf(p, sizeof p, "%s/save-0012.sav", c.dir), put(p, im, SIZE);
    savelist_look(c.dir, &c.old, &list);
    unsigned got[600] = {0};
    for (int i = 0; i < list.count; i++) got[game_in(&c, list.entry[i].id) % 600]++;
    CHECK(got[501] == 2 && got[502] == 1 && got[503] == 2 && got[504] == 1 && !list.incomplete);
    int n = list.count;
    uint32_t t = tree(c.dir);
    savelist_look(c.dir, &c.old, &list);
    CHECK(list.count == n && tree(c.dir) == t); // looking again changes nothing
    snprintf(p, sizeof p, "%s/deleted/save-0011.sav", c.dir);
    CHECK(access(p, 0) == 0); // the damaged one as it was
    // A new game that was not played yet, and what a session begins with
    memset(im, 0xFF, SIZE);
    CHECK(!save_has_game(im) && save_has_game(image_of(5)));
    CHECK(save_for_session(im) && save_is_ready(im, SIZE, im2) && !save_is_ready(im, SIZE - 1, im2) && !save_is_ready(image_of(5), SIZE, im));
    // Folder that cannot be read: nothing new may be made
    snprintf(p, sizeof p, "chmod 000 '%s'", c.dir);
    if (system(p) == 0 && getuid()) {
        savelist_look(c.dir, &c.old, &list);
        CHECK(list.unreadable && savelist_copy(c.dir, &list, 1, &made) != SAVE_DONE);
        snprintf(p, sizeof p, "chmod 700 '%s'", c.dir);
        if (system(p)) {}
    }
}

static void test_many(void) {
    Card c;
    SaveEntry e = {0};
    wipe(), card(&c, 1);
    for (int i = 1; i <= 230; i++) {
        e.id = i, e.order = (uint32_t)(i * 37 % 1009);
        snprintf(e.name, sizeof e.name, "S%d", i);
        CHECK(savelist_write(c.dir, &e, image_of((unsigned)i)));
        if (i != 30 && i != 230) continue;
        savelist_look(c.dir, NULL, &list);
        CHECK(list.count == (i < SAVES_MAX ? i : SAVES_MAX) && list.next_id == i + 1);
        for (int k = 1; k < list.count; k++) CHECK(list.entry[k - 1].order > list.entry[k].order);
    }
    uint32_t most = list.entry[0].order, least = list.entry[list.count - 1].order;
    int above = 0;
    for (int i = 1; i <= 230; i++) above += (uint32_t)(i * 37 % 1009) >= least;
    CHECK(above == SAVES_MAX && list.next_order == most + 1); // those played last
}

static void old_files(const Card *c, unsigned a, unsigned b, unsigned d, unsigned hosted, unsigned joined) {
    memset(im, 0xFF, SIZE);
    if (a) game(im, 0, a, 1, 0);
    if (b) game(im, 1, b, 2, 0);
    if (d) game(im, 2, d, 3, 0);
    put(c->single, im, SIZE);
    if (hosted) put(c->hosted, image_of(hosted), SIZE);
    if (joined) put(c->joined, image_of(joined), SIZE);
}

static void test_old(void) {
    Card c;
    wipe(), card(&c, 1);
    old_files(&c, 11, 0, 13, 21, 22);
    char p[200];
    snprintf(p, sizeof p, "%s/1/online.info", base);
    put(p, "katam save info 1\nnames=Ann, Ben and Cleo\nx=1\n", 47);
    uint32_t a = 0, before = tree(base);
    savelist_look(c.dir, &c.old, &list);
    CHECK(list.count == 4 && !strcmp(list.entry[0].name, "Hosted game") && !strcmp(list.entry[1].name, "Joined game") && !strcmp(list.entry[2].name, "File 1") &&
          !strcmp(list.entry[3].name, "File 3"));
    CHECK(!strcmp(list.entry[0].who, "Ann, Ben and Cleo") && !list.entry[2].who[0] && list.entry[0].when > 1700000000);
    CHECK(game_in(&c, list.entry[0].id) == 21 && game_in(&c, list.entry[1].id) == 22 && game_in(&c, list.entry[2].id) == 11 && game_in(&c, list.entry[3].id) == 13);
    a = tree(c.dir);
    savelist_look(c.dir, &c.old, &list);
    CHECK(list.count == 4 && tree(c.dir) == a);
    CHECK(savelist_delete(c.dir, list.entry[3].id)); // does not come back
    savelist_look(c.dir, &c.old, &list);
    CHECK(list.count == 3);
    old_files(&c, 11, 0, 14, 21, 22); // progress in the earlier version
    savelist_look(c.dir, &c.old, &list);
    CHECK(list.count == 4 && game_in(&c, list.entry[0].id) == 14 && !strcmp(list.entry[0].name, "File 3"));
    old_files(&c, 11, 0, 13, 21, 22);
    char cmd[300];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", c.dir);
    CHECK(system(cmd) == 0 && tree(base) == before); // the old files are as they were
    // Two that have only just begun hold the same bytes, and are two games. Hosted and joined with the same bytes are one.
    old_files(&c, 0, 0, 0, 31, 31);
    memset(im, 0xFF, SIZE), game(im, 0, 9, 0, 0), game(im, 1, 9, 0, 0), put(c.single, im, SIZE);
    savelist_look(c.dir, &c.old, &list);
    CHECK(list.count == 3);
    // An interrupted write of the earlier version is only read
    wipe(), card(&c, 1);
    snprintf(p, sizeof p, "%s.bak", c.single), put(p, image_of(41), SIZE);
    before = tree(base);
    savelist_look(c.dir, &c.old, &list);
    CHECK(list.count == 1 && game_in(&c, list.entry[0].id) == 41 && access(p, 0) == 0 && access(c.single, 0) != 0);
    // Damaged ones stay where they are
    wipe(), card(&c, 1);
    old_files(&c, 51, 52, 0, 53, 0);
    memset(im, 0xFF, SIZE), game(im, 0, 51, 0, 0), game(im, 1, 52, 0, 0), spoil(im, 0), put(c.single, im, SIZE);
    put(c.hosted, "short", 5);
    savelist_look(c.dir, &c.old, &list);
    CHECK(list.count == 1 && game_in(&c, list.entry[0].id) == 52);
}

// --- The power goes, once or twice, or the card is full -------------------------------------------

enum { DO_WRITE, DO_FIRST, DO_RENAME, DO_COPY, DO_DELETE, DO_LOOK_OLD, DO_DIVIDE, DO_COUNT };
static Card cc;
static void before(int what) {
    SaveEntry e = {.id = 1, .order = 5, .name = "One"};
    wipe(), card(&cc, 1);
    if (!savelist_write(cc.dir, &e, image_of(1001))) exit(1);
    e = (SaveEntry){.id = 2, .order = 6, .name = "Two"};
    if (!savelist_write(cc.dir, &e, image_of(1002))) exit(1);
    if (what == DO_LOOK_OLD) old_files(&cc, 1011, 1012, 0, 1013, 1014);
    if (what != DO_DIVIDE) return;
    memcpy(im, image_of(1002), SIZE), game(im, 1, 1021, 0, 0), game(im, 2, 1022, 0, 0);
    char p[200];
    snprintf(p, sizeof p, "%s/save-0002.sav", cc.dir), put(p, im, SIZE);
}
static bool step(int what) { // what the app does: with a list that is up to date
    SaveEntry e = {.id = 1, .order = 7, .name = "One"}, made;
    const OldSaves *old = what == DO_LOOK_OLD ? &cc.old : NULL;
    if (what < DO_LOOK_OLD) {
        int was = cut_after;
        cut_after = 0, savelist_look(cc.dir, NULL, &list), cut_after = was;
    }
    switch (what) {
    case DO_WRITE: return savelist_write(cc.dir, &e, image_of(2001));
    case DO_FIRST: savelist_new(&list, &e); return savelist_write(cc.dir, &e, image_of(2003));
    case DO_RENAME: return savelist_rename(cc.dir, 1, "New name") == SAVE_DONE;
    case DO_COPY: return savelist_copy(cc.dir, &list, 1, &made) == SAVE_DONE;
    case DO_DELETE: return savelist_delete(cc.dir, 1);
    default: savelist_look(cc.dir, old, &list); return !list.incomplete;
    }
}
static int cut_step(int what, int cut) { // 9: the power went
    fflush(stdout);
    pid_t p = fork();
    if (!p) cut_after = cut, _exit(step(what) ? 0 : 1);
    int st;
    waitpid(p, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : 99;
}
static int have(unsigned n) {
    int k = 0;
    for (int i = 0; i < list.count; i++) k += game_in(&cc, list.entry[i].id) == n;
    return k;
}
static bool holds(int what, bool done) {
    savelist_look(cc.dir, what == DO_LOOK_OLD ? &cc.old : NULL, &list); // the next start
    bool ok = !list.unreadable && !list.incomplete && have(1002) == 1;
    for (int i = 0; i < list.count; i++) ok &= !list.entry[i].damaged;
    const SaveEntry *one = savelist_find(&list, 1) < 0 ? NULL : &list.entry[savelist_find(&list, 1)];
    switch (what) {
    case DO_WRITE: return ok && list.count == 2 && have(1001) + have(2001) == 1 && !strcmp(one->name, "One") && (!done || have(2001));
    case DO_FIRST: return ok && have(1001) == 1 && list.count == 2 + have(2003) && have(2003) <= 2 && (!done || have(2003));
    case DO_RENAME: return ok && list.count == 2 && have(1001) == 1 && (!strcmp(one->name, "New name") || (!done && !strcmp(one->name, "One")));
    case DO_COPY: return ok && list.count == 1 + have(1001) && have(1001) >= 1 && have(1001) <= 3 && (!done || have(1001) >= 2);
    case DO_DELETE: return ok && list.count == 1 + have(1001) && (!done || !have(1001)) &&
                           (have(1001) || (snprintf((char *)im2, 200, "%s/deleted/save-0001.sav", cc.dir) && access((char *)im2, 0) == 0));
    case DO_LOOK_OLD: return ok && list.count == 6 && have(1001) == 1 && have(1011) == 1 && have(1012) == 1 && have(1013) == 1 && have(1014) == 1;
    default: return ok && list.count == 4 && have(1001) == 1 && have(1021) == 1 && have(1022) == 1;
    }
}
static void test_cuts(void) {
    int cuts = 0, runs = 0, bad = 0;
    for (int what = 0; what < DO_COUNT; what++)
        for (int first = 1, r1 = 9; r1 == 9; first++)
            for (int second = 0, r2 = 9; r2 == 9; second++) {
                before(what);
                r1 = cut_step(what, first);
                r2 = second && r1 == 9 ? cut_step(what, second) : second ? 0 : 9;
                runs++, cuts += (r1 == 9) + (second && r2 == 9);
                bool ok = holds(what, r1 == 0 || (second && r2 == 0));
                if (!ok && bad++ < 9) printf("action %d, cut %d then %d (%d, %d)\n", what, first, second, r1, r2);
                CHECK(ok && first < 90 && second < 90);
            }
    printf("power cuts: %d runs, %d cuts\n", runs, cuts);
    // The card is full or locked from the n-th change on: it says so, and nothing is lost or half there.
    for (int what = 0; what < DO_COUNT; what++)
        for (int from = 1, more = 1; more; from++) {
            before(what);
            cut_only_full = true, cut_after = from;
            bool said = step(what);
            more = cut_after == 1;
            cut_after = 0, cut_only_full = false;
            const uint32_t left = tree(cc.dir);
            bool ok = holds(what, said) && (!said || tree(cc.dir) == left); // it is only done when nothing is left to do
            if (!ok) printf("full: action %d from %d on\n", what, from);
            CHECK(ok && from < 90);
        }
}

// --- Evenings with several consoles ----------------------------------------------------------------

typedef struct { int id; unsigned game; char name[SAVE_NAME_MAX + 1]; } Want;
typedef struct { Card c; Want want[60]; int wants, last; unsigned old_game; } Console;
static Console con[4];
static unsigned games = 5000;

static Want *wanted(Console *k, int id) {
    for (int i = 0; i < k->wants; i++) if (k->want[i].id == id) return &k->want[i];
    return NULL;
}
static bool as_wanted(Console *k) {
    savelist_look(k->c.dir, &k->c.old, &other);
    bool ok = other.count == k->wants && !other.unreadable && !other.incomplete;
    for (int i = 0; i < k->wants && ok; i++) {
        int at = savelist_find(&other, k->want[i].id);
        ok = at >= 0 && game_in(&k->c, k->want[i].id) == k->want[i].game && !strcmp(other.entry[at].name, k->want[i].name);
    }
    return ok && (!k->last || (other.count && other.entry[0].id == k->last));
}

static void test_evenings(int rounds) {
    int sessions = 0, lost_host = 0;
    wipe();
    memset(con, 0, sizeof con);
    for (int i = 0; i < 4; i++) card(&con[i].c, i);
    for (int r = 0; r < rounds; r++) {
        int who = (int)rnd(4), what = (int)rnd(12);
        Console *k = &con[who];
        Want *w = k->wants ? &k->want[rnd((uint32_t)k->wants)] : NULL;
        uint32_t rest[4];
        for (int i = 0; i < 4; i++) rest[i] = tree(con[i].c.dir);
        savelist_look(k->c.dir, &k->c.old, &list);
        if (what < 6) { // plays alone or hosts, 1 to 3 guests; the game saves a few times; anybody may leave at any time
            const bool online = what < 4, fresh = !w || (k->wants < 55 && rnd(3) == 0);
            SaveEntry e;
            if (fresh) savelist_new(&list, &e), memset(im, 0xFF, SIZE);
            else e = list.entry[savelist_find(&list, w->id)], CHECK(savelist_load(k->c.dir, w->id, im) == SAVE_DONE), e.order = list.next_order;
            if (online) CHECK(save_for_session(im) && save_is_ready(im, SIZE, im2));
            int saves = (int)rnd(4), stop = online && rnd(3) == 0 ? (int)rnd(4) : 9; // stop: the host is gone from here on
            unsigned now = fresh ? 0 : w->game;
            for (int s = 0; s < saves; s++) {
                unsigned next = ++games;
                if (s >= stop) continue; // the others play on, and nobody writes
                CHECK(savelist_write(k->c.dir, &e, image_of(next)));
                now = next;
            }
            sessions++, lost_host += stop < saves;
            if (now && fresh) k->want[k->wants] = (Want){.id = e.id}, w = &k->want[k->wants++], strcpy(w->name, e.name);
            if (now && saves && stop) w->game = now, k->last = e.id;
        } else if (what == 6 && w) {
            char name[SAVE_NAME_MAX + 1];
            snprintf(name, sizeof name, "N%u", rnd(1000));
            CHECK(savelist_rename(k->c.dir, w->id, name) == SAVE_DONE);
            strcpy(w->name, name);
        } else if (what == 7 && w && k->wants < 55) {
            SaveEntry made;
            CHECK(savelist_copy(k->c.dir, &list, w->id, &made) == SAVE_DONE && !wanted(k, made.id));
            Want n = {.id = made.id, .game = w->game};
            strcpy(n.name, made.name);
            for (int i = 0; i < k->wants; i++) CHECK(strcmp(k->want[i].name, made.name) != 0);
            k->want[k->wants++] = n, k->last = made.id;
        } else if (what == 8 && w && k->wants > 1) {
            if (k->last == w->id) k->last = 0;
            CHECK(savelist_delete(k->c.dir, w->id));
            *w = k->want[--k->wants];
        } else if (what == 9 && k->wants < 55) { // version 11 in between
            memset(im, 0xFF, SIZE), game(im, 0, k->old_game = ++games, 1, 0), put(k->c.single, im, SIZE);
            savelist_look(k->c.dir, &k->c.old, &list);
            const SaveEntry *e = &list.entry[0];
            CHECK(game_in(&k->c, e->id) == k->old_game && !wanted(k, e->id));
            Want n = {.id = e->id, .game = k->old_game};
            strcpy(n.name, e->name), k->want[k->wants++] = n, k->last = e->id;
        } else if (what == 10 && w && k->wants < 55) { // somebody begins FILE 2 inside a save
            SaveEntry e = list.entry[savelist_find(&list, w->id)];
            memcpy(im, image_of(w->game), SIZE), game(im, 1, ++games, 0, 0);
            CHECK(savelist_write(k->c.dir, &e, im));
            savelist_look(k->c.dir, &k->c.old, &list);
            int found = 0;
            for (int i = 0; i < list.count; i++)
                if (game_in(&k->c, list.entry[i].id) == games) {
                    Want n = {.id = list.entry[i].id, .game = games};
                    strcpy(n.name, list.entry[i].name), k->want[k->wants++] = n, found++;
                }
            k->last = 0;
            CHECK(found == 1);
        }
        CHECK(as_wanted(k));
        for (int i = 0; i < 4; i++) CHECK(i == who || tree(con[i].c.dir) == rest[i]); // nothing of the others is touched
        if (wrong) { printf("round %d, console %d, action %d\n", r, who, what); return; }
    }
    printf("evenings: %d rounds, %d sessions, the host gone before the last save in %d\n", rounds, sessions, lost_host);
}

int main(int n, char **arg) {
    if (n < 2 || strlen(arg[1]) > 60) return 1;
    snprintf(base, sizeof base, "%s/saves_test", arg[1]);
    mkdir(arg[1], 0777), mkdir(base, 0777);
    if (n > 2) seed = (uint32_t)atoi(arg[2]);
    test_simple();
    test_many();
    test_old();
    test_cuts();
    test_evenings(n > 3 ? atoi(arg[3]) : 300);
    wipe(), rmdir(base);
    printf("%s: %u checks, %u wrong\n", wrong ? "FAIL" : "ok", checks, wrong);
    return wrong != 0;
}
