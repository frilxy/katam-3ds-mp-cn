// Host tests for everything in source/ that needs no console.
//   test_main <scratch dir>          run all tests
//   test_main --tile <in> <out>      tile a raw 240x160 BGR555 picture (check_tiles.py)
#include "../source/app.h"
#include "../source/audio_ring.h"
#include "../source/config.h"
#include "../source/fade.h"
#include "../source/files.h"
#include "../source/combo.h"
#include "../source/logring.h"
#include "../source/keys.h"
#include "../source/menu.h"
#include "../source/pacing.h"
#include "../source/paints.h"
#include "../source/romread.h"
#include "../source/savelist.h"
#include "../source/dropped.h"
#include "../source/waiting.h"
#include "../source/savetrack.h"
#include "../source/sha1.h"
#include "../source/update.h"
#include "../source/video_conv.h"
#include <arpa/inet.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <dirent.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

static unsigned long checks;
#define CHECK(c)                                                                                                       \
    do {                                                                                                               \
        checks++;                                                                                                      \
        if (!(c)) {                                                                                                    \
            printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #c);                                                      \
            exit(1);                                                                                                   \
        }                                                                                                              \
    } while (0)

static uint32_t seed = 20240601;
static uint32_t rnd(uint32_t below) {
    seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
    return seed % below;
}

static void test_sha1(void) {
    static const struct { const char *text; int repeat; const char *hex; } v[] = { // FIPS 180 examples
        {"", 1, "da39a3ee5e6b4b0d3255bfef95601890afd80709"},
        {"abc", 1, "a9993e364706816aba3e25717850c26c9cd0d89d"},
        {"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 1, "84983e441c3bd26ebaae4aa1f95129e5e54670f1"},
        {"a", 1000000, "34aa973cd4c4daa4f61eeb2bdbad27316534016f"},
    };
    uint8_t d[20], e[20], buf[1000];
    for (size_t i = 0; i < sizeof v / sizeof *v; i++) {
        Sha1 s;
        char hex[41];
        sha1_init(&s);
        for (int r = 0; r < v[i].repeat; r++) sha1_update(&s, v[i].text, strlen(v[i].text));
        sha1_final(&s, d);
        for (int b = 0; b < 20; b++) snprintf(hex + b * 2, 3, "%02x", d[b]);
        CHECK(!strcmp(hex, v[i].hex));
    }
    for (int round = 0; round < 3000; round++) { // any split gives the same digest
        size_t len = rnd(sizeof buf + 1);
        for (size_t i = 0; i < len; i++) buf[i] = (uint8_t)rnd(256);
        Sha1 a, b;
        sha1_init(&a), sha1_init(&b);
        sha1_update(&a, buf, len);
        for (size_t at = 0; at < len;) {
            size_t n = rnd(150);
            if (n > len - at) n = len - at;
            sha1_update(&b, buf + at, n);
            at += n;
        }
        sha1_final(&a, d), sha1_final(&b, e);
        CHECK(!memcmp(d, e, 20));
    }
}

static void unhex(const char *hex, uint8_t out[20]) {
    for (int i = 0; i < 20; i++) {
        unsigned v;
        CHECK(sscanf(hex + i * 2, "%2x", &v) == 1);
        out[i] = (uint8_t)v;
    }
}

static void test_roms(void) {
    const RomInfo *info;
    uint8_t h[20], none[20] = {0};
    char msg[256];
    int supported = 0;
    for (int i = 0; i < rom_table_count; i++) {
        const RomInfo *r = &rom_table[i];
        CHECK(strlen(r->sha1) == 40 && strspn(r->sha1, "0123456789abcdef") == 40);
        CHECK(strlen(r->code) == 4 && r->size <= ROM_SIZE_MAX);
        supported += r->supported;
        unhex(r->sha1, h);
        CHECK(rom_identify(r->size, h, (const uint8_t *)r->code, &info) == (r->supported ? ROM_OK : ROM_UNSUPPORTED));
        CHECK(info == r);
        CHECK(rom_identify(r->size, none, (const uint8_t *)r->code, &info) == ROM_ALTERED && info == r);
        CHECK(rom_identify(r->size - 1, none, (const uint8_t *)r->code, &info) == ROM_WRONG_SIZE && info == r);
        if (!r->supported) {
            rom_message(ROM_UNSUPPORTED, r, msg, sizeof msg);
            CHECK(strstr(msg, r->name) != NULL);
        }
    }
    CHECK(supported >= 1);
    CHECK(rom_identify(16777216, none, (const uint8_t *)"\xff\0zz", &info) == ROM_UNKNOWN && !info);
    for (int s = ROM_OK; s <= ROM_UNKNOWN; s++)
        for (int i = -1; i < rom_table_count; i++) {
            rom_message((RomStatus)s, i < 0 ? NULL : &rom_table[i], msg, sizeof msg);
            CHECK(strlen(msg) >= 3 && strlen(msg) < sizeof msg - 1 && !strcmp(msg + strlen(msg) - 3, "。"));
        }
}

static void test_netaddr(void) {
    static const char *const good[][2] = {
        {"1.2.3.4", "1.2.3.4"}, {"  203.0.113.5:27885 ", "203.0.113.5"}, {"223.255.255.255:65535", "223.255.255.255:65535"},
        {"127.0.0.1:1", "127.0.0.1:1"}, {"10.0.0.0", "10.0.0.0"}};
    static const char *const bad[] = {"", " ", "1", "1.2.3", "1.2.3.", "1.2.3.4.", "1.2.3.4.5", "256.1.1.1", "1.2.3.256",
        "01.2.3.4", "1.2.3.00", "1.2.3.4:", "1.2.3.4:0", "1.2.3.4:65536", "1.2.3.4:080", "1.2.3.4:123456", "-1.2.3.4", "1..2.3",
        "1.2.3.4 5", "1. 2.3.4", "a.b.c.d", "0.0.0.0", "224.0.0.1", "255.255.255.255", "1.2.3.4:1:2", "1.2.3.4294967300", "::1"};
    const char *why;
    char text[NETADDR_TEXT_MAX];
    NetAddr a, b;
    for (size_t i = 0; i < sizeof good / sizeof *good; i++) {
        CHECK(netaddr_parse(good[i][0], &a, &why));
        netaddr_format(&a, text);
        CHECK(!strcmp(text, good[i][1]));
    }
    CHECK(netaddr_parse("1.2.3.4", &a, &why) && a.port == 27885);
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        b = a;
        CHECK(!netaddr_parse(bad[i], &a, &why) && *why && !memcmp(&a, &b, sizeof a));
    }
    static const char alphabet[] = "0123456789012345678901234567890123456789......:: -a\xff";
    unsigned accepted = 0;
    for (int i = 0; i < 2000000; i++) { // against inet_pton, from a buffer of exactly the right size
        char s[32];
        size_t len;
        if (rnd(2)) {
            len = (size_t)snprintf(s, sizeof s, "%u.%u.%u.%u:%u", rnd(300), rnd(300), rnd(300), rnd(300), rnd(70000));
            if (rnd(2)) *strchr(s, ':') = 0, len = strlen(s);
            for (uint32_t m = rnd(3); m && len; m--) s[rnd((uint32_t)len)] = alphabet[rnd(sizeof alphabet - 1)];
        } else {
            len = rnd(24);
            for (size_t k = 0; k < len; k++) s[k] = alphabet[rnd(sizeof alphabet - 1)];
            s[len] = 0;
        }
        char *exact = malloc(len + 1);
        memcpy(exact, s, len + 1);
        bool ok = netaddr_parse(exact, &a, &why);
        free(exact);

        char *p = s;
        while (*p == ' ') p++;
        for (size_t e = strlen(p); e && p[e - 1] == ' ';) p[--e] = 0;
        unsigned long port = NETADDR_DEFAULT_PORT;
        bool want = true;
        char *colon = strchr(p, ':');
        if (colon) {
            *colon++ = 0;
            size_t d = strspn(colon, "0123456789");
            port = strtoul(colon, NULL, 10);
            want = d && d <= 5 && !colon[d] && *colon != '0' && port <= 65535;
        }
        uint8_t ip[4];
        want = want && inet_pton(AF_INET, p, ip) == 1 && ip[0] != 0 && ip[0] < 224;
        for (char *q = p; want && *q; q++) // some inet_pton versions allow leading zeros
            if (*q == '0' && (q == p || q[-1] == '.') && q[1] >= '0' && q[1] <= '9') want = false;
        CHECK(ok == want);
        if (ok) {
            accepted++;
            CHECK(!memcmp(a.ip, ip, 4) && a.port == port);
            netaddr_format(&a, text);
            CHECK(netaddr_parse(text, &b, &why) && !memcmp(&a, &b, sizeof a));
        }
    }
    CHECK(accepted > 10000);
}

static void test_nametag(void) {
    const char *why;
    CHECK(nametag_valid("A", &why) && nametag_valid("a-Z_0. 9", &why) && nametag_valid("123456789012", &why));
    CHECK(!nametag_valid("", &why) && !nametag_valid("1234567890123", &why));
    CHECK(!nametag_valid(" a", &why) && !nametag_valid("a ", &why) && !nametag_valid(" ", &why));
    CHECK(nametag_valid("星之卡比", &why) && nametag_valid("小卡比", &why) && nametag_valid("A星b", &why));
    CHECK(!nametag_valid("星之卡比大", &why) && !nametag_valid("星之卡比A", &why));
    CHECK(!nametag_valid(" 星", &why) && !nametag_valid("星 ", &why));
    CHECK(!nametag_valid("\xe4\xbc\xb1", &why) && !nametag_valid("\xf0\xa0\xae\xb7", &why));
    CHECK(!nametag_valid("\xe5\xb0", &why) && !nametag_valid("\xc0\xaf", &why));
    CHECK(name_letters("星之卡比") == 4 && name_letters("小卡比") == 3 && name_letters("小 卡") == 2);
    for (int c = 1; c < 256; c++) {
        char s[4] = {'x', (char)c, 'y', 0};
        bool want = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr(" -_.", c);
        CHECK(nametag_valid(s, &why) == want && (want || *why));
    }
    const Rect pics[] = {{80, 40, 240, 160}, {20, 0, 360, 240}};
    for (int k = 0; k < 2; k++) {
        Rect p = pics[k], r = nametag_place(120, 80, 40, 12, p);
        float s = p.w / 240;
        CHECK(fabsf(r.x + 20 - (p.x + 120.5f * s)) < 0.01f && fabsf(r.y + 14 - (p.y + 80 * s)) < 0.01f);
        for (int i = 0; i < 200000; i++) {
            float w = (float)rnd(200), h = (float)rnd(20);
            r = nametag_place((int)rnd(65536) - 32768, (int)rnd(65536) - 32768, w, h, p);
            CHECK(r.x >= p.x && r.y >= p.y && r.x + w <= p.x + p.w + 0.01f && r.y + h <= p.y + p.h + 0.01f);
        }
        CHECK(nametag_place(0, 0, 1000, 12, p).x == p.x);
    }
}

// The ROM is read in two parts that go first, then the rest. The reads go through the functions below, which
// note them, fail when told to, and stop the reading at a given place.
#define PIECES 80
static uint64_t fake_us;
static RomRead *reading;
static int naps, wake_after, reads, bad_read, bad_for, cancel_at, pause_at;
static bool threaded;
static struct { size_t at, n; } read_list[PIECES];
static uint64_t fake_clock(void) { return __atomic_add_fetch(&fake_us, 10, __ATOMIC_RELAXED); }
static void flag(bool *f, bool v) { __atomic_store_n(f, v, __ATOMIC_RELEASE); }
static void fake_nap(unsigned ms) {
    if (threaded) {
        usleep(ms > 20 ? 20 : ms);
        return;
    }
    fake_us += ms * 1000;
    if (++naps == wake_after) flag(&reading->paused, false);
}
static ssize_t test_read(int fd, void *to, size_t n) {
    int i = reads++;
    if (i == cancel_at) flag(&reading->cancelled, true);
    if (i == pause_at) flag(&reading->paused, true), wake_after = naps + 7;
    if (i >= bad_read && i < bad_read + bad_for) return -1;
    size_t at = (size_t)lseek(fd, 0, SEEK_CUR);
    ssize_t got = read(fd, to, n);
    if (got > 0 && i < PIECES) read_list[i].at = at, read_list[i].n = (size_t)got;
    return got;
}

static void *hash_thread(void *r) {
    rom_hash(r);
    return NULL;
}

// What the menu sees of it meanwhile: a stage never goes back, and its bytes are right and stay so.
static const uint8_t *right;
static bool watch_ok;
static void *watch_thread(void *arg) {
    RomRead *r = arg;
    RomStage was = ROM_AT_NOTHING;
    watch_ok = true;
    while (!__atomic_load_n(&r->over, __ATOMIC_ACQUIRE)) {
        RomStage now = __atomic_load_n(&r->stage, __ATOMIC_ACQUIRE);
        watch_ok &= now >= was;
        was = now;
        for (int p = 0; p < (int)now; p++)
            for (int i = 0; i < r->plan->part[p].count; i++) {
                RomRange x = r->plan->part[p].range[i];
                watch_ok &= !memcmp(r->to + x.at, right + x.at, x.size);
            }
        usleep(50);
    }
    return NULL;
}

static void read_it(const char *path, RomRead *r, bool threads) {
    reading = r, threaded = threads, naps = reads = 0;
    memset(read_list, 0, sizeof read_list);
    CHECK(rom_open(path, r) == ROM_OK);
    memset(r->to, 0, r->size);
    if (!threads) {
        rom_read(r);
        rom_hash(r);
    } else {
        pthread_t a, b;
        CHECK(!pthread_create(&a, NULL, hash_thread, r) && !pthread_create(&b, NULL, watch_thread, r));
        rom_read(r);
        CHECK(!pthread_join(a, NULL) && !pthread_join(b, NULL) && watch_ok);
    }
    CHECK(r->fd == -1 && (r->info != NULL) == (r->status == ROM_WRONG_SIZE));
}

static void put_rom(const char *path, const uint8_t *data, size_t size) {
    FILE *f = fopen(path, "wb");
    CHECK(f && fwrite(data, 1, size, f) == size && !fclose(f));
}

static void test_romread(const char *dir) {
    char path[600];
    const size_t size = 3 * ROM_PIECE + 12345;
    uint8_t *data = malloc(size), *to = malloc(size), want[20];
    static const RomRange art[] = {{0, 0x1000}, {0x5000, 0x3000}, {0x180000, 0x1000}},
                          sound[] = {{0x8000, 0x120000}, {0x300000, 0x3039}};          // begins where art ends, longer than a piece; at the end of the file
    RomPlan plan = {(uint32_t)size, {{art, 3, {0}}, {sound, 2, {0}}}};
    snprintf(path, sizeof path, "%s/rom.bin", dir);
    for (size_t i = 0; i < size; i++) data[i] = (uint8_t)rnd(256);
    memcpy(data + 0xAC, "B8KE", 4);
    Sha1 sha;
    sha1_init(&sha), sha1_update(&sha, data, size), sha1_final(&sha, want);
    for (int p = 0; p < 2; p++) {
        sha1_init(&sha);
        for (int i = 0; i < plan.part[p].count; i++) sha1_update(&sha, data + plan.part[p].range[i].at, plan.part[p].range[i].size);
        sha1_final(&sha, plan.part[p].sha1);
    }
    right = data;
    RomRead r = {.fd = -1};
    remove(path);
    CHECK(rom_open(path, &r) == ROM_MISSING && r.fd == -1);
    CHECK(rom_open(dir, &r) != ROM_OK && r.fd == -1);
    put_rom(path, data, 10);
    CHECK(rom_open(path, &r) == ROM_UNKNOWN && r.fd == -1); // far too small
    put_rom(path, data, size);
    const RomRead fresh = {.to = to, .plan = &plan, .clock_us = fake_clock, .nap = fake_nap, .read = test_read};
#define USUAL (r = fresh, bad_read = cancel_at = pause_at = -1, bad_for = wake_after = 0)

    // The game has another size, so ROM_WRONG_SIZE is what a complete file gives.
    int all = 0;
    for (int threads = 0; threads < 2; threads++) {
        USUAL;
        if (threads) r.slow_ms = 5;
        read_it(path, &r, threads);
        CHECK(r.status == ROM_WRONG_SIZE && !memcmp(to, data, size) && !memcmp(r.sha1, want, 20));
        CHECK(r.stage == ROM_AT_SOUND && !r.other && !r.retries && r.part_us[0] && r.part_us[1] > r.part_us[0] && r.all_us > r.part_us[1] && r.checked_us > 0);
        size_t sum = 0;
        for (int i = 0; i < reads; i++) {
            sum += read_list[i].n;
            for (int k = 0; k < i; k++) CHECK(read_list[k].at >= read_list[i].at + read_list[i].n || read_list[i].at >= read_list[k].at + read_list[k].n);
        }
        CHECK(sum == size && reads < PIECES); // nothing twice
        for (int i = 0; i < 3; i++) CHECK(read_list[i].at == art[i].at && read_list[i].n == art[i].size);
        CHECK(read_list[3].at == sound[0].at);
        all = reads;
    }
    // HOME or sleep, a read that is broken off, an error that stays, and the end of the program: at every read.
    for (int i = 0; i < all; i++) {
        USUAL, pause_at = i;
        read_it(path, &r, false);
        CHECK(r.status == ROM_WRONG_SIZE && !memcmp(to, data, size) && !memcmp(r.sha1, want, 20) && naps == (i + 1 < all ? 7 : naps));
        for (int threads = 0; threads < 2; threads++) {
            USUAL, bad_read = i, bad_for = 4;
            read_it(path, &r, threads);
            CHECK(r.status == ROM_WRONG_SIZE && r.retries == 4 && !memcmp(r.sha1, want, 20) && !memcmp(to, data, size) && r.stage == ROM_AT_SOUND);
            USUAL, bad_read = i, bad_for = 5;
            read_it(path, &r, threads);
            CHECK(r.status == ROM_UNREADABLE && r.retries == 4 && r.other && reads == i + 5);
            CHECK(r.stage == (i < 3 ? ROM_AT_NOTHING : i < 6 ? ROM_AT_ART : ROM_AT_SOUND));
            USUAL, cancel_at = i;
            read_it(path, &r, threads);
            CHECK(r.status == ROM_UNREADABLE && reads == i + 1);
        }
    }
    USUAL, r.paused = r.cancelled = true; // before it has begun
    read_it(path, &r, false);
    CHECK(r.status == ROM_UNREADABLE && !reads);
    // The file ends early: in the art, in the sound, in the rest.
    static const size_t ends[] = {0x5100, 0x17FFFF, 0x180800, 0x300100};
    for (int i = 0; i < 4; i++) {
        USUAL;
        reading = &r, threaded = false, reads = 0;
        CHECK(rom_open(path, &r) == ROM_OK && truncate(path, (off_t)ends[i]) == 0);
        rom_read(&r), rom_hash(&r);
        CHECK(r.status == ROM_UNREADABLE && r.other && r.fd == -1 && r.stage == (i < 3 ? ROM_AT_NOTHING : ROM_AT_ART));
        put_rom(path, data, size);
    }
    // One wrong byte: a part with it is never reported, nor anything after it.
    static const struct { size_t at; RomStage stage; } wrong[] = {{0x6000, ROM_AT_NOTHING}, {0x9000, ROM_AT_ART}, {0x2000, ROM_AT_SOUND}, {0x300000 - 1, ROM_AT_SOUND}};
    for (int i = 0; i < 4; i++) {
        data[wrong[i].at] ^= 1;
        put_rom(path, data, size);
        for (int threads = 0; threads < 2; threads++) {
            USUAL;
            read_it(path, &r, threads);
            CHECK(r.status == ROM_WRONG_SIZE && r.stage == wrong[i].stage && r.other == (wrong[i].stage != ROM_AT_SOUND) && memcmp(r.sha1, want, 20));
        }
        data[wrong[i].at] ^= 1;
    }
    // Known to be of no use after the first bytes: another game, a wrong size.
    memcpy(data + 0xAC, "ABCD", 4);
    put_rom(path, data, size);
    USUAL;
    read_it(path, &r, false);
    CHECK(r.status == ROM_UNKNOWN && r.other && reads == 3);
    plan.rom_size++;
    for (int known = 0; known < 2; known++) {
        if (known) memcpy(data + 0xAC, "B8KE", 4), put_rom(path, data, size);
        USUAL;
        read_it(path, &r, known);
        CHECK(r.status == (known ? ROM_WRONG_SIZE : ROM_UNKNOWN) && r.other && reads == 1 && r.stage == ROM_AT_NOTHING);
    }
#undef USUAL
    CHECK(rom_plan.rom_size == ROM_SIZE_MAX && rom_plan.part[0].range[0].at == 0 && rom_plan.part[0].range[0].size >= 0x100);
    remove(path);
    free(data);
    free(to);
}

static void test_fade(void) {
    for (int out = 0; out < 2; out++) {
        Fade f;
        fade_begin(&f, out);
        float last = fade_shade(&f, 5000); // the clock starts here, however late
        CHECK(last == (out ? 0.0f : 1.0f));
        for (uint64_t t = 5000; t < 5000 + FADE_MS; t += 16) {
            float s = fade_shade(&f, t);
            CHECK(out ? s >= last && s < 1 : s <= last && s > 0);
            last = s;
        }
        Fade back; // turned round in the middle: no jump
        if (!out) {
            fade_begin(&back, false), fade_shade(&back, 0), last = fade_shade(&back, 100);
            Fade o;
            fade_out_from(&o, &back);
            float first = fade_shade(&o, 7000);
            CHECK(first <= last && first > last - 0.01f && fade_shade(&o, 7016) > first && fade_shade(&o, 7000 + FADE_MS) == 1);
        }
        CHECK(fade_shade(&f, 5000 + FADE_MS) == (out ? 1.0f : 0.0f) && fade_shade(&f, 999999) == (out ? 1.0f : 0.0f));
    }
}

// Plays with guesses that turn out wrong. Whatever is offered for writing must have
// been the real save memory after some confirmed frame.
static void test_savetrack_rollback(void) {
    enum { FRAMES = 400, BYTES = 4 };
    int writes = 0;
    for (int game = 0; game < 3000; game++) {
        uint8_t real[FRAMES + 1][BYTES] = {{0}}, now[BYTES] = {0}, saved[BYTES], copy[BYTES];
        SaveTrack t;
        for (int i = 1; i <= FRAMES; i++) {
            memcpy(real[i], real[i - 1], BYTES);
            if (rnd(40) == 0) real[i][rnd(BYTES)] = (uint8_t)rnd(4);
        }
        savetrack_init(&t, saved, copy, BYTES, now);
        uint32_t frame = 0, sure = 0;
        bool wrong = false;
        while (frame < FRAMES) {
            frame++;
            if (!wrong) {
                memcpy(now, real[frame], BYTES);
                if (rnd(game % 2 ? 6 : 200) == 0) now[rnd(BYTES)] = (uint8_t)(100 + rnd(100)), wrong = true; // a guess
            }
            if (frame - sure >= 16 || rnd(5) == 0) { // the truth arrives
                if (wrong) {
                    memcpy(now, real[frame], BYTES);
                    savetrack_rolled_back(&t, sure);
                    wrong = false;
                }
                sure = frame;
            }
            bool write = frame == FRAMES ? savetrack_finish(&t, frame, sure, now) : savetrack_poll(&t, frame, sure, frame, now);
            if (!write) continue;
            bool found = false;
            for (uint32_t i = 0; i <= sure && !found; i++) found = !memcmp(real[i], copy, BYTES);
            CHECK(found);
            savetrack_written(&t);
            writes++;
        }
    }
    CHECK(writes > 3000);
}

static void test_config(void) {
    Config c, d;
    char text[CONFIG_TEXT_MAX];
    const char *why, *s = "nametag=Bob\r\nserver=1.2.3.4:5\npicture=classic_1x\nfuture=1\n\n=\nlate_input=2";
    config_parse(&c, s, strlen(s));
    CHECK(!strcmp(c.tag, "Bob") && !strcmp(c.server, "1.2.3.4:5") && c.picture == PICTURE_SMALL && c.late_input);
    s = "nametag=星之卡比\n";
    config_parse(&c, s, strlen(s));
    CHECK(!strcmp(c.tag, "星之卡比"));
    s = "nametag= Bob\nserver=nowhere\npicture=yes\nbig_picture=0\n";
    config_parse(&c, s, strlen(s));
    config_defaults(&d);
    CHECK(!memcmp(&c, &d, sizeof c));
    static const char *const bits[] = {"nametag=", "server=", "picture=", "classic_1.5x", "classic_1x", "late_input=", "mac_link=", "buttons=", "b,a,select,start,right,left,up,down,zr,zl", "y,b,select,start,right,left,up,down,r,l", "a,", "zl", "\n", "\r\n", "=", "1.2.3.4", ":99",
                                       "Kirby Fan", "星之卡比", "0", "1", " ", "\xff"};
    for (int i = 0; i < 300000; i++) {
        char raw[640];
        size_t len = 0;
        for (uint32_t parts = rnd(12); parts; parts--) {
            const char *b = bits[rnd(sizeof bits / sizeof *bits)];
            size_t n = strlen(b);
            if (rnd(6) == 0) raw[len++] = (char)rnd(256);
            memcpy(raw + len, b, n);
            len += n;
        }
        char *exact = malloc(len ? len : 1); // not terminated: reading past the end is caught
        memcpy(exact, raw, len);
        config_parse(&c, exact, len);
        free(exact);
        CHECK(!c.tag[0] || nametag_valid(c.tag, &why));
        NetAddr a;
        CHECK(!c.server[0] || netaddr_parse(c.server, &a, &why));
        size_t n = config_format(&c, text);
        CHECK(n < CONFIG_TEXT_MAX);
        config_parse(&d, text, n);
        CHECK(!strcmp(c.tag, d.tag) && !strcmp(c.server, d.server) && c.picture == d.picture &&
              c.late_input == d.late_input && c.mac_link == d.mac_link && !memcmp(c.button, d.button, sizeof c.button));
        uint32_t seen = 0; // whatever the file says, every button of the game has one of its own
        for (int b = 0; b < GAME_BUTTONS; b++) seen |= 1u << c.button[b];
        CHECK(!(seen & ~BUTTONS_ALL) && __builtin_popcount(seen) == GAME_BUTTONS);
    }
}

static void test_keys(void) {
    CHECK(keys_to_gba(0x3FF & ~0xF0u) == 0x30F);
    CHECK(keys_to_gba(1u << 28) == 0x10 && keys_to_gba(1u << 29) == 0x20 && keys_to_gba(1u << 30) == 0x40 &&
          keys_to_gba(1u << 31) == 0x80);
    CHECK(keys_to_gba(1u << 28 | 0x20) == 0 && keys_to_gba(0x50) == 0x50);
    CHECK(keys_to_gba(0x0F00FC00u) == 0); // X Y ZL ZR touch C-stick never reach the game
}

static void test_buttons(void) {
    uint8_t b[GAME_BUTTONS], was[GAME_BUTTONS];
    char text[BUTTONS_TEXT_MAX];
    buttons_defaults(b);
    CHECK(buttons_are_default(b));
    for (uint32_t i = 0; i < 100000; i++) { // untouched, the game gets exactly what it got before
        const uint32_t held = rnd(1u << 16) << 16 | rnd(1u << 16);
        CHECK(keys_to_gba(keys_chosen(held, b)) == keys_to_gba(held));
    }
    CHECK(!buttons_choose(b, 0, 0) && !buttons_choose(b, 0, 1u << 20 | 1u << 28 | 1u << 12) && buttons_are_default(b)); // touch, sticks
    CHECK(buttons_choose(b, 0, 2) && b[0] == 1 && b[1] == 0); // jump with B: they change places
    CHECK(buttons_choose(b, 1, 1u << 11) && b[1] == 11 && !buttons_are_default(b)); // inhale with Y: nobody has A now
    CHECK(keys_to_gba(keys_chosen(2, b)) == 1 && keys_to_gba(keys_chosen(1u << 11, b)) == 2 && !keys_to_gba(keys_chosen(1, b)));
    CHECK(buttons_choose(b, 1, 1u << 11) && b[1] == 11); // the one it has
    CHECK(buttons_choose(b, 6, 1u << 14) && !keys_to_gba(keys_chosen(0x40, b)) && keys_to_gba(keys_chosen(1u << 14, b)) == 0x40);
    CHECK(keys_to_gba(keys_chosen(1u << 30, b)) == 0x40); // the Circle Pad always walks
    CHECK(keys_to_gba(keys_chosen(1u << 14 | 0x80, b)) == 0); // opposite directions still cancel
    buttons_format(b, text);
    CHECK(!strcmp(text, "b,y,select,start,right,left,zl,down,r,l"));
    size_t longest = 0;
    for (int i = 0; i < 200000; i++) {
        buttons_choose(b, (int)rnd(GAME_BUTTONS), 1u << rnd(16));
        uint32_t seen = 0;
        for (int k = 0; k < GAME_BUTTONS; k++) seen |= 1u << b[k];
        CHECK(!(seen & ~BUTTONS_ALL) && __builtin_popcount(seen) == GAME_BUTTONS);
        buttons_format(b, text);
        if (strlen(text) > longest) longest = strlen(text);
        buttons_defaults(was);
        CHECK(buttons_parse(was, text) && !memcmp(was, b, sizeof b));
    }
    CHECK(longest < BUTTONS_TEXT_MAX - 1);
    static const char *const bad[] = {"", "a", "a,b,select,start,right,left,up,down,r", "a,b,select,start,right,left,up,down,r,l,x", "a,a,select,start,right,left,up,down,r,l",
                                      "a,b,select,start,right,left,up,down,r,l,", "a,b,select,start,right,left,up,down,r,c", "A,b,select,start,right,left,up,down,r,l", ",,,,,,,,,"};
    buttons_defaults(b);
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) CHECK(!buttons_parse(b, bad[i]) && buttons_are_default(b));
    uint32_t rows = 0;
    for (int i = 0; i < GAME_BUTTONS; i++) rows |= 1u << buttons_in_row(i);
    CHECK(rows == 0x3FF);
}

static void test_combo(void) {
    enum { ZL = 1, ZR = 2, START = 4, SEL = 8, ALL = 15, A = 16 };
    const uint32_t key[4] = {ZL, ZR, START, SEL};
    // Every order of pressing and every order of letting go, one sample apart.
    for (int press = 0; press < 256; press++)
        for (int leave = 0; leave < 256; leave++) {
            int p[4], q[4], seen_p = 0, seen_q = 0, fired_count = 0;
            for (int i = 0; i < 4; i++) seen_p |= 1 << (p[i] = press >> i * 2 & 3), seen_q |= 1 << (q[i] = leave >> i * 2 & 3);
            if (seen_p != 15 || seen_q != 15) continue;
            Combo c = {0};
            uint32_t held = A, before = 0;
            bool fired, shift = false;
            for (int i = 0; i < 8; i++) {
                if (i < 4) held |= key[p[i]];
                else held &= ~key[q[i - 4]];
                shift = shift || (held & (ZL | ZR)) == (ZL | ZR);
                for (int again = 0; again < 3; again++) { // held for a while
                    uint32_t game = combo_step(&c, held, ZL | ZR, START | SEL, &fired);
                    fired_count += fired;
                    CHECK(game & A);
                    CHECK(!fired || held == (ALL | A));
                    if (!shift) CHECK(game == held);            // no combo yet: untouched, in the same sample
                    else CHECK(!(game & (START | SEL)));     // from then on hidden until let go
                }
                before = held;
            }
            CHECK(fired_count == 1 && before == A);
            CHECK(combo_step(&c, A | START | SEL, ZL | ZR, START | SEL, &fired) == (A | START | SEL) && !fired); // normal again
        }
    Combo c = {0};
    bool fired;
    combo_step(&c, ALL, ZL | ZR, START | SEL, &fired); // all at once
    CHECK(fired);
    CHECK(combo_step(&c, START, ZL | ZR, START | SEL, &fired) == 0 && !fired); // ZL and ZR let go first: still hidden
    CHECK(combo_step(&c, START | SEL, ZL | ZR, START | SEL, &fired) == SEL);     // pressed anew: a normal press
    CHECK(combo_step(&c, 0, ZL | ZR, START | SEL, &fired) == 0 && combo_step(&c, START, ZL | ZR, START | SEL, &fired) == START);
    CHECK(combo_step(&c, ALL, ZL | ZR, START | SEL, &fired) == (ZL | ZR) && fired);
    combo_step(&c, ZL | ZR | START, ZL | ZR, START | SEL, &fired);
    combo_step(&c, ALL, ZL | ZR, START | SEL, &fired);
    CHECK(fired); // SELECT again, the others held
}

static void test_log(void) {
    LogLine l;
    char s[140];
    LogScroll sc;
    CHECK(log_newest() == 0 && !log_get(0, &l) && !log_get(1, &l));
    log_clock(83456, 5000);
    log_event(DIAG_E_SAVE, -1, 3, "write failed");
    CHECK(log_get(1, &l) && log_level(&l) == LOG_ERROR);
    log_format(&l, s, sizeof s);
    CHECK(!strcmp(s, "1:23.4 #5000 save -1 3  write failed"));
    log_event(DIAG_E_ROOM, 1, 2, NULL);
    CHECK(log_get(2, &l) && log_level(&l) == LOG_NORMAL);
    log_format(&l, s, sizeof s);
    CHECK(!strcmp(s, "1:23.4 #5000 room 1 2"));
    scroll_reset(&sc);
    CHECK(scroll_line(&sc, LOG_ROWS - 1, 2) == 2 && scroll_line(&sc, LOG_ROWS - 2, 2) == 1 && scroll_line(&sc, 0, 2) == 0);
    scroll_drag(&sc, 5, 2); // nothing to scroll
    CHECK(sc.live);
    for (int i = 0; i < 2000; i++) log_event(DIAG_E_NOTE, i, 0, "x");
    uint32_t newest = log_newest();
    CHECK(newest == 2002 && log_get(newest, &l) && l.a == 1999 && !log_get(newest - LOG_LINES, &l) && log_get(newest - LOG_LINES + 1, &l));
    for (int i = 0; i < 10; i++) scroll_drag(&sc, 0.35f, newest);
    CHECK(!sc.live && scroll_line(&sc, LOG_ROWS - 1, newest) == newest - 3);
    CHECK(scroll_line(&sc, LOG_ROWS - 1, newest + 50) == newest - 3); // new lines do not move it
    scroll_drag(&sc, 9999, newest);
    CHECK(log_get(scroll_line(&sc, 0, newest), &l));
    scroll_drag(&sc, -9999, newest);
    CHECK(sc.live && scroll_line(&sc, LOG_ROWS - 1, newest + 1) == newest + 1);
}

static void test_pacing(void) {
    const uint64_t gain = 2224816128ull, cost = 2228679803ull; // as in pacing.c
    CHECK((unsigned __int128)PACE_VBLANK_TICKS * (1u << 24) * cost == (unsigned __int128)280896 * PACE_ARM_HZ * gain);
    Pacer p;
    pacer_reset(&p);
    uint64_t frames = 0, vblanks = 3600 * 60 * 10;
    int skips = 0, last_skip = -1, gap_min = 1 << 30, gap_max = 0;
    for (uint64_t i = 0; i < vblanks; i++) {
        int n = pacer_step(&p, 1);
        CHECK(n == 0 || n == 1);
        frames += (uint64_t)n;
        if (!n) {
            if (last_skip >= 0) {
                int gap = (int)i - last_skip;
                gap_min = gap < gap_min ? gap : gap_min, gap_max = gap > gap_max ? gap : gap_max;
            }
            last_skip = (int)i, skips++;
        }
    }
    double secs = (double)vblanks * PACE_VBLANK_TICKS / PACE_ARM_HZ;
    CHECK(fabs((double)frames - secs * 16777216 / 280896) < 2);
    CHECK(gap_max - gap_min <= 1);
    printf("  pacing: %.4f Hz over %.0f s, one repeated picture every %.2f s\n", (double)frames / secs, secs,
           gap_max / 59.8311);
    pacer_reset(&p);
    pacer_step(&p, 1);
    CHECK(pacer_step(&p, 2) == 2); // one missed refresh is made up
    CHECK(pacer_step(&p, 4000000000u) == PACE_MAX_FRAMES && pacer_step(&p, 1) <= 1); // a long stop is not
    for (int ppm = -20000; ppm <= PACE_MAX_FASTER; ppm += 2170) {
        pacer_reset(&p);
        pacer_set_speed(&p, ppm);
        frames = 0;
        for (int i = 0; i < 1000000; i++) {
            int n = pacer_step(&p, 1);
            CHECK(n < 2); // never two frames in one refresh
            frames += (uint64_t)n;
        }
        CHECK(fabs((double)frames - 1e6 * (double)gain / (double)cost * (1 + ppm / 1e6)) < 2);
    }

    LateStart l;
    late_reset(&l);
    for (int i = 0; i < LATE_HISTORY; i++) {
        CHECK(late_delay_us(&l) == 0);
        late_record(&l, 6000, false);
    }
    CHECK(late_delay_us(&l) == PACE_VBLANK_US - 6000 - LATE_MARGIN_US);
    late_record(&l, 9000, true);
    CHECK(late_delay_us(&l) == PACE_VBLANK_US - 9000 - LATE_MARGIN_US - 1000);
    for (int i = 0; i < 700; i++) late_record(&l, 100, false);
    CHECK(late_delay_us(&l) == LATE_MAX_US);
    for (int i = 0; i < 100000; i++) {
        uint32_t w = rnd(50) ? rnd(12000) : rnd(0x7FFFFFFF);
        late_record(&l, w, rnd(30) == 0);
        uint32_t d = late_delay_us(&l);
        CHECK(d <= LATE_MAX_US && (d == 0 || d + w + LATE_MARGIN_US <= PACE_VBLANK_US));
    }

    // Nothing measured: every picture after a rollback is left out, but never for more than LEFT_OUT_MAX refreshes
    LeftOut o = {0};
    int row = 0, worst = 0, without = 0;
    for (int i = 0; i < 100000; i++) {
        int replays = i < 1000 ? 6 : i < 2000 ? 0 : (int)rnd(3); // always, never, now and then
        leave_out_begin(&o, 0);
        CHECK(!o.now); // a refresh whose frame waits shows what it has
        o.replays = replays;
        bool out = leave_out(&o, 0);
        CHECK(out == o.now && (!out || replays)); // never without a rollback
        CHECK(out || !replays || row == LEFT_OUT_MAX);
        row = out ? row + 1 : 0, without += out;
        if (row > worst) worst = row;
        if (i == 999) CHECK(without >= 666 && without <= 667); // two of three
    }
    CHECK(worst == LEFT_OUT_MAX && o.unknown == o.all && !o.fitted);

    // Measured: a picture is drawn exactly if it fits by the second dearest of the last ones, or when its turn has come
    LeftOut m = {0};
    uint32_t dear[LEFT_OUT_HISTORY] = {0}, n = 0, still = 0, late = 0;
    for (int i = 0; i < 200000; i++) {
        uint32_t used = rnd(14000), over = rnd(10) ? 0 : 1 + rnd(3), dearest = 0, second = 0;
        bool was_out = m.now, was_risk = !m.now && m.why == PICTURE_FITS;
        leave_out_begin(&m, over);
        still = was_out ? still + 1 + over : 0;
        late += was_risk && over;
        CHECK((uint32_t)m.in_row == still && m.late == late);
        m.replays = (int)rnd(3);
        int at = 0;
        for (int k = 0; k < LEFT_OUT_HISTORY; k++) if (dear[k] > dearest) dearest = dear[k], at = k;
        for (int k = 0; k < LEFT_OUT_HISTORY; k++) if (k != at && dear[k] > second) second = dear[k];
        bool room = n >= LEFT_OUT_HISTORY && used + second + LEFT_OUT_MARGIN_US <= PACE_VBLANK_US;
        bool out = leave_out(&m, used);
        CHECK(out == (m.replays && !room && still < LEFT_OUT_MAX));
        CHECK((m.why == PICTURE_FITS) == (m.replays && room));
        if (out) continue;
        uint32_t us = rnd(300) ? 6000 + rnd(2000) : rnd(16000); // now and then a dear one, as in a new room
        dear[n++ % LEFT_OUT_HISTORY] = us;
        leave_out_drew(&m, us);
    }
    CHECK(m.fitted > 1000 && m.forced > 1000 && m.all > 1000 && m.late > 10);

    // A rollback of 5 ms in every refresh, pictures of 6 ms, and from refresh 1000 on some that are too dear. One door, or two
    // soon after each other, cost no picture but their own. A dear stretch is noticed at once and soon forgotten.
    static const struct { int length, again; uint32_t us, left, late; } doors[] = {
        {1, 0, 60000, 0, 1}, {1, 0, 12000, 0, 1}, {1, 40, 60000, 0, 2}, {3, 0, 60000, 32, 2}, {300, 0, 12000, 232, 2}};
    for (int c = 0; c < 5; c++) {
        LeftOut d = {0};
        uint32_t over = 0, before = 0;
        for (int i = 0; i < 2000; i++) {
            if (i == 1000) before = d.all;
            leave_out_begin(&d, over);
            d.replays = 6;
            bool out = leave_out(&d, 5500), is_dear = i >= 1000 && (i < 1000 + doors[c].length || (doors[c].again && i == 1000 + doors[c].again));
            uint32_t us = is_dear ? doors[c].us : 6000;
            if (!out) leave_out_drew(&d, us);
            over = (5500 + (out ? 2000 : us)) / PACE_VBLANK_US;
        }
        CHECK(d.all - before <= doors[c].left && d.late <= doors[c].late);
        CHECK(d.unknown == before); // before the first door only for lack of measurements
    }
}

// Refreshes, late game frames, and an ndsp that takes 160 output samples at a
// time from three small buffers, all on one virtual clock.
static void audio_run(double minutes, double dsp_skew, int speed_ppm, bool hiccup) {
    enum { RATE = 32768, BUFS = 3 };
    static AudioRing a;
    static int16_t in[2048], out[1024];
    uint32_t n = RATE / 200 + 1;
    audio_ring_init(&a, RATE);
    Pacer p;
    pacer_reset(&p);
    const double vbl = (double)PACE_VBLANK_TICKS / PACE_ARM_HZ, dsp = 160 / (67027964.0 / 512) * dsp_skew;
    double end = minutes * 60, next_vbl = 0, next_dsp = 0.001, push_at = -1, queued = n * BUFS;
    uint64_t made = 0, given = 0;
    int push_frames = 0;
    uint32_t lo = 1u << 30, hi = 0, settled_underruns = 0, settled_skips = 0;
    bool settled = false;
    pacer_set_speed(&p, speed_ppm);
    audio_ring_speed(&a, p.ppm);
    for (double t = 0; t < end;) {
        if (push_at >= 0 && push_at <= next_vbl && push_at <= next_dsp) {
            t = push_at;
            for (; push_frames; push_frames--) {
                made += 548 * 8 + 5; // eighths
                size_t c = (size_t)(made / 8 - given);
                given += audio_ring_write(&a, in, c);
            }
            push_at = -1;
        } else if (next_vbl <= next_dsp) {
            t = next_vbl;
            next_vbl += vbl;
            push_frames += pacer_step(&p, 1);
            bool stop = hiccup && fmod(t, 30) > 29.7; // 300 ms with no frames, as when a room loads
            if (stop) push_frames = 0;
            if (push_frames) push_at = t + 0.001 + rnd(13000) / 1e6;
        } else {
            t = next_dsp;
            next_dsp += dsp;
            queued -= 160 / (67027964.0 / 512) * RATE * (1 + audio_ring_ppm(&a) / 1e6);
            while (queued <= n * (BUFS - 1)) {
                audio_ring_read(&a, out, n);
                queued += n;
            }
            if (!settled && t > 20) settled = true, settled_underruns = a.underruns, settled_skips = a.skips;
            uint32_t level = audio_ring_level(&a);
            CHECK(level <= AUDIO_RING_LEN);
            if (settled && !hiccup) lo = level < lo ? level : lo, hi = level > hi ? level : hi;
        }
    }
    if (hiccup) {
        CHECK(a.underruns >= 1 && a.underruns <= (uint32_t)(end / 30) + 2 && a.overflows == 0);
        printf("  audio: a 300 ms stop every 30 s: %u gaps, none in between\n", a.underruns);
        return;
    }
    CHECK(a.underruns == settled_underruns && a.skips == settled_skips && a.overflows == 0);
    printf("  audio: %3.0f min, clock %+5.0f ppm, speed %+5d ppm: no gaps, ring held %.1f-%.1f ms\n", minutes,
           (dsp_skew - 1) * 1e6, speed_ppm, lo * 1000.0 / RATE, hi * 1000.0 / RATE);
}

static void test_audio(void) {
    static AudioRing a;
    int16_t s[4096 * 2], o[64];
    for (int i = 0; i < 4096; i++) s[i * 2] = (int16_t)i, s[i * 2 + 1] = (int16_t)-i;
    audio_ring_init(&a, 32768);
    audio_ring_read(&a, o, 32);
    for (int i = 0; i < 64; i++) CHECK(o[i] == 0);
    CHECK(audio_ring_write(&a, s, 1500) == 1500);
    audio_ring_read(&a, o, 32); // in order
    for (int i = 0; i < 32; i++) CHECK(o[i * 2] == i && o[i * 2 + 1] == -i);
    CHECK(audio_ring_write(&a, s, 4096) == 4096);
    CHECK(audio_ring_write(&a, s, 4096) == AUDIO_RING_LEN - 1500 - 4096 + 32 && a.overflows == 1); // bounded, no wait
    audio_ring_read(&a, o, 32);
    CHECK(a.skips == 1 && audio_ring_level(&a) == a.target - 32);
    audio_ring_init(&a, 32768);
    a.w = a.r = 0xFFFFFF00u; // counters wrap
    CHECK(audio_ring_write(&a, s, 1500) == 1500 && audio_ring_level(&a) == 1500);
    audio_ring_read(&a, o, 32);
    CHECK(o[62] == 31 && audio_ring_level(&a) == 1468);
    audio_run(20, 1, 0, false);
    audio_run(5, 1.0005, 0, false);
    audio_run(5, 0.9995, 0, false);
    audio_run(5, 1, 1700, false);
    audio_run(5, 1, -2000, false);
    audio_run(5, 1, -20000, false);
    audio_run(5, 1, 0, true);
}

static void test_video(void) {
    static uint16_t src[240 * 160] __attribute__((aligned(4))), dst[256 * 256];
    for (int i = 0; i < 240 * 160; i++) src[i] = (uint16_t)rnd(0x10000); // bit 15 may be junk
    memset(dst, 0xAA, sizeof dst);
    video_tile(src, dst);
    for (int y = 0; y < 256; y++)
        for (int x = 0; x < 256; x++) {
            uint32_t z = 0;
            for (int b = 0; b < 3; b++) z |= (uint32_t)(x >> b & 1) << (2 * b) | (uint32_t)(y >> b & 1) << (2 * b + 1);
            uint16_t got = dst[(y / 8 * 32 + x / 8) * 64 + (int)z];
            if (x > 240 || y > 160) {
                CHECK(got == 0xAAAA);
                continue;
            }
            uint16_t c = src[(y < 160 ? y : 159) * 240 + (x < 240 ? x : 239)];
            CHECK(got == ((c & 31) << 11 | (c >> 5 & 31) << 6 | (c >> 10 & 31) << 1 | 1));
        }
}

static void test_savetrack(void) {
    enum { N = 64 };
    uint8_t mem[N] = {0}, saved[N], copy[N], disk[N] = {0};
    SaveTrack t;
    savetrack_init(&t, saved, copy, N, mem);
    uint32_t wrote_at = 0;
    for (uint32_t f = 1; f < 400; f++) { // offline: written once, after the burst has settled
        if (f >= 100 && f < 120) mem[f % N] ^= 0x5A;
        if (savetrack_poll(&t, f, f, f, mem)) {
            CHECK(wrote_at == 0 && !memcmp(copy, mem, N));
            memcpy(disk, copy, N);
            savetrack_written(&t);
            wrote_at = f;
        }
    }
    CHECK(wrote_at == 119 + SAVETRACK_SETTLE && !memcmp(disk, mem, N));

    // Online: a true history of save memory, and a view whose last few frames
    // may be mispredicted. Whatever is written must have existed in the truth.
    for (int round = 0; round < 300; round++) {
        uint32_t truth[2001] = {0};
        for (int f = 1; f <= 2000; f++) truth[f] = truth[f - 1] + (rnd(150) == 0);
        memset(mem, 0, N);
        savetrack_init(&t, saved, copy, N, mem);
        uint32_t wrong_until = 0, wrong = 0, f;
        for (f = 1; f <= 2000; f++) {
            uint32_t lag = f > 1900 ? 5000 : 1 + rnd(12), confirmed = f > lag ? f - lag : 0;
            if (f > 1900) confirmed = 1888;
            if (f > wrong_until && rnd(60) == 0) wrong_until = f + 1 + rnd(10), wrong = 1000 + rnd(1000);
            uint32_t v = f <= wrong_until ? wrong : truth[f], got;
            memcpy(mem, &v, 4);
            bool w = savetrack_poll(&t, f, confirmed, f, mem);
            if (f == 2000 && !w) w = savetrack_finish(&t, f, confirmed, mem);
            if (w) {
                memcpy(&got, copy, 4);
                CHECK(got < 1000);
                savetrack_written(&t);
            }
        }
    }
    memset(mem, 0, N);
    savetrack_init(&t, saved, copy, N, mem);
    mem[3] = 1;
    CHECK(savetrack_finish(&t, 5, 5, mem) && copy[3] == 1); // leaving offline right after a save
    savetrack_written(&t);
    CHECK(!savetrack_finish(&t, 6, 6, mem));
    mem[3] = 2;
    CHECK(!savetrack_finish(&t, 7, 6, mem)); // online, unconfirmed: not written
    savetrack_init(&t, saved, copy, N, mem);
    mem[5] ^= 1;
    savetrack_poll(&t, 16, 10, 16, mem); // copied while still a guess
    mem[5] ^= 3;                     // which was wrong
    CHECK(!savetrack_finish(&t, 25, 20, mem));
    mem[5] ^= 3;
    CHECK(savetrack_finish(&t, 25, 20, mem));

    // A write that fails is offered again, even if the memory is as it was before, until one works.
    savetrack_init(&t, saved, copy, N, mem);
    mem[9] ^= 1;
    int offers = 0, last_offer = 0;
    for (int f = 1; f < 5000; f++) {
        if (!savetrack_poll(&t, (uint32_t)f, (uint32_t)f, (uint32_t)f, mem)) continue;
        CHECK(!offers || f - last_offer >= SAVETRACK_RETRY);
        last_offer = f, offers++;
        CHECK(!memcmp(copy, mem, N));
        savetrack_written(&t); // accepted ...
        if (offers < 5) savetrack_failed(&t, (uint32_t)f + 2); // ... but it came to nothing
        else CHECK(offers == 5);
    }
    CHECK(offers == 5 && !savetrack_finish(&t, 5000, 5000, mem));
    savetrack_failed(&t, 5000);
    CHECK(savetrack_finish(&t, 5001, 5001, mem)); // leaving does not wait
    // Stopped: neither a save that waits already nor a later one, and not on the way out.
    CHECK(savetrack_poll(&t, 9000, 9000, 77, mem));
    savetrack_stop(&t);
    CHECK(!savetrack_poll(&t, 9001, 9001, 77, mem) && !savetrack_finish(&t, 9001, 9001, mem));
    mem[3] ^= 0x55;
    CHECK(!savetrack_poll(&t, 9002, 9002, 78, mem) && !savetrack_poll(&t, 9900, 9900, 78, mem) && !savetrack_finish(&t, 9900, 9900, mem));
}

// Online, the last frames before leaving are guesses. What was confirmed and is not on the card
// must be offered in the end, and nothing else.
static void test_savetrack_online_end(void) {
    enum { N = 64 };
    uint8_t mem[N], saved[N], copy[N];
    SaveTrack t;
    // The card is full since before the game saved.
    for (uint32_t lag = 0; lag <= 12; lag += 3)
        for (uint32_t leave = 700; leave < 1900; leave++) {
            memset(mem, 0, N);
            savetrack_init(&t, saved, copy, N, mem);
            for (uint32_t f = 1; f <= leave; f++) {
                if (f == 300) mem[7] = 1;
                if (savetrack_poll(&t, f, f > lag ? f - lag : 0, mem[7], mem)) savetrack_written(&t), savetrack_failed(&t, f + 1);
            }
            CHECK(savetrack_finish(&t, leave, leave - lag, mem) && copy[7] == 1);
        }
    // The connection is lost some confirmed frames after a save; 12 more were guessed.
    for (uint32_t save = 1000; save < 1016; save++)
        for (int after = -12; after < 60; after++) {
            uint32_t sure = save + (uint32_t)after, last = sure + 12;
            bool written = false;
            memset(mem, 0, N);
            savetrack_init(&t, saved, copy, N, mem);
            for (uint32_t f = 1; f <= last; f++) {
                if (f == save) mem[7] = 1;
                if (savetrack_poll(&t, f, f > 12 ? f - 12 : 0, mem[7], mem)) savetrack_written(&t), written = true;
            }
            written |= savetrack_finish(&t, last, sure, mem);
            CHECK(written == (after >= 0) && (!written || copy[7] == 1));
        }
    // One save is confirmed but not on the card, the next one only a guess: the first is offered.
    for (int busy = 0; busy < 2; busy++) { // 0: every write fails, 1: the writer never accepts one
        memset(mem, 0, N);
        savetrack_init(&t, saved, copy, N, mem);
        for (uint32_t f = 1; f <= 1000; f++) {
            if (f == 300) mem[7] = 1;
            if (f == 995) mem[7] = 2;
            if (savetrack_poll(&t, f, f > 12 ? f - 12 : 0, mem[7], mem) && !busy) savetrack_written(&t), savetrack_failed(&t, f + 1);
        }
        CHECK(savetrack_finish(&t, 1000, 988, mem) && copy[7] == 1);
        savetrack_written(&t);
        CHECK(!savetrack_finish(&t, 1000, 988, mem));
        CHECK(savetrack_finish(&t, 1000, 1000, mem) && copy[7] == 2); // had it been real
    }
    // Many histories: saves over several frames, guesses that were wrong, a card that fails for a while.
    int offered = 0;
    for (int game = 0; game < 4000; game++) {
        enum { END = 900, LAG = 12 };
        uint8_t real[END + 1] = {0};
        for (int f = 1, burst = 0; f <= END; f++) {
            if (!burst && rnd(120) == 0) burst = 1 + (int)rnd(6);
            real[f] = (uint8_t)(real[f - 1] + (burst > 0));
            burst -= burst > 0;
        }
        memset(mem, 0, N);
        savetrack_init(&t, saved, copy, N, mem);
        uint32_t full_from = rnd(END), full_to = full_from + rnd(END), sure = 0, version = 0, end = 200 + rnd(END - 200), guessed = 0;
        bool wrong = false, failing = false;
        int card = 0;
        for (uint32_t f = 1; f <= end; f++) {
            uint8_t v = wrong ? mem[0] : real[f];
            if (!wrong && f % LAG > 2 && rnd(400) == 0) v = (uint8_t)(200 + rnd(50)), wrong = true, guessed = f;
            if (f % LAG == 0) { // the truth arrives
                if (wrong) savetrack_rolled_back(&t, sure), version++;
                wrong = false, v = real[f], sure = f;
            }
            if (failing) savetrack_failed(&t, f), failing = false;
            version += v != mem[0];
            mem[0] = v;
            if (!savetrack_poll(&t, f, sure, version, mem)) continue;
            CHECK(copy[0] <= real[sure]);
            savetrack_written(&t);
            if (f >= full_from && f < full_to) failing = true;
            else card = copy[0];
        }
        if (failing) savetrack_failed(&t, end);
        bool rest = sure > 80 && (!guessed || guessed + 80 < sure || guessed > sure); // nothing new for a while
        for (uint32_t i = 0; rest && i < 60; i++) rest = real[sure - i] == real[sure];
        if (savetrack_finish(&t, end, sure, mem)) {
            CHECK(copy[0] <= real[sure] && copy[0] >= card);
            card = copy[0], offered++;
        }
        CHECK(!rest || card == real[sure]);
    }
    CHECK(offered > 400);
}

// A whole online game as the netcode plays it: guessed frames, rollbacks that run frames again, waiting, a card that
// fails. Whenever the player leaves, the card ends up with exactly what the memory was after the last confirmed frame,
// and every write was true at the frame it names. That also holds if the netcode has no numbers left (0, 0).
static void test_savetrack_past(void) {
    enum { N = 4, END = 1200, LAG = 12, EARLIER = 2 }; // a snapshot may lie some frames before the wrong one
    static uint8_t past[SAVEPAST_COUNT * N];
    int writes = 0, twice = 0, before = 0;
    for (int game = 0; game < 6000; game++) {
        static struct { uint32_t value, version; } live[END + 1];
        static uint32_t real[END + 1];
        uint32_t often = 2 + rnd(120), wrong = 2 + rnd(80), end = 1 + rnd(game % 2 ? END : 80), sure = 0, frame = 0, version = 1, card = 0, was_from = 0;
        uint32_t full_from = rnd(4) ? END : rnd(END), full_to = full_from + rnd(END);
        uint8_t saved[N], copy[N] = {0};
        bool failing = false;
        SaveTrack t;
        for (int f = 1; f <= END; f++) real[f] = real[f - 1] + (rnd(often) == 0);
        live[0].value = 0, live[0].version = version;
        savetrack_init(&t, saved, copy, N, copy);
        savetrack_online(&t, past, version, copy);
        while (frame < end) {
            uint32_t next = rnd(3) ? sure : sure + rnd(frame - sure + 1), from = frame; // more of the truth is known
            for (uint32_t f = next; f > sure; f--)
                if (live[f].value != real[f] || rnd(40) == 0) from = f - 1; // or a button that changed nothing in the save
            sure = next;
            bool run = frame - sure < LAG;
            if (from < frame) {
                for (uint32_t k = rnd(EARLIER + 1); k && from; k--) from--;
                before += from < was_from;
                savetrack_loaded(&t, live[from].version);
            }
            for (uint32_t f = from + 1; f <= frame + run; f++) {
                live[f] = live[f - 1];
                uint32_t v = f <= sure ? real[f] : live[f - 1].value + (rnd(wrong) == 0 ? 1000 + rnd(1000) : real[f] - real[f - 1]);
                if (v != live[f].value) live[f].value = v, live[f].version = ++version;
                savetrack_ran(&t, live[f].version, (uint8_t *)&live[f].value);
            }
            frame += run;
            savetrack_look(&t, frame, sure);
            was_from = t.past.was[0].frame;
            CHECK(was_from <= sure && !memcmp(t.past.was[0].mem, &real[sure], N) && t.past.count <= LAG + 1);
            twice += t.past.count > 2;
            if (rnd(200) == 0) savetrack_look(&t, 0, 0);
            if (failing) savetrack_failed(&t, frame), failing = false;
            // What is handed over as the current memory is a guess, so it must not matter.
            if (!savetrack_poll(&t, frame, sure, live[frame].version, (uint8_t *)&live[frame].value)) continue;
            uint32_t got;
            memcpy(&got, copy, N);
            CHECK(t.copy_frame <= sure && got == real[t.copy_frame]);
            savetrack_written(&t), writes++;
            if (frame >= full_from && frame < full_to) failing = true;
            else card = got;
        }
        if (failing) savetrack_failed(&t, frame);
        uint32_t guess = 9999;
        bool gone = rnd(4) == 0;
        if (rnd(4) == 0) savetrack_ran(&t, ++version, (uint8_t *)&guess);
        if (gone) savetrack_look(&t, 0, 0);
        if (savetrack_finish(&t, gone ? 0 : frame, gone ? 0 : sure, (uint8_t *)&guess)) {
            memcpy(&card, copy, N);
            CHECK(card == real[t.copy_frame] && t.copy_frame <= sure);
        }
        CHECK(card == real[sure]);
    }
    CHECK(writes > 3000 && twice > 1000 && before > 100);
}

static void test_files(const char *dir) {
    char path[200], other[220], buf[64];
    static const char *const suffix[] = {"", ".new", ".bak", ".bad"};
    size_t n;
    snprintf(path, sizeof path, "%s/save_test", dir);
#define WIPE() for (int q = 0; q < 4; q++) snprintf(other, sizeof other, "%s%s", path, suffix[q]), remove(other)
    WIPE();
    CHECK(file_load(path, buf, sizeof buf, &n) == FILE_MISSING);
    CHECK(file_save(path, "first", 5) && file_load(path, buf, sizeof buf, &n) == FILE_OK && n == 5 && !memcmp(buf, "first", 5));
    CHECK(file_save(path, "", 0) && file_load(path, buf, sizeof buf, &n) == FILE_OK && n == 0);
    CHECK(file_save(path, "exact", 5) && file_load(path, buf, 5, &n) == FILE_OK && n == 5);
    CHECK(file_load(path, buf, 4, &n) == FILE_BAD_SIZE);
    CHECK(file_set_aside(path) && file_load(path, buf, sizeof buf, &n) == FILE_MISSING);
    CHECK(!file_save("/nonexistent-dir/x", "a", 1));
    // "No such file" is no proof when the card is gone: that must never look like a first start.
    CHECK(file_load("/nonexistent-dir/x", buf, sizeof buf, &n) == FILE_IO_ERROR);
    char inside[240];
    snprintf(other, sizeof other, "%s/locked", dir);
    snprintf(inside, sizeof inside, "%s/x", other);
    CHECK(mkdir(other, 0) == 0 && file_load(inside, buf, sizeof buf, &n) == FILE_IO_ERROR && rmdir(other) == 0);
    // Cut the power at every step, twice in a row, for all combinations.
    int seen_old = 0, seen_new = 0;
    for (int first = 0; first <= 6; first++)
        for (int second = 0; second <= 6; second++) {
            WIPE();
            CHECK(file_save(path, "AAAA", 4));
            files_fault_after = first;
            bool b = file_save(path, "BBBB", 4);
            files_fault_after = second;
            bool c = file_save(path, "CCCC", 4);
            files_fault_after = 0;
            CHECK(file_load(path, buf, sizeof buf, &n) == FILE_OK && n == 4);
            CHECK(!memcmp(buf, "AAAA", 4) || !memcmp(buf, "BBBB", 4) || !memcmp(buf, "CCCC", 4));
            if (b) CHECK(memcmp(buf, "AAAA", 4)); // a reported save is never lost
            if (c) CHECK(!memcmp(buf, "CCCC", 4));
            seen_old += !memcmp(buf, "AAAA", 4), seen_new += !memcmp(buf, "CCCC", 4);
            CHECK(file_save(path, "DD", 2) && file_load(path, buf, sizeof buf, &n) == FILE_OK && n == 2);
            snprintf(other, sizeof other, "%s.new", path);
            CHECK(access(other, F_OK) != 0);
        }
    CHECK(seen_old && seen_new);

    // The very first save: complete, or not there. Never a part of it, and a complete one is not forgotten.
    bool aside;
    int found = 0;
    for (int cut = 0; cut <= 6; cut++) {
        WIPE();
        files_fault_after = cut;
        bool ok = file_save(path, "AAAA", 4);
        files_fault_after = 0;
        FileResult r = file_load_exact(path, buf, 4, &aside);
        CHECK(!aside && (r == FILE_MISSING || (r == FILE_OK && !memcmp(buf, "AAAA", 4))) && (!ok || r == FILE_OK));
        found += r == FILE_OK;
        if (cut == 3) CHECK(r == FILE_OK); // everything written, only the last step missing
    }
    CHECK(found >= 4);

    // A save of the wrong size next to a good older one: the older one counts, wherever the power is cut meanwhile.
    for (int cut = 0; cut <= 3; cut++)
        for (int both = 0; both < 2; both++) {
            WIPE();
            CHECK(file_save(path, "GOOD", 4));
            snprintf(other, sizeof other, "%s.bak", path);
            CHECK(rename(path, other) == 0 && access(path, F_OK) != 0);
            FILE *f = fopen(path, "wb");
            CHECK(f && fwrite("xx", 1, 2, f) == 2 && fclose(f) == 0);
            snprintf(other, sizeof other, "%s.new", path);
            if (both) CHECK((f = fopen(other, "wb")) != NULL && fwrite("y", 1, 1, f) == 1 && fclose(f) == 0);
            files_fault_after = cut;
            FileResult r = file_load_exact(path, buf, 4, &aside);
            CHECK(r == (cut == 1 || cut == 2 ? FILE_IO_ERROR : FILE_OK));
            files_fault_after = 0;
            CHECK(file_load_exact(path, buf, 4, NULL) == FILE_OK && !memcmp(buf, "GOOD", 4));
            snprintf(other, sizeof other, "%s.bad", path);
            CHECK(file_load(other, buf, sizeof buf, &n) == FILE_OK && n == 2);
        }
    WIPE();
    CHECK(file_save(path, "xx", 2) && file_load_exact(path, buf, 4, &aside) == FILE_BAD_SIZE && !aside && file_load(path, buf, 4, &n) == FILE_OK && n == 2);
    CHECK(file_load_exact("/nonexistent-dir/x", buf, 4, &aside) == FILE_IO_ERROR);

    // A full card: the system refuses to write more than 1000 bytes of a file.
    static uint8_t old[4000], new[4000], back[4001];
    memset(old, 1, sizeof old), memset(new, 2, sizeof new);
    WIPE();
    CHECK(file_save(path, old, sizeof old));
    struct rlimit before, full;
    getrlimit(RLIMIT_FSIZE, &before);
    full = before, full.rlim_cur = 1000;
    signal(SIGXFSZ, SIG_IGN);
    setrlimit(RLIMIT_FSIZE, &full);
    bool wrote = file_save(path, new, sizeof new);
    setrlimit(RLIMIT_FSIZE, &before);
    CHECK(!wrote && file_load(path, back, sizeof back, &n) == FILE_OK && n == sizeof old && !memcmp(back, old, n));
    snprintf(other, sizeof other, "%s.new", path);
    CHECK(access(other, F_OK) != 0); // the half-written one is gone
    CHECK(file_save(path, new, sizeof new) && file_load(path, back, sizeof back, &n) == FILE_OK && !memcmp(back, new, sizeof new));
    WIPE();
}

// Guesses about the others move the end about until it is confirmed. It must always be the one of the frames as they are now.
static void test_over(void) {
    for (unsigned n = 1; n <= 4000; n++) {
        OverTrack t = {0};
        unsigned x = n * 2654435761u;
        uint32_t end = 40 + n % 60, guess = end;
        for (uint32_t frame = 0; frame < 130; frame++) {
            uint32_t from = frame, first = guess < end ? guess : end;
            x = x * 1103515245u + 12345;
            if (x >> 16 & 1 || frame == 129) {
                if (guess != end && first <= frame) from = first - 1; // the first wrong frame runs again, or an earlier one
                from -= (x >> 17) % 13 < from ? (x >> 17) % 13 : from;
                if (end > from) guess = x >> 21 & 1 && frame < 129 ? from + 1 + (x >> 22) % 20 : end;
                over_rolled_back(&t);
            }
            for (uint32_t f = from; f <= frame; f++) over_ran(&t, f + 1 >= guess);
            over_look(&t, frame + 1);
            CHECK(t.from == (guess <= frame + 1 ? guess : 0));
        }
        CHECK(t.from == end);
    }
}

static NifState poll_until(uint64_t *now, NifState want) {
    for (int i = 0; i < 1000 && nif_state() != want; i++) nif_poll(*now += 16);
    return nif_state();
}

static const NifGame game = {app_run_frame, app_state_size, app_state_save, app_state_load, app_state_hash};

static void test_stub_and_net(void) {
    char err[100];
    const int16_t *pcm;
    AppInit in = {.seed = 7, .player_mask = 1};
    // Same inputs, same result; replays without outputs change nothing.
    uint64_t hash[2];
    for (int pass = 0; pass < 2; pass++) {
        CHECK(app_init(&in, err, sizeof err));
        size_t samples = 0;
        for (int f = 0; f < 1000; f++) {
            uint16_t k[4] = {(uint16_t)(f * 7 & 0x3FF), 0, 0, 0};
            app_run_frame(k, 0xE, pass ? APP_NO_VIDEO | APP_NO_AUDIO : 0);
            samples += app_audio(&pcm);
        }
        CHECK(samples == (pass ? 0 : 548625));
        hash[pass] = app_state_hash();
    }
    CHECK(hash[0] == hash[1]);

    NifConnect c = {.ip = {1, 2, 3, 4}, .port = 27885, .tag = "Me"};
    uint64_t now = 5000;
    NifLobby l;
    NifStart st;
    for (uint16_t port = 1; port <= 7; port++) {
        c.port = port;
        CHECK(nif_connect(&c, now) && poll_until(&now, NIF_ERROR) == NIF_ERROR && *nif_last_error());
        nif_leave();
        CHECK(nif_state() == NIF_OFF);
    }
    c.port = 27885;
    uint8_t *save = calloc(1, app_sram_size());
    save[0] = 9;
    CHECK(nif_connect(&c, now) && poll_until(&now, NIF_LOBBY) == NIF_LOBBY);
    nif_lobby(&l);
    CHECK(l.player[0].present && !strcmp(l.player[0].tag, "Me") && !l.can_start && !nif_request_start(save, 1));
    for (int i = 0; i < 400; i++) nif_poll(now += 16);
    nif_lobby(&l);
    CHECK(l.can_start && l.player[3].present && nif_request_start(save, app_sram_size()));
    CHECK(poll_until(&now, NIF_PLAYING) == NIF_PLAYING && nif_start_info(&st) && st.save_len == app_sram_size());
    in = (AppInit){.seed = st.seed, .player_mask = st.player_mask, .online = true, .sram = st.save, .sram_size = st.save_len};
    CHECK(app_init(&in, err, sizeof err) && app_sram()[0] == 9);
    free(save);
    int waits = 0;
    for (int f = 0; f < 5000; f++) {
        nif_poll(now += 16);
        if (!nif_advance((uint16_t)rnd(1024), 0, &game)) waits++;
        else CHECK(app_audio(&pcm) > 0);
    }
    NifStats s;
    nif_stats(&s);
    CHECK(s.desyncs == 0 && s.rollbacks > 100 && s.rollback_max == 12 && waits > 0 && s.stalls == (uint32_t)waits);
    CHECK(s.frame + s.stalls == 5000 && s.confirmed <= s.frame);
    nif_leave();
}

static void some_saves(SaveList *l, int count) { // the one played last has the highest number
    memset(l, 0, sizeof *l);
    l->count = count, l->next_id = count + 1, l->next_order = (uint32_t)count + 1;
    for (int i = 0; i < count; i++) {
        l->entry[i] = (SaveEntry){.id = count - i, .order = (uint32_t)(count - i), .percent = (uint8_t)(i * 7 % 101)};
        snprintf(l->entry[i].name, sizeof l->entry[i].name, "Save %d", count - i);
    }
}

static void test_update(void) {
    static const char answer[] = "{\"url\":\"https://api.github.com/repos/x/y/releases/1\",\"author\":{\"login\":\"x\",\"id\":1},\"node_id\":\"RE_k\","
                                 "\"tag_name\":\"v0.13.0\",\"target_commitish\":\"main\",\"name\":\"Amazing Mirror 3DS 0.13.0\",\"body\":\"\\\"tag_name\\\":\\\"v9.9.9\\\"\"}";
    static const struct { const char *text; bool ok; int v[3]; } version[] = {
        {"0.12.5", true, {0, 12, 5}}, {"v0.12.5", true, {0, 12, 5}}, {"1.0.0", true, {1, 0, 0}}, {"999.999.999", true, {999, 999, 999}},
        {"0", false, {0}}, {"", false, {0}}, {"0.12", false, {0}}, {"0.12.5.1", false, {0}}, {"0.12.5-beta", false, {0}}, {"v", false, {0}},
        {"1000.0.0", false, {0}}, {"0..5", false, {0}}, {"a.b.c", false, {0}}, {"0.12.5 ", false, {0}}, {"vv0.12.5", false, {0}}, {"-1.0.0", false, {0}}};
    for (size_t i = 0; i < sizeof version / sizeof *version; i++) {
        int v[3] = {-1, -1, -1};
        CHECK(update_version(version[i].text, v) == version[i].ok);
        CHECK(!version[i].ok || !memcmp(v, version[i].v, sizeof v));
    }
    static const struct { int own[3], latest[3]; bool newer; } order[] = {
        {{0, 12, 5}, {0, 12, 6}, true}, {{0, 12, 5}, {0, 13, 0}, true}, {{0, 12, 5}, {1, 0, 0}, true}, {{0, 12, 5}, {0, 12, 5}, false},
        {{0, 12, 5}, {0, 12, 4}, false}, {{0, 13, 0}, {0, 12, 9}, false}, {{1, 0, 0}, {0, 99, 99}, false}, {{0, 9, 9}, {0, 10, 0}, true}};
    for (size_t i = 0; i < sizeof order / sizeof *order; i++) CHECK(update_newer(order[i].own, order[i].latest) == order[i].newer);
    int v[3];
    char text[72];
    CHECK(update_latest(answer, v) && v[0] == 0 && v[1] == 13 && v[2] == 0); // the first one, not the one in the notes
    CHECK(!update_latest("", v) && !update_latest("{\"message\":\"API rate limit exceeded\"}", v) && !update_latest("\"tag_name\":", v));
    CHECK(!update_latest("\"tag_name\":\"v0.13.0", v) && !update_latest("\"tag_name\":\"nightly\"", v) && !update_latest("\"tag_name\":null", v));
    CHECK(!update_latest("\"tag_name\":\"v0.13.0000000000000000000000\"", v) && update_latest("\"tag_name\": \"v2.0.1\"", v) && v[0] == 2);
    update_text("0.12.5", answer, text, sizeof text);
    CHECK(!strcmp(text, "Update available: 0.13.0"));
    update_text("0.13.0", answer, text, sizeof text);
    CHECK(!text[0]); // the same one
    update_text("0.14.0", answer, text, sizeof text);
    CHECK(!text[0]); // a newer one than the latest release
    update_text("0", answer, text, sizeof text);
    CHECK(!text[0]); // a test build
    update_text("0.12.5", "<html>Sign in to the hotel's Wi-Fi</html>", text, sizeof text);
    CHECK(!text[0]);
    for (unsigned cut = 0; cut < sizeof answer; cut++) { // an answer that was cut off anywhere: the right version or none
        char part[sizeof answer];
        memcpy(part, answer, cut), part[cut] = 0;
        update_text("0.12.5", part, text, sizeof text);
        CHECK(!text[0] || !strcmp(text, "Update available: 0.13.0"));
    }
}

// Screen and row, then the keys, and what is heard.
static void test_menu_sound(void) {
    static const struct { Screen on; int row; unsigned keys; NifState net; bool can; int heard; } t[] = {
        {SCR_MAIN, 0, MK_DOWN, NIF_OFF, false, MENU_CURSOR}, {SCR_MAIN, 0, 0, NIF_OFF, false, -1},
        {SCR_MAIN, 0, MK_A, NIF_OFF, false, MENU_OK},        {SCR_MAIN, 1, MK_A, NIF_OFF, false, MENU_OK},
        {SCR_MAIN, 2, MK_A, NIF_OFF, false, MENU_OK},        {SCR_MAIN, 0, MK_START, NIF_OFF, false, MENU_BACK},
        {SCR_MAIN, 0, MK_B, NIF_OFF, false, -1},             {SCR_SETTINGS, 1, MK_A, NIF_OFF, false, MENU_OK},
        {SCR_SETTINGS, 5, MK_A, NIF_OFF, false, MENU_OK},    {SCR_SETTINGS, 2, MK_B, NIF_OFF, false, MENU_BACK},
        {SCR_SETTINGS, 2, MK_A, NIF_OFF, false, MENU_OK},    {SCR_BUTTONS, 9, MK_A, NIF_OFF, false, MENU_OK},
        {SCR_BUTTONS, 0, MK_B, NIF_OFF, false, MENU_BACK},   {SCR_BUTTONS, 0, MK_X, NIF_OFF, false, -1}, // nothing to reset
        {SCR_SETTINGS, 4, MK_A, NIF_OFF, false, MENU_OK},    {SCR_CREDITS, 0, MK_A, NIF_OFF, false, MENU_OK},
        {SCR_CREDITS, 0, MK_B, NIF_OFF, false, MENU_BACK},   {SCR_CREDITS, 0, MK_DOWN, NIF_OFF, false, -1},
        {SCR_SETTINGS, 3, MK_UP, NIF_OFF, false, MENU_CURSOR}, {SCR_LINK, 0, MK_A, NIF_OFF, false, MENU_OK},
        {SCR_LINK, 2, MK_A, NIF_OFF, false, MENU_BACK},      {SCR_FORGET, 0, MK_A, NIF_OFF, false, MENU_OK},
        {SCR_FORGET, 0, MK_B, NIF_OFF, false, MENU_BACK},    {SCR_ONLINE, 0, MK_A, NIF_OFF, false, MENU_OK},
        {SCR_MULTI, 0, MK_A, NIF_OFF, false, MENU_OK},       {SCR_MULTI, 2, MK_A, NIF_OFF, false, MENU_BACK},
        {SCR_LOCAL, 0, MK_A, NIF_OFF, false, MENU_OK},       {SCR_LOCAL, 2, MK_A, NIF_OFF, false, MENU_BACK},
        {SCR_NEAR, 0, MK_A, NIF_OFF, false, MENU_OK},        {SCR_NEAR, 1, MK_A, NIF_OFF, false, MENU_ERROR}, // greyed out
        {SCR_NEAR, 2, MK_A, NIF_OFF, false, MENU_BACK},      {SCR_NEAR, 0, MK_B, NIF_OFF, false, MENU_BACK},
        {SCR_ONLINE, 1, MK_A, NIF_OFF, false, MENU_BACK},    {SCR_CONNECTING, 0, MK_B, NIF_CONNECTING, false, MENU_BACK},
        {SCR_CONNECTING, 0, 0, NIF_LOBBY, false, -1},        {SCR_CONNECTING, 0, 0, NIF_ERROR, false, -1}, // the message has its own
        {SCR_LOBBY, 0, MK_START, NIF_LOBBY, true, MENU_OK},  {SCR_LOBBY, 0, MK_START, NIF_LOBBY, false, MENU_ERROR},
        {SCR_LOBBY, 0, 0, NIF_PLAYING, false, MENU_START},   {SCR_LOBBY, 0, MK_A, NIF_LOBBY, true, MENU_OK},
        {SCR_LOBBY, 0, MK_DOWN, NIF_LOBBY, true, -1},
        {SCR_LOBBY, 0, MK_START, NIF_LOBBY, true, MENU_OK},  {SCR_LOBBY, 1, MK_SELECT, NIF_LOBBY, true, MENU_OK},
        {SCR_LOBBY, 0, MK_SELECT, NIF_LOBBY, true, MENU_ERROR}, {SCR_LOBBY, 1, MK_SELECT, NIF_STARTING, true, MENU_ERROR},
        {SCR_SAVES, 1, MK_A, NIF_OFF, false, MENU_START},    {SCR_SAVES, 2, MK_A, NIF_OFF, false, MENU_ERROR}, // damaged
        {SCR_SAVES, 0, MK_DOWN, NIF_OFF, false, MENU_CURSOR}, {SCR_SAVES, 0, MK_TAP, NIF_OFF, false, MENU_CURSOR},
        {SCR_SAVES, 1, MK_X, NIF_OFF, false, MENU_OK},       {SCR_SAVES, 0, MK_X, NIF_OFF, false, -1},
        {SCR_SAVES, 1, MK_B, NIF_OFF, false, MENU_BACK},     {SCR_SAVE_EDIT, 0, MK_A, NIF_OFF, false, MENU_OK},
        {SCR_SAVE_EDIT, 1, MK_A, NIF_OFF, false, MENU_OK},   {SCR_SAVE_EDIT, 2, MK_A, NIF_OFF, false, MENU_OK},
        {SCR_SAVE_EDIT, 3, MK_A, NIF_OFF, false, MENU_BACK}, {SCR_SAVE_EDIT, 0, MK_B, NIF_OFF, false, MENU_BACK},
        {SCR_MESSAGE, 0, MK_A, NIF_OFF, false, MENU_OK},     {SCR_MESSAGE, 0, MK_B, NIF_OFF, false, MENU_BACK}};
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        Menu m;
        Config c;
        config_defaults(&c);
        strcpy(c.tag, t[i].on == SCR_ONLINE ? "" : "Me");
        menu_init(&m);
        m.screen = t[i].on, m.cursor = t[i].row;
        m.room = m.screen == SCR_LOBBY && t[i].row;
        static SaveList l;
        some_saves(&l, 2);
        l.entry[1].damaged = true;
        m.host = true, m.list = &l, m.save_id = m.save_edit = 2;
        m.nears = 2, m.near[1].fit = NIF_NEAR_FULL;
        const Menu was = m;
        unsigned a = menu_update(&m, &c, t[i].keys, t[i].net, t[i].can, "Bad news.");
        int heard = menu_sound(&was, &m, &c, t[i].keys, a);
        if (heard != t[i].heard) printf("menu sound, line %zu: %d instead of %d\n", i, heard, t[i].heard);
        CHECK(heard == t[i].heard);
    }
}

static void test_menu_local(void) {
    static const NifNear all[] = {{5, "Ann", 1, NIF_NEAR_ROM}, {6, "Ben", 2, NIF_NEAR_FITS}, {7, "Cleo", 4, NIF_NEAR_FULL}, {8, "Dora", 1, NIF_NEAR_FITS}};
    const NifNear cleo_gone[] = {all[0], all[1], all[3]}, dora_gone[] = {all[0], all[1]};
    Menu m;
    Config c;
    char text[256];
#define DO(k, net) menu_update(&m, &c, k, net, true, "Bad news.")
    config_defaults(&c);
    menu_init(&m);
    m.screen = SCR_MULTI;
    CHECK(DO(MK_DOWN, NIF_OFF) == 0 && DO(MK_A, NIF_OFF) == 0 && m.screen == SCR_LOCAL && DO(MK_B, NIF_OFF) == 0 && m.screen == SCR_MULTI && m.cursor == 1);
    // Without a name both ways ask for it, and then go on.
    CHECK(DO(MK_A, NIF_OFF) == 0 && DO(MK_A, NIF_OFF) == ACT_ASK_TAG && menu_text(&m, &c, TEXT_TAG, NULL) == 0 && m.screen == SCR_LOCAL);
    CHECK(DO(MK_A, NIF_OFF) == ACT_ASK_TAG && menu_text(&m, &c, TEXT_TAG, "Me") == (ACT_SAVE_CONFIG | ACT_LOOK));
    CHECK(m.screen == SCR_SAVES && DO(MK_B, NIF_OFF) == 0 && m.screen == SCR_LOCAL && m.cursor == 0 && DO(MK_A, NIF_OFF) == ACT_LOOK);
    static SaveList l;
    some_saves(&l, 3);
    CHECK(DO(MK_A, NIF_OFF) == 0 && m.screen == SCR_SAVES); // still looking
    menu_saves(&m, &l);
    CHECK(m.cursor == 1 && DO(MK_DOWN, NIF_OFF) == 0 && DO(MK_A, NIF_OFF) == ACT_CONNECT && m.save_id == 2 && !strcmp(menu_chosen(&m)->name, "Save 2"));
    CHECK(m.way == NIF_LOCAL_HOST && m.screen == SCR_CONNECTING && DO(0, NIF_LOBBY) == 0 && m.screen == SCR_LOBBY);
    // With guests in it: a question that begins on No, and never one that nobody can answer.
    m.guests = m.host = m.room = true;
    CHECK(DO(MK_B, NIF_LOBBY) == 0 && m.ask_leave && m.ask_cursor == 1 && DO(MK_START | MK_SELECT, NIF_LOBBY) == 0 && m.ask_leave);
    CHECK(DO(MK_A, NIF_LOBBY) == 0 && !m.ask_leave && m.screen == SCR_LOBBY && DO(MK_B, NIF_LOBBY) == 0 && DO(MK_B, NIF_LOBBY) == 0 && !m.ask_leave && m.screen == SCR_LOBBY);
    CHECK(DO(MK_B, NIF_STARTING) == 0 && DO(MK_LEFT, NIF_STARTING) == 0 && !m.ask_cursor);
    Menu asked = m;
    CHECK(DO(MK_A, NIF_LOBBY) == ACT_LEAVE && !m.ask_leave && m.screen == SCR_LOCAL && m.cursor == 0);
    m = asked;
    CHECK(DO(0, NIF_ERROR) == ACT_LEAVE && !m.ask_leave && m.screen == SCR_MESSAGE);
    m = asked;
    CHECK(DO(0, NIF_PLAYING) == ACT_PLAY_ONLINE && m.screen == SCR_GAME && !m.ask_leave);
    m = asked, m.ask_leave = m.guests = m.host = m.room = false;
    CHECK(DO(MK_B, NIF_LOBBY) == ACT_LEAVE && m.screen == SCR_LOCAL && m.cursor == 0);
    m.cursor = 1, c.tag[0] = 0;
    CHECK(DO(MK_A, NIF_OFF) == ACT_ASK_TAG && menu_text(&m, &c, TEXT_TAG, "Me") == ACT_SAVE_CONFIG && m.screen == SCR_NEAR && m.nears == -1 && menu_rows(&m, &c) == 1);
    menu_near_text(&m, text, sizeof text);
    CHECK(strstr(text, "正在搜索附近的房间"));
    menu_near(&m, all, 0);
    CHECK(menu_rows(&m, &c) == 1 && m.cursor == 0);
    CHECK(!menu_near(&m, all, 1)); // only one that does not fit: the cursor stays on "Back"
    CHECK(menu_rows(&m, &c) == 2 && m.cursor == 1);
    CHECK(menu_near(&m, all, 4) && !menu_near(&m, all, 4)); // A pressed in this picture was meant for "Back"
    CHECK(menu_rows(&m, &c) == 5 && m.cursor == 1); // on the first that fits
    CHECK(DO(MK_DOWN, NIF_OFF) == 0 && m.cursor == 2 && DO(MK_A, NIF_OFF) == 0 && m.screen == SCR_NEAR);
    menu_near_text(&m, text, sizeof text);
    CHECK(!text[0]); // full: the row says it
    menu_near(&m, all, 4);
    CHECK(DO(MK_DOWN, NIF_OFF) == 0 && m.cursor == 3);
    CHECK(!menu_near(&m, cleo_gone, 3));
    CHECK(m.cursor == 2 && m.near[m.cursor].id == 8); // the cursor goes with its game
    CHECK(menu_near(&m, dora_gone, 2));
    CHECK(m.cursor == 2); // it is gone: "Back", not another game
    menu_near(&m, all, 4);
    CHECK(m.cursor == 4);
    CHECK(DO(MK_UP, NIF_OFF) == 0 && DO(MK_A, NIF_OFF) == ACT_CONNECT && m.way == NIF_LOCAL_JOIN && m.near_id == 8 && !strcmp(m.near_tag, "Dora"));
    CHECK(DO(0, NIF_ERROR) == ACT_LEAVE && m.screen == SCR_MESSAGE && DO(MK_A, NIF_OFF) == 0 && m.screen == SCR_NEAR && m.nears == -1 && m.cursor == 0);
    menu_near(&m, all, 4);
    CHECK(m.cursor == 1 && DO(MK_A, NIF_OFF) == ACT_CONNECT && DO(0, NIF_PLAYING) == ACT_PLAY_ONLINE);
    menu_game_over(&m, true, NULL);
    CHECK(m.screen == SCR_NEAR && m.nears == -1 && DO(MK_A, NIF_OFF) == 0 && m.screen == SCR_LOCAL && m.cursor == 1); // the only row is "Back"
    menu_near(&m, all, 4);
    CHECK(m.screen == SCR_LOCAL && m.cursor == 1); // a late list changes nothing
#undef DO
}

// The list of saves and the page about one.
static void test_menu_saves(void) {
    static SaveList l, n;
    Menu m;
    Config c;
    char row[80];
    config_defaults(&c);
    menu_init(&m);
#define DO(k, net) menu_update(&m, &c, k, net, true, "Bad news.")
    some_saves(&l, 30);
    CHECK(DO(MK_A, NIF_OFF) == ACT_LOOK && menu_rows(&m, &c) == 0 && DO(MK_A | MK_X | MK_UP, NIF_OFF) == 0 && m.screen == SCR_SAVES);
    menu_saves(&m, &l);
    CHECK(menu_rows(&m, &c) == 31 && m.cursor == 1 && !m.first && menu_save(&m, 1)->id == 30 && !menu_save(&m, 0) && !menu_save(&m, 31));
    menu_row_text(&m, &c, 0, row, sizeof row);
    CHECK(!strcmp(row, "New save"));
    CHECK(DO(MK_UP, NIF_OFF) == 0 && DO(MK_UP, NIF_OFF) == 0 && m.cursor == 30 && m.first == 25); // round the end
    for (int i = 0; i < 5; i++) CHECK(DO(MK_UP, NIF_OFF) == 0 && m.first == 25);
    CHECK(DO(MK_UP, NIF_OFF) == 0 && m.cursor == 24 && m.first == 24 && DO(MK_START, NIF_OFF) == 0);
    menu_scroll(&m, -100);
    CHECK(!m.first && m.cursor == 5);
    menu_scroll(&m, 3);
    CHECK(m.first == 3 && m.cursor == 5);
    menu_scroll(&m, 100);
    CHECK(m.first == 25 && m.cursor == 25);
    // Playing one, and back to the list, which is read again.
    menu_row_text(&m, &c, 25, row, sizeof row);
    CHECK(!strcmp(row, "Save 6") && DO(MK_A, NIF_OFF) == ACT_PLAY_SINGLE && m.screen == SCR_GAME && m.save_id == 6 && menu_chosen(&m)->id == 6);
    CHECK(menu_game_over(&m, false, NULL) == ACT_LOOK && m.screen == SCR_SAVES && !m.list);
    menu_saves(&m, &l);
    CHECK(m.cursor == 1 && !m.first); // it comes first then
    CHECK(DO(MK_UP, NIF_OFF) == 0 && DO(MK_X, NIF_OFF) == 0 && m.screen == SCR_SAVES && DO(MK_A, NIF_OFF) == ACT_PLAY_SINGLE && m.save_id == SAVE_NEW && !menu_chosen(&m));
    CHECK(menu_game_over(&m, false, "Broken.") == 0 && m.screen == SCR_MESSAGE && DO(MK_A, NIF_OFF) == ACT_LOOK && m.screen == SCR_SAVES);
    menu_saves(&m, &l);
    CHECK(m.cursor == 1);
    m.unborn = true; // left before it was saved: the star is on the new one again, once
    CHECK(menu_game_over(&m, false, NULL) == ACT_LOOK);
    menu_saves(&m, &l);
    CHECK(!m.cursor && !m.unborn && DO(MK_B, NIF_OFF) == 0 && DO(MK_A, NIF_OFF) == ACT_LOOK);
    menu_saves(&m, &l);
    CHECK(m.cursor == 1);
    // A new name.
    m.cursor = 4;
    CHECK(DO(MK_X, NIF_OFF) == 0 && m.screen == SCR_SAVE_EDIT && m.save_edit == 27 && m.cursor == 0 && menu_rows(&m, &c) == 4);
    CHECK(DO(MK_A, NIF_OFF) == ACT_ASK_NAME && menu_text(&m, &c, TEXT_NAME, NULL) == 0 && m.screen == SCR_SAVE_EDIT);
    CHECK(menu_text(&m, &c, TEXT_NAME, " a") == 0 && m.screen == SCR_MESSAGE && DO(MK_A, NIF_OFF) == 0 && m.screen == SCR_SAVE_EDIT && m.save_edit == 27);
    CHECK(menu_text(&m, &c, TEXT_NAME, "Ann and me") == ACT_SAVE && m.save_do == SAVE_RENAME && !strcmp(m.save_name, "Ann and me"));
    CHECK(DO(MK_A | MK_B | MK_DOWN, NIF_OFF) == 0 && m.screen == SCR_SAVE_EDIT && !m.cursor); // the card is at work
    n = l;
    menu_save_done(&m, &n, SAVE_DONE, 0);
    CHECK(m.screen == SCR_SAVE_EDIT && !m.save_busy && m.list == &n);
    // A copy: the star is on it.
    n.count = 31, memmove(n.entry + 1, n.entry, 30 * sizeof *n.entry), n.entry[0].id = 31;
    CHECK(DO(MK_DOWN, NIF_OFF) == 0 && DO(MK_A, NIF_OFF) == ACT_SAVE && m.save_do == SAVE_COPY);
    menu_save_done(&m, &n, SAVE_DONE, 31);
    CHECK(m.screen == SCR_SAVES && m.cursor == 1 && !m.first);
    // Deleting needs a Yes, and the question begins on No.
    m.cursor = 31, m.first = 26;
    Menu before_delete = m;
    CHECK(DO(MK_X, NIF_OFF) == 0 && m.screen == SCR_SAVE_EDIT);
    m.cursor = 2;
    CHECK(DO(MK_A, NIF_OFF) == 0 && m.ask_delete);
    static const SaveList refreshed = {.next_id = 1};
    menu_saves(&m, &refreshed);
    CHECK(DO(MK_LEFT | MK_A, NIF_OFF) == 0 && !m.save_busy && !m.ask_delete && m.screen == SCR_MESSAGE);
    CHECK(DO(MK_A, NIF_OFF) == 0 && m.screen == SCR_SAVES && !m.cursor);
    m = before_delete;
    CHECK(DO(MK_X, NIF_OFF) == 0 && DO(MK_DOWN, NIF_OFF) == 0 && DO(MK_DOWN, NIF_OFF) == 0 && DO(MK_A, NIF_OFF) == 0 && m.ask_delete && m.ask_cursor == 1);
    CHECK(DO(MK_A, NIF_OFF) == 0 && !m.ask_delete && m.screen == SCR_SAVE_EDIT && DO(MK_A, NIF_OFF) == 0 && DO(MK_B, NIF_OFF) == 0 && !m.ask_delete);
    CHECK(DO(MK_A, NIF_OFF) == 0 && DO(MK_RIGHT, NIF_OFF) == 0 && DO(MK_UP, NIF_OFF) == 0 && m.ask_cursor && DO(MK_LEFT, NIF_OFF) == 0 && !m.ask_cursor && DO(MK_LEFT, NIF_OFF) == 0 && !m.ask_cursor && DO(MK_A | MK_B, NIF_OFF) == 0 && !m.ask_delete); // both at once: no
    CHECK(DO(MK_A, NIF_OFF) == 0 && m.ask_cursor == 1 && DO(MK_LEFT, NIF_OFF) == 0 && DO(MK_A, NIF_OFF) == ACT_SAVE && m.save_do == SAVE_DELETE && m.save_edit == 1);
    n.count = 30;
    menu_save_done(&m, &n, SAVE_DONE, 0);
    CHECK(m.screen == SCR_SAVES && m.cursor == 30 && m.first == 25);
    CHECK(DO(MK_X, NIF_OFF) == 0 && DO(MK_B, NIF_OFF) == 0 && m.screen == SCR_SAVES && m.cursor == 30 && DO(MK_X, NIF_OFF) == 0);
    m.cursor = 1;
    CHECK(DO(MK_A, NIF_OFF) == ACT_SAVE);
    menu_save_done(&m, &n, SAVE_NOT_WRITTEN, 0);
    CHECK(m.screen == SCR_MESSAGE && m.message[0] && DO(MK_B, NIF_OFF) == 0 && m.screen == SCR_SAVES && m.cursor == 30);
    // A damaged one can only be deleted.
    n.entry[29].damaged = true;
    CHECK(DO(MK_A, NIF_OFF) == 0 && DO(MK_X, NIF_OFF) == 0 && DO(MK_A, NIF_OFF) == 0 && m.screen == SCR_SAVE_EDIT);
    m.cursor = 1;
    CHECK(DO(MK_A, NIF_OFF) == 0 && DO(MK_DOWN, NIF_OFF) == 0 && DO(MK_A, NIF_OFF) == 0 && m.ask_delete && DO(MK_B, NIF_OFF) == 0);
    CHECK(DO(MK_DOWN, NIF_OFF) == 0 && DO(MK_A, NIF_OFF) == 0 && m.screen == SCR_SAVES && DO(MK_B, NIF_OFF) == 0 && m.screen == SCR_MAIN);
    // No new save on a card that does not answer.
    static const SaveList unreadable = {.unreadable = true};
    CHECK(DO(MK_A, NIF_OFF) == ACT_LOOK);
    menu_saves(&m, &unreadable);
    CHECK(!m.cursor && DO(MK_A, NIF_OFF) == 0 && m.screen == SCR_SAVES);

    // In a lobby, where the session goes on behind the list.
    menu_init(&m);
    m.screen = SCR_LOBBY, m.host = true;
    strcpy(l.entry[4].who, "Ann and Ben"); // the last one that was played together
    CHECK(DO(MK_A, NIF_LOBBY) == ACT_LOOK);
    menu_saves(&m, &l);
    CHECK(m.cursor == 5 && DO(MK_B, NIF_LOBBY) == 0 && m.screen == SCR_LOBBY);
    l.entry[4].who[0] = 0;
    CHECK(DO(MK_A, NIF_LOBBY) == ACT_LOOK && m.screen == SCR_SAVES && menu_in_lobby(&m));
    menu_saves(&m, &l);
    CHECK(DO(MK_DOWN, NIF_LOBBY) == 0 && DO(MK_A, NIF_LOBBY) == 0 && m.screen == SCR_LOBBY && m.save_id == 29);
    menu_row_text(&m, &c, 0, row, sizeof row);
    CHECK(!strcmp(row, "Save 29") && DO(MK_START, NIF_LOBBY) == ACT_REQUEST_START);
    CHECK(DO(MK_A, NIF_LOBBY) == ACT_LOOK);
    menu_saves(&m, &l);
    CHECK(m.cursor == 2 && DO(MK_X, NIF_LOBBY) == 0 && DO(0, NIF_LOBBY) == 0 && m.screen == SCR_SAVE_EDIT); // on the chosen one
    m.cursor = 1;
    CHECK(DO(MK_A, NIF_LOBBY) == ACT_SAVE);
    n = l, n.count = 1;
    menu_save_done(&m, &n, SAVE_NOT_READ, 0);
    CHECK(m.screen == SCR_MESSAGE && menu_in_lobby(&m) && !m.save_id && DO(MK_A, NIF_LOBBY) == 0 && m.screen == SCR_SAVES); // the chosen one is gone
    CHECK(DO(MK_B, NIF_LOBBY) == 0 && m.screen == SCR_LOBBY && DO(MK_A, NIF_LOBBY) == ACT_LOOK);
    CHECK(DO(0, NIF_ERROR) == ACT_LEAVE && m.screen == SCR_MESSAGE && !strcmp(m.message, "Bad news.") && !menu_in_lobby(&m));
    menu_saves(&m, &l); // late answers change nothing
    menu_save_done(&m, &l, SAVE_NOT_READ, 0);
    CHECK(m.screen == SCR_MESSAGE && !strcmp(m.message, "Bad news.") && DO(MK_A, NIF_OFF) == 0 && m.screen == SCR_ONLINE);
    char date[24];
    menu_date(1798329600, date, sizeof date);
    CHECK(!strcmp(date, "2026-12-27"));
    menu_date(0, date, sizeof date);
    CHECK(!date[0]);
#undef DO
}

static void test_menu(void) {
    Menu m;
    Config c;
    char row[80];
    config_defaults(&c);
    menu_init(&m);
#define UP(k, net) menu_update(&m, &c, k, net, true, "Bad news.")
    CHECK(UP(MK_START, NIF_OFF) == ACT_EXIT);
    CHECK(UP(MK_A, NIF_OFF) == ACT_LOOK && m.screen == SCR_SAVES && UP(MK_B, NIF_OFF) == 0 && m.screen == SCR_MAIN && m.cursor == 0);
    CHECK(UP(MK_DOWN, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_MULTI && menu_rows(&m, &c) == 3);
    CHECK(UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_ONLINE);
    menu_row_text(&m, &c, 0, row, sizeof row);
    CHECK(!strcmp(row, "Enter address") && menu_rows(&m, &c) == 2); // no address to edit yet
    menu_row_text(&m, &c, 1, row, sizeof row);
    CHECK(!strcmp(row, "Back") && UP(MK_DOWN, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_MULTI && m.cursor == 0);
    CHECK(UP(MK_A, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == ACT_ASK_SERVER);
    CHECK(menu_text(&m, &c, TEXT_SERVER, "nope") == 0 && m.screen == SCR_MESSAGE);
    CHECK(UP(MK_B, NIF_OFF) == 0 && m.screen == SCR_ONLINE && m.cursor == 0);
    CHECK(menu_text(&m, &c, TEXT_SERVER, NULL) == 0 && m.screen == SCR_ONLINE && m.cursor == 0 && menu_rows(&m, &c) == 2);
    CHECK(menu_text(&m, &c, TEXT_SERVER, "9.8.7.6:27885") == (ACT_SAVE_CONFIG | ACT_ASK_TAG) && !strcmp(c.server, "9.8.7.6"));
    menu_row_text(&m, &c, 0, row, sizeof row);
    CHECK(!strcmp(row, "Connect to 9.8.7.6") && m.cursor == 0 && menu_rows(&m, &c) == 3);
    CHECK(UP(MK_DOWN, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == ACT_ASK_SERVER); // "Edit address"
    CHECK(menu_text(&m, &c, TEXT_SERVER, NULL) == 0 && m.cursor == 1 && UP(MK_A, NIF_OFF) == ACT_ASK_SERVER);
    CHECK(menu_text(&m, &c, TEXT_SERVER, "nope") == 0 && UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_ONLINE && m.cursor == 1);
    CHECK(UP(MK_A, NIF_OFF) == ACT_ASK_SERVER && menu_text(&m, &c, TEXT_SERVER, "9.8.7.6") == ACT_SAVE_CONFIG && m.cursor == 0);
    CHECK(UP(MK_A, NIF_OFF) == ACT_ASK_TAG); // first time: a tag is needed
    CHECK(menu_text(&m, &c, TEXT_TAG, "Me") == (ACT_SAVE_CONFIG | ACT_CONNECT) && m.screen == SCR_CONNECTING);
    {
        Menu first = {.screen = SCR_ONLINE};
        Config none = c;
        none.server[0] = 0; // the first address: goes on by itself, one that is changed does not
        CHECK(menu_text(&first, &none, TEXT_SERVER, "9.8.7.6") == (ACT_SAVE_CONFIG | ACT_CONNECT) && first.screen == SCR_CONNECTING);
    }
    CHECK(UP(0, NIF_CONNECTING) == 0 && UP(MK_START, NIF_CONNECTING) == 0);
    CHECK(UP(0, NIF_LOBBY) == 0 && m.screen == SCR_LOBBY);
    CHECK(menu_update(&m, &c, MK_START, NIF_LOBBY, false, "") == 0);
    CHECK(UP(MK_START | MK_A, NIF_LOBBY) == 0 && m.screen == SCR_LOBBY && menu_rows(&m, &c) == 0); // a guest
    for (int host = 0; host < 2; host++) { // the collection room, for everybody, as soon as a save is chosen
        m.host = host, m.room = false;
        CHECK(UP(MK_SELECT, NIF_LOBBY) == 0 && m.screen == SCR_LOBBY);
        m.room = true;
        CHECK(UP(MK_SELECT, NIF_STARTING) == 0 && m.screen == SCR_LOBBY);
        CHECK(UP(MK_SELECT, NIF_LOBBY) == ACT_ROOM && m.screen == SCR_ROOM && menu_rows(&m, &c) == 0);
        menu_room_over(&m);
        CHECK(m.screen == SCR_LOBBY && UP(MK_SELECT | MK_B, NIF_LOBBY) == ACT_LEAVE); // B counts more
        m.screen = SCR_LOBBY;
        CHECK(UP(MK_SELECT, NIF_ERROR) == ACT_LEAVE && m.screen == SCR_MESSAGE); // it broke in the room
        m.screen = SCR_LOBBY;
        CHECK(UP(0, NIF_PLAYING) == ACT_PLAY_ONLINE); // and the game began in it
        m.screen = SCR_LOBBY;
    }
    m.host = true;
    CHECK(!m.save_id && UP(MK_START, NIF_LOBBY) == ACT_LOOK && m.screen == SCR_SAVES); // nothing is chosen by itself
    static SaveList none = {.next_id = 1, .next_order = 1};
    menu_saves(&m, &none);
    CHECK(menu_rows(&m, &c) == 1 && !m.cursor && UP(MK_X, NIF_LOBBY) == 0 && UP(MK_A, NIF_LOBBY) == 0 && m.screen == SCR_LOBBY && m.save_id == SAVE_NEW);
    menu_row_text(&m, &c, 0, row, sizeof row);
    CHECK(!strcmp(row, "New save") && menu_update(&m, &c, MK_START, NIF_LOBBY, false, "") == 0);
    CHECK(UP(MK_START, NIF_LOBBY) == ACT_REQUEST_START && UP(MK_START, NIF_STARTING) == 0);
    CHECK(UP(0, NIF_PLAYING) == ACT_PLAY_ONLINE && m.screen == SCR_GAME);
    menu_game_over(&m, true, "Lost.");
    CHECK(m.screen == SCR_MESSAGE && !strcmp(m.message, "Lost.") && UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_ONLINE);
    CHECK(UP(MK_A, NIF_OFF) == ACT_CONNECT && UP(0, NIF_ERROR) == ACT_LEAVE && !strcmp(m.message, "Bad news."));
    CHECK(UP(MK_A, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == ACT_CONNECT && UP(MK_B, NIF_LOBBY) == ACT_LEAVE);
    CHECK(m.screen == SCR_ONLINE);

    CHECK(UP(MK_B, NIF_OFF) == 0 && m.screen == SCR_MULTI && UP(MK_B, NIF_OFF) == 0 && m.screen == SCR_MAIN && m.cursor == 1); // on the row it came from

    menu_init(&m);
    m.screen = SCR_SETTINGS, m.cursor = 4;
    menu_row_text(&m, &c, 4, row, sizeof row);
    CHECK(!strcmp(row, "Speed test") && menu_rows(&m, &c) == 6);
    CHECK(UP(MK_A, NIF_OFF) == ACT_SPEED_TEST && m.screen == SCR_SETTINGS && m.cursor == 4);
    menu_row_text(&m, &c, 5, row, sizeof row);
    CHECK(!strcmp(row, "Credits") && UP(MK_DOWN, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_CREDITS && menu_rows(&m, &c) == 0);
    CHECK(UP(MK_START | MK_UP | MK_DOWN, NIF_OFF) == 0 && m.screen == SCR_CREDITS);
    CHECK(UP(MK_B, NIF_OFF) == 0 && m.screen == SCR_SETTINGS && m.cursor == 5); // on the row it came from
    CHECK(UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_CREDITS && UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_SETTINGS && m.cursor == 5);
    m.cursor = 2;
    CHECK(UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_BUTTONS && !m.cursor && menu_rows(&m, &c) == GAME_BUTTONS && !m.choosing);
    menu_row_text(&m, &c, 0, row, sizeof row);
    CHECK(!strcmp(row, "Jump: A") && UP(MK_X, NIF_OFF) == 0);
    m.pressed = 1; // the A that begins it is not the answer
    CHECK(UP(MK_A, NIF_OFF) == 0 && m.choosing && c.button[0] == 0);
    m.pressed = 0;
    CHECK(UP(0, NIF_OFF) == 0 && UP(MK_UP, NIF_OFF) == 0 && m.choosing && !m.cursor); // the Circle Pad
    m.pressed = 2;
    CHECK(UP(MK_B, NIF_OFF) == ACT_SAVE_CONFIG && !m.choosing && m.screen == SCR_BUTTONS && c.button[0] == 1 && c.button[1] == 0);
    menu_row_text(&m, &c, 0, row, sizeof row);
    CHECK(!strcmp(row, "Jump: B") && UP(MK_A, NIF_OFF) == 0 && m.choosing);
    m.pressed = 0;
    CHECK(UP(MK_TAP, NIF_OFF) == 0 && !m.choosing && c.button[0] == 1); // a finger ends it
    CHECK(UP(MK_UP, NIF_OFF) == 0 && m.cursor == GAME_BUTTONS - 1 && m.first == GAME_BUTTONS - MENU_LIST_ROWS); // round to the end
    CHECK(UP(MK_X, NIF_OFF) == ACT_SAVE_CONFIG && buttons_are_default(c.button));
    CHECK(UP(MK_B, NIF_OFF) == 0 && m.screen == SCR_SETTINGS && m.cursor == 2);
    m.cursor = 3;
    CHECK(UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_LINK && !c.mac_link && menu_rows(&m, &c) == 3);
    menu_row_text(&m, &c, 1, row, sizeof row);
    CHECK(!strcmp(row, "Wireless test")); // nothing to forget while it is off
    CHECK(UP(MK_DOWN, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == ACT_WIRELESS_TEST && m.screen == SCR_LINK && UP(MK_UP, NIF_OFF) == 0);
    CHECK(UP(MK_A, NIF_OFF) == (ACT_SAVE_CONFIG | ACT_LINK) && c.mac_link && menu_rows(&m, &c) == 4);
    m.cursor = 2;
    CHECK(UP(MK_A, NIF_OFF) == ACT_WIRELESS_TEST);
    m.cursor = 0;
    CHECK(UP(MK_DOWN, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_FORGET);
    CHECK(UP(MK_START | MK_UP, NIF_OFF) == 0 && m.screen == SCR_FORGET);
    CHECK(UP(MK_B, NIF_OFF) == 0 && m.screen == SCR_LINK);
    m.cursor = 1;
    CHECK(UP(MK_A, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == ACT_FORGET && m.screen == SCR_LINK && c.mac_link);
    CHECK(UP(MK_UP, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == (ACT_SAVE_CONFIG | ACT_LINK) && !c.mac_link && m.cursor < menu_rows(&m, &c));
    CHECK(UP(MK_B, NIF_OFF) == 0 && m.screen == SCR_SETTINGS && UP(MK_B, NIF_OFF) == 0 && m.screen == SCR_MAIN);

    static SaveList l[2];
    bool looking = false, saving = false;
    int now = 0;
    bool session = false; // random use: the session never outlives its screens
    for (int i = 0; i < 1000000; i++) {
        unsigned act = menu_update(&m, &c, rnd(3) ? 1u << rnd(9) : rnd(512),
                                   session ? (NifState)rnd(NIF_ERROR + 1) : NIF_OFF, rnd(2), "Oh no.");
        if (act & ACT_ASK_NAME) {
            static const char *const names[] = {NULL, "", "Ann and me", " x", "12345678901234567", "1234567890123456"};
            act |= menu_text(&m, &c, TEXT_NAME, names[rnd(6)]);
        }
        if (act & (ACT_ASK_SERVER | ACT_ASK_TAG)) {
            static const char *const texts[] = {NULL, "", "1.2.3.4", "x", " x", "1.2.3.4:99", "a b", "1234567890123"};
            CHECK(!session);
            act |= menu_text(&m, &c, act & ACT_ASK_TAG ? TEXT_TAG : TEXT_SERVER, texts[rnd(8)]);
        }
        CHECK(!(act & ACT_LEAVE) || session);
        if (act & ACT_LEAVE) session = false;
        CHECK(!(act & ACT_CONNECT) || (!session && c.server[0] && c.tag[0]));
        if (act & ACT_CONNECT) session = true;
        if (act & ACT_PLAY_SINGLE) CHECK(!session);
        if (act & ACT_PLAY_ONLINE) CHECK(session);
        if (m.screen == SCR_GAME) {
            CHECK(act & (ACT_PLAY_SINGLE | ACT_PLAY_ONLINE));
            CHECK((act & ACT_PLAY_ONLINE) || m.save_id == SAVE_NEW || (m.save_id > 0 && !m.save.damaged));
            act |= menu_game_over(&m, session, rnd(2) ? "Over." : NULL);
            session = false;
        }
        CHECK(!(act & ACT_REQUEST_START) || (session && m.host && m.save_id && m.screen == SCR_LOBBY));
        CHECK(!(act & ACT_SAVE) || (m.save_busy && m.screen == SCR_SAVE_EDIT && menu_save_by(&m, m.save_edit)));
        CHECK(!(act & ACT_SAVE) || m.save_do == SAVE_DELETE || !menu_save_by(&m, m.save_edit)->damaged);
        CHECK(session == menu_in_lobby(&m));
        CHECK(!(act & ACT_LOOK) || m.screen == SCR_SAVES);
        looking |= (act & ACT_LOOK) != 0;
        CHECK(!(act & ACT_SAVE) || !saving);
        saving |= (act & ACT_SAVE) != 0;
        CHECK(m.list || m.screen != SCR_SAVES || looking);
        if (looking && rnd(4) == 0) looking = false, now = !now, some_saves(&l[now], rnd(20)), l[now].entry[2].damaged = l[now].count > 2, menu_saves(&m, &l[now]);
        if (saving && !looking && rnd(4) == 0) saving = false, now = !now, some_saves(&l[now], rnd(20)), menu_save_done(&m, &l[now], (SaveResult)rnd(4), 1 + rnd(20));
        if (rnd(9) == 0) menu_scroll(&m, rnd(9) - 4);
        CHECK(m.first >= 0 && (m.screen != SCR_SAVES || (m.cursor >= m.first && m.cursor < m.first + MENU_LIST_ROWS)));
        CHECK(!m.ask_delete || m.screen == SCR_SAVE_EDIT || menu_in_lobby(&m) == session);
        m.host = rnd(3) != 0;
        CHECK(m.cursor >= 0 && (m.cursor == 0 || m.cursor < menu_rows(&m, &c)));
        CHECK(!(act & ACT_FORGET) || c.mac_link);
        CHECK(m.screen != SCR_MESSAGE || m.message[0]);
    }
}

static void test_link_question(void) {
    LinkQuestion q;
    link_question_init(&q);
    CHECK(link_question(&q, -1, 1000, MK_A) == LINK_NO_QUESTION);
    CHECK(link_question(&q, 7, 2000, MK_A) == LINK_ASKING && q.number == 7);
    CHECK(link_question(&q, 7, 2000 + LINK_WAIT_MS - 1, MK_A | MK_B) == LINK_ASKING);
    CHECK(link_question(&q, 7, 2000 + LINK_WAIT_MS, MK_START | MK_UP) == LINK_ASKING);
    CHECK(link_question(&q, 8, 3000, MK_A) == LINK_ASKING && q.number == 8); // another number: read it first
    CHECK(link_question(&q, 8, 3600, MK_A) == LINK_YES && q.number == 8);
    CHECK(link_question(&q, 8, 3616, MK_A) == LINK_NO_QUESTION); // once
    CHECK(link_question(&q, 9, 3632, 0) == LINK_ASKING && link_question(&q, 9, 4200, MK_A | MK_B) == LINK_NO && q.number == 9);
    CHECK(link_question(&q, -1, 4216, 0) == LINK_NO_QUESTION);
    CHECK(link_question(&q, 9, 4232, MK_A) == LINK_ASKING); // the same number once more is a new question
    CHECK(link_question(&q, -1, 5000, MK_A) == LINK_NO_QUESTION); // too late
    CHECK(link_question(&q, 0, 6000, 0) == LINK_ASKING && link_question(&q, 0, 6500, MK_A) == LINK_YES && q.number == 0);
}

static int tile_file(const char *in, const char *out) {
    static uint16_t src[240 * 160] __attribute__((aligned(4))), dst[256 * 256];
    FILE *f = fopen(in, "rb"), *g = fopen(out, "wb");
    if (!f || !g || fread(src, 2, 240 * 160, f) != 240 * 160) return 1;
    video_tile(src, dst);
    fwrite(dst, 2, 256 * 256, g);
    return fclose(f) || fclose(g);
}

static void test_waiting(void) {
    // Stutters: gaps up to a second say nothing, however many there are.
    Waiting w = {0};
    uint64_t ms = 5000;
    uint32_t frame = 100;
    for (int i = 0; i < 400; i++) {
        ms += i % 7 ? 16 : 60 + i * 2, frame++;
        CHECK(waiting_step(&w, ms, frame, 2, 100) == WAITING_NO);
    }
    // One standstill of 8 s, then the game runs on.
    int said = 0, changes = 0, was = WAITING_NO;
    uint64_t from = ms, came = 0, went = 0;
    for (int i = 0; i < 900; i++) {
        ms += 16;
        if (ms - from > 8000) frame++;
        int now = waiting_step(&w, ms, frame, 2, 90);
        CHECK(now == WAITING_NO || now == 2);
        if (now != was) changes++, *(now == 2 ? &came : &went) = ms - from;
        was = now, said += now == 2;
    }
    CHECK(changes == 2 && came >= 1000 && came < 1020 && went > 8000 && went < 8500 && said > 400);
    // While it shows, single frames or short bursts do not make it blink. A new reason has to last.
    from = ms;
    for (; ms - from < 1100; ms += 16) was = waiting_step(&w, ms, frame, 1, 90);
    CHECK(was == 1);
    for (int i = 0; i < 40; i++) {
        frame += i % 3;
        for (int k = 0; k < 20; k++) {
            ms += 16;
            CHECK(waiting_step(&w, ms, frame, i % 2 && k < 15 ? 3 : 1, 90) == 1);
        }
    }
    for (int i = 0; i < 40; i++) ms += 16, was = waiting_step(&w, ms, frame, 1, 1000 + i * 16);
    CHECK(was == WAITING_OWN);
    for (int i = 0; i < 40; i++) ms += 16, was = waiting_step(&w, ms, frame, 1, 20);
    CHECK(was == 1); // the own connection is back, but Ben is still missing
    for (int i = 0; i < 30; i++) ms += 16, frame++, was = waiting_step(&w, ms, frame, 1, 20);
    CHECK(was == WAITING_NO);
    w = (Waiting){0}; // nobody to wait for and all is heard: nothing true to say
    for (int i = 0; i < 200; i++) {
        ms += 16;
        CHECK(waiting_step(&w, ms, frame, -1, 20) == WAITING_NO);
    }
}

static void test_dropped(void) {
    static NifLobby l; // Ann here, Ben, Cleo; nobody in the last slot
    static const char *const tag[3] = {"Ann", "Ben", "Cleo"};
    Dropped d;
    char s[160] = "";
    for (int i = 0; i < 3; i++) l.player[i].present = true, snprintf(l.player[i].tag, sizeof l.player[i].tag, "%s", tag[i]);
    dropped_begin(&d);
    CHECK(people_here(&l, 8) == 7 && !dropped_news(&d, &l, 8, s, sizeof s)); // an empty slot is no news
    CHECK(people_here(&l, 0) == 7); // before the first frame
    l.player[1].gone = NIF_LOST;
    CHECK(people_here(&l, 8 | 2) == 5 && dropped_news(&d, &l, 8 | 2, s, sizeof s));
    CHECK(!strcmp(s, "Ben 已掉线。"));
    CHECK(!dropped_news(&d, &l, 8 | 2, s, sizeof s)); // told once
    l.player[2].gone = NIF_LEFT;
    CHECK(dropped_news(&d, &l, 8 | 4 | 2, s, sizeof s) && !strcmp(s, "Cleo 已离开。"));
    CHECK(people_here(&l, 14) == 1 && l.player[1].present); // the names stay for the save
    dropped_begin(&d);
    CHECK(dropped_news(&d, &l, 14, s, sizeof s) && !strcmp(s, "Ben 已掉线。\nCleo 已离开。"));
    // The names: free places from the start, and who is gone from the frame the mask says, whatever anybody is called.
    for (int mask = 0; mask < 16; mask++)
        for (int i = 0; i < 4; i++) CHECK(!strcmp(name_here(&l, (uint8_t)mask, i), i == 3 || mask >> i & 1 ? "CPU" : tag[i]));
    strcpy(l.player[1].tag, "CPU"), dropped_begin(&d);
    CHECK(people_here(&l, 8) == 7 && !dropped_news(&d, &l, 8, s, sizeof s) && dropped_news(&d, &l, 8 | 2, s, sizeof s) && !strcmp(s, "CPU 已掉线。"));
    for (int i = 0; i < 4; i++) l.player[i].present = true, l.player[i].gone = NIF_LOST, strcpy(l.player[i].tag, "WWWWWWWWWWWW");
    dropped_begin(&d);
    CHECK(dropped_news(&d, &l, 6, s, sizeof s) && !strcmp(s, "WWWWWWWWWWWW 已掉线。\nWWWWWWWWWWWW 已掉线。"));
    dropped_begin(&d);
    CHECK(dropped_news(&d, &l, 14, s, sizeof s) && !strcmp(s, "WWWWWWWWWWWW, WWWWWWWWWWWW\n和 WWWWWWWWWWWW 已掉线。"));
    for (int i = 0; i < 3; i++) strcpy(l.player[i + 1].tag, tag[i]), l.player[i + 1].gone = NIF_LEFT;
    dropped_begin(&d);
    CHECK(dropped_news(&d, &l, 14, s, sizeof s) && !strcmp(s, "Ann, Ben\n和 Cleo 已离开。"));
    l.player[2].gone = NIF_LOST, dropped_begin(&d);
    CHECK(dropped_news(&d, &l, 14, s, sizeof s) && !strcmp(s, "Ann, Ben\n和 Cleo 已断开连接。"));
}

// Whose Kirby is sprayed in the lobby.
static void test_paints(void) {
    Paints p = {0};
    NifLobby l = {.local_slot = 2, .player = {{.present = true, .tag = "Ann", .colour = NIF_OWN_COLOUR, .colour_picks = 7}, {.present = true, .tag = "Ben", .colour = 3},
                                              {.present = true, .tag = "Me", .colour = 1}}};
#define LOOK(seen) paints_look(&p, &l, seen)
    CHECK(LOOK(false) == 0 && LOOK(true) == 0); // whatever the numbers are at first
    l.player[0].colour = 5, l.player[0].colour_picks++;
    CHECK(LOOK(true) == 1 && LOOK(true) == 0); // at once, and only once
    l.player[1].colour = 9, l.player[1].colour_picks = 255;
    CHECK(LOOK(false) == 0 && LOOK(true) == 0); // while this player was in the room, or the page still dark: not afterwards
    l.player[2].colour = 6, l.player[2].colour_picks++;
    CHECK(LOOK(false) == 0 && LOOK(true) == 0);
    l.player[2].colour_picks++; // the own one, seen in the room, not even if the lobby is there already
    CHECK(LOOK(true) == 0);
    l.player[0].colour_picks++, l.player[1].colour_picks++; // round the end: 255, 0
    CHECK(LOOK(true) == 3);
    l.player[0].colour = NIF_OWN_COLOUR, l.player[1].colour = 0; // the host chose another save
    CHECK(LOOK(true) == 0);
    l.player[3] = (NifPlayer){.present = true, .tag = "Cleo", .colour = 8, .colour_picks = 1}; // joins
    CHECK(LOOK(true) == 0);
    l.player[1] = (NifPlayer){.present = true, .tag = "Dan", .colour = 4, .colour_picks = 9}; // in the place of Ben, who left meanwhile
    CHECK(LOOK(true) == 0);
    l.player[3].present = false;
    CHECK(LOOK(true) == 0);
    l.player[3].present = true, l.player[3].colour_picks++;
    CHECK(LOOK(true) == 0); // again
#undef LOOK
}

int main(int argc, char **argv) {
    if (argc == 4 && !strcmp(argv[1], "--tile")) return tile_file(argv[2], argv[3]);
    if (argc != 2) return 2;
#define RUN(t) printf("%s\n", #t), t
    RUN(test_sha1)();
    RUN(test_roms)();
    RUN(test_netaddr)();
    RUN(test_nametag)();
    RUN(test_romread)(argv[1]);
    RUN(test_fade)();
    RUN(test_config)();
    RUN(test_keys)();
    RUN(test_buttons)();
    RUN(test_combo)();
    RUN(test_log)();
    RUN(test_pacing)();
    RUN(test_audio)();
    RUN(test_video)();
    RUN(test_savetrack)();
    RUN(test_savetrack_online_end)();
    RUN(test_savetrack_rollback)();
    RUN(test_savetrack_past)();
    RUN(test_files)(argv[1]);
    RUN(test_over)();
    RUN(test_stub_and_net)();
    RUN(test_dropped)();
    RUN(test_waiting)();
    RUN(test_paints)();
    RUN(test_menu_saves)();
    RUN(test_menu)();
    RUN(test_menu_local)();
    RUN(test_menu_sound)();
    RUN(test_update)();
    test_link_question();
    printf("all passed, %lu checks\n", checks);
    return 0;
}
