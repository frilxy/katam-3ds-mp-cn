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
#include "../source/romread.h"
#include "../source/savegames.h"
#include "../source/saveinfo.h"
#include "../source/savetrack.h"
#include "../source/sha1.h"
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
            CHECK(strstr(msg, r->name) && strstr(msg, r->code));
        }
    }
    CHECK(supported >= 1);
    CHECK(rom_identify(16777216, none, (const uint8_t *)"\xff\0zz", &info) == ROM_UNKNOWN && !info);
    for (int s = ROM_OK; s <= ROM_UNKNOWN; s++)
        for (int i = -1; i < rom_table_count; i++) {
            rom_message((RomStatus)s, i < 0 ? NULL : &rom_table[i], msg, sizeof msg);
            CHECK(msg[0] && strlen(msg) < sizeof msg - 1 && msg[strlen(msg) - 1] == '.');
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
    s = "nametag= Bob\nserver=nowhere\npicture=yes\nbig_picture=0\n";
    config_parse(&c, s, strlen(s));
    config_defaults(&d);
    CHECK(!memcmp(&c, &d, sizeof c));
    static const char *const bits[] = {"nametag=", "server=", "picture=", "classic_1.5x", "classic_1x", "late_input=", "mac_link=", "\n", "\r\n", "=", "1.2.3.4", ":99",
                                       "Kirby Fan", "0", "1", " ", "\xff"};
    for (int i = 0; i < 300000; i++) {
        char raw[200];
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
              c.late_input == d.late_input && c.mac_link == d.mac_link);
    }
}

static void test_keys(void) {
    CHECK(keys_to_gba(0x3FF & ~0xF0u) == 0x30F);
    CHECK(keys_to_gba(1u << 28) == 0x10 && keys_to_gba(1u << 29) == 0x20 && keys_to_gba(1u << 30) == 0x40 &&
          keys_to_gba(1u << 31) == 0x80);
    CHECK(keys_to_gba(1u << 28 | 0x20) == 0 && keys_to_gba(0x50) == 0x50);
    CHECK(keys_to_gba(0x0F00FC00u) == 0); // X Y ZL ZR touch C-stick never reach the game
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

static void test_saveinfo(const char *dir) {
    char text[SAVEINFO_TEXT];
    SaveInfo a, b, c, none = {0};
    int min;
    CHECK(saveinfo_crc("123456789", 9) == 0xCBF43926 && saveinfo_crc("", 0) == 0);
    const char *const tags[4] = {"Ann", NULL, "Ben", "Cleo"}, *const long_tags[4] = {"WWWWWWWWWWWW", "WWWWWWWWWWWW", "WWWWWWWWWWWW", "WWWWWWWWWWWW"};
    char names[64];
    saveinfo_names(names, sizeof names, tags, 4);
    CHECK(!strcmp(names, "Ann, Ben and Cleo"));
    saveinfo_names(names, sizeof names, tags, 1);
    CHECK(!strcmp(names, "Ann"));
    saveinfo_names(names, sizeof names, long_tags, 4);
    CHECK(strlen(names) == 4 * 12 + 2 + 2 + 5);

    // Text and back, with the longest history. Damage at any place is noticed or changes nothing else.
    saveinfo_begin(&a, NULL, 0xFFFFFFFF, 1, names);
    a.crc = 1, a.frame = UINT32_MAX, a.refused = 0xDEADBEEF;
    for (uint32_t s = 2; s < 40; s++) {
        saveinfo_begin(&b, &a, a.crc, s, names);
        CHECK(b.befores == (s < 33 ? (int)s : 32) && b.before[0] == s - 1 && b.refused == 0xDEADBEEF);
        b.crc = s, b.frame = UINT32_MAX, a = b;
    }
    size_t n = saveinfo_format(&a, text);
    CHECK(n < SAVEINFO_TEXT);
    saveinfo_parse(&b, text, n);
    CHECK(b.ok && b.crc == a.crc && b.game == a.game && b.frame == a.frame && b.befores == 32 && !memcmp(b.before, a.before, sizeof a.before) && !strcmp(b.names, a.names));
    for (size_t cut = 0; cut < n; cut++) {
        saveinfo_parse(&b, text, cut);
        CHECK(!b.ok && !b.befores);
    }
    for (int i = 0; i < 200000; i++) {
        char bad[SAVEINFO_TEXT];
        memcpy(bad, text, n);
        for (uint32_t k = 1 + rnd(3); k--;) bad[rnd((uint32_t)n)] = (char)rnd(256);
        saveinfo_parse(&b, bad, n);
        CHECK(b.befores >= 0 && b.befores <= SAVEINFO_BEFORE && strlen(b.names) < sizeof b.names);
    }

    // The rules, in both directions.
    saveinfo_begin(&a, NULL, 10, 100, "Ann and Ben"), a.crc = 11, a.frame = 5000;
    b = a, b.crc = 12, b.frame = 5000 + 12 * 3600 + 5;
    CHECK(saveinfo_compare(11, &a, 11, &none, &min) == SAVE_SAME);
    CHECK(saveinfo_compare(11, &a, 12, &b, &min) == SAVE_SHARED_NEWER && min == 12);
    CHECK(saveinfo_compare(12, &b, 11, &a, &min) == SAVE_OWN_NEWER && min == 12);
    CHECK(saveinfo_compare(10, &none, 12, &b, &min) == SAVE_SHARED_NEWER && min == -1); // the leader left before the first save
    saveinfo_begin(&c, &b, 12, 101, "Ben"), c.crc = 13, c.frame = 60; // the next session: the frames start again
    CHECK(saveinfo_compare(12, &b, 13, &c, &min) == SAVE_SHARED_NEWER && min == -1 && saveinfo_compare(13, &c, 12, &b, &min) == SAVE_OWN_NEWER);
    CHECK(saveinfo_compare(10, &none, 13, &c, &min) == SAVE_SHARED_NEWER);
    CHECK(saveinfo_compare(11, &a, 13, &c, &min) == SAVE_UNKNOWN); // left in the middle: two continuations
    CHECK(saveinfo_compare(12, &none, 11, &none, &min) == SAVE_UNKNOWN && saveinfo_compare(9, &none, 13, &c, &min) == SAVE_UNKNOWN);
    a.game = b.game = 0;
    CHECK(saveinfo_compare(11, &a, 12, &b, &min) == SAVE_UNKNOWN);
    a.game = b.game = 100, b.frame = a.frame;
    CHECK(saveinfo_compare(11, &a, 12, &b, &min) == SAVE_UNKNOWN);

    // Continuing the shared game, with the power cut at every step: both games are always on the card.
    char own[200], kept[200], path[220], buf[8];
    snprintf(own, sizeof own, "%s/o.sav", dir), snprintf(kept, sizeof kept, "%s/o-kept-1.sav", dir);
    static const char *const files[] = {"o.sav", "o.info", "o-kept-1.sav", "o-kept-1.info", "o-kept-2.sav", "o-kept-2.info"}, *const ends[] = {"", ".new", ".bak"};
    int done = 0;
    for (int cut = 0; cut < 32; cut++) {
        for (int f = 0; f < 6; f++) for (int e = 0; e < 3; e++) snprintf(path, sizeof path, "%s/%s%s", dir, files[f], ends[e]), remove(path);
        a.crc = saveinfo_crc("OWN!", 4), b.crc = saveinfo_crc("SHAR", 4);
        CHECK(file_save(own, "OWN!", 4) && saveinfo_store(own, &a) && saveinfo_load(own, a.crc, &c) && c.frame == a.frame && !saveinfo_load(own, 5, &c) && !c.ok);
        files_fault_after = cut;
        bool ok = saveinfo_adopt(own, "OWN!", &a, "SHAR", &b, 4);
        bool finished = cut == 0 || files_fault_after > 0;
        files_fault_after = 0;
        CHECK(file_load(own, buf, sizeof buf, &n) == FILE_OK && n == 4);
        bool changed = !memcmp(buf, "SHAR", 4);
        CHECK(changed || !memcmp(buf, "OWN!", 4));
        CHECK(!ok || changed);
        if (changed) CHECK(file_load(kept, buf, sizeof buf, &n) == FILE_OK && !memcmp(buf, "OWN!", 4) && saveinfo_load(kept, a.crc, &c) && c.ok);
        if (finished) {
            CHECK(ok && saveinfo_load(own, b.crc, &c));
            done++;
        }
    }
    CHECK(done > 1);
    CHECK(saveinfo_adopt(own, "SHAR", &b, "THRD", &none, 4) && file_load(kept, buf, sizeof buf, &n) == FILE_OK && !memcmp(buf, "OWN!", 4)); // never replaced
    snprintf(path, sizeof path, "%s/o-kept-2.sav", dir);
    CHECK(file_load(path, buf, sizeof buf, &n) == FILE_OK && !memcmp(buf, "SHAR", 4));
    CHECK(!saveinfo_load(own, saveinfo_crc("THRD", 4), &c)); // the old .info does not fit any more

    // A guest's saves: an older game that the session did not begin with is kept, once, wherever the power is cut.
    done = 0;
    for (int cut = 0; cut < 40; cut++) {
        for (int f = 0; f < 6; f++) for (int e = 0; e < 3; e++) snprintf(path, sizeof path, "%s/%s%s", dir, files[f], ends[e]), remove(path);
        CHECK(file_save(own, "OWN!", 4) && saveinfo_store(own, &a));
        SaveSession one = {.base = 77, .game = 5, .names = "Ann and Ben"}, two = {.base = saveinfo_crc("NEW2", 4), .game = 6};
        files_fault_after = cut;
        bool ok = saveinfo_write(&one, own, "NEW1", 4, 100);
        bool finished = cut == 0 || files_fault_after > 0;
        files_fault_after = 0;
        CHECK(file_load(own, buf, sizeof buf, &n) == FILE_OK && n == 4);
        CHECK(!ok || !memcmp(buf, "NEW1", 4));
        if (memcmp(buf, "OWN!", 4)) CHECK(file_load(kept, buf, sizeof buf, &n) == FILE_OK && !memcmp(buf, "OWN!", 4) && saveinfo_load(kept, a.crc, &c));
        done += finished;
        CHECK(saveinfo_write(&one, own, "NEW2", 4, 200) && saveinfo_load(own, saveinfo_crc("NEW2", 4), &c)); // trying again
        CHECK(c.game == 5 && c.frame == 200 && c.befores == 1 && c.before[0] == 77 && !strcmp(c.names, "Ann and Ben"));
        CHECK(saveinfo_write(&two, own, "NEW3", 4, 50) && saveinfo_load(own, saveinfo_crc("NEW3", 4), &c) && c.game == 6 && c.befores == 2 && c.before[1] == 77);
        CHECK(file_load(kept, buf, sizeof buf, &n) == FILE_OK && !memcmp(buf, "OWN!", 4));
        if (finished) {
            snprintf(path, sizeof path, "%s/o-kept-2.sav", dir);
            CHECK(file_load(path, buf, sizeof buf, &n) == FILE_MISSING);
        }
    }
    CHECK(done > 1);
    CHECK(!saveinfo_adopt("/nonexistent-dir/o.sav", "OWN!", &a, "SHAR", &b, 4) && !saveinfo_store("no-ending", &a));
    for (int f = 0; f < 6; f++) for (int e = 0; e < 3; e++) snprintf(path, sizeof path, "%s/%s%s", dir, files[f], ends[e]), remove(path);
}

// --- Saves of the game -------------------------------------------------------------------

// Fills a file of an image with progress: so many rooms, both copies. 0: empty.
static void put_file(uint8_t *im, int file, int rooms) {
    enum { PART = 8 + 0x30C };
    uint8_t *at = im + 24 + file * 2 * PART, *data = at + 8;
    unsigned sum = 0;
    memset(at, 0, PART);
    for (int i = 0; i < rooms; i++) data[0xA0 + 2 * (8 + i) + 1] = 0x80;
    for (int i = 0; i < 0x30C; i += 2) sum += data[i] | (unsigned)data[i + 1] << 8;
    const unsigned head[4] = {sum & 0xFFFF, ~sum & 0xFFFF, (~sum + 1) & 0xFFFF, 0};
    for (int i = 0; i < 4; i++) at[2 * i] = (uint8_t)head[i], at[2 * i + 1] = (uint8_t)(head[i] >> 8);
    memcpy(at + PART, at, PART);
}

static void make_save(uint8_t *im, int a, int b, int c) {
    memset(im, 0xFF, KATAM_SAVE_SIZE);
    katam_save_repair(im);
    put_file(im, 0, a), put_file(im, 1, b), put_file(im, 2, c);
}

static void spoil_file(uint8_t *im, int file) { im[24 + file * 2 * 788 + 300] ^= 0x55, im[24 + (file * 2 + 1) * 788 + 300] ^= 0x55; }

static char save_dir[160];
static void wipe_saves(void) {
    DIR *d = opendir(save_dir);
    char path[420];
    for (struct dirent *e; d && (e = readdir(d)) != NULL;)
        if (e->d_name[0] != '.') snprintf(path, sizeof path, "%s/%s", save_dir, e->d_name), remove(path);
    if (d) closedir(d);
}

static int count_saves(const char *part) {
    DIR *d = opendir(save_dir);
    int n = 0;
    for (struct dirent *e; d && (e = readdir(d)) != NULL;) n += strstr(e->d_name, part) != NULL && !strstr(e->d_name, ".new");
    if (d) closedir(d);
    return n;
}

static bool same_file(const char *path, const uint8_t *want) {
    static uint8_t have[KATAM_SAVE_SIZE];
    size_t n;
    return file_load(path, have, sizeof have, &n) == FILE_OK && n == sizeof have && !memcmp(have, want, n);
}

static void test_savegames(const char *dir) {
    static uint8_t own[KATAM_SAVE_SIZE], group[KATAM_SAVE_SIZE], single[KATAM_SAVE_SIZE], old[KATAM_SAVE_SIZE], out[KATAM_SAVE_SIZE], blank[KATAM_SAVE_SIZE];
    char po[200], pg[200], ps[200], kept[SAVEINFO_PATH], path[220], news[160];
    KatamSaveFile f[3];
    int last;
    snprintf(save_dir, sizeof save_dir, "%s/s", dir);
    mkdir(save_dir, 0777);
    snprintf(po, sizeof po, "%s/online.sav", save_dir), snprintf(pg, sizeof pg, "%s/online-guest.sav", save_dir), snprintf(ps, sizeof ps, "%s/single.sav", save_dir);
    const SavePaths at = {po, pg, ps};
    Saves s;
    uint32_t refused;
    make_save(own, 100, 0, 0), make_save(group, 150, 0, 0), make_save(single, 30, 200, 0);
    CHECK(katam_save_finish_tutorial(own) && katam_save_finish_tutorial(group)); // as every online game begins
    CHECK(katam_save_files(single, f, &last) == KATAM_SAVE_OK && f[0].used && f[1].percent == 27 && !f[2].used && f[2].valid);

    // Nothing at all, then a console that only knows single play. Looking and hosting never change that save.
    wipe_saves();
    savegames_look(&at, &s);
    CHECK(!s.own.there && !s.group.there && !s.single.there && s.last == -1 && !s.own.unreadable && !s.single.damaged);
    CHECK(!savegames_host(&at, GAME_NEW, 0, out, &refused) && !refused && katam_save_files(out, f, &last) == KATAM_SAVE_OK && f[0].used && !f[0].percent && !f[1].used);
    CHECK(file_save(ps, single, sizeof single));
    savegames_look(&at, &s);
    CHECK(s.single.there && s.last == -1);
    CHECK(!savegames_host(&at, GAME_SINGLE, 1, out, &refused));
    CHECK(katam_save_files(out, f, &last) == KATAM_SAVE_OK && last == 0 && f[0].percent == 27 && !f[1].used && !f[2].used); // the others get no other file
    memcpy(blank, out, sizeof blank);
    CHECK(katam_save_finish_tutorial(blank) && !memcmp(blank, out, sizeof blank)); // it is finished in the copy, and only there
    CHECK(savegames_host(&at, GAME_SINGLE, 2, out, &refused) != NULL); // empty
    CHECK(savegames_host(&at, GAME_OWN, 0, out, &refused) != NULL && savegames_host(&at, GAME_GROUP, 0, out, &refused) != NULL);
    CHECK(same_file(ps, single) && count_saves("") == 3); // with . and ..

    // Which online save was played last, by the sessions and not by a clock. Player 1 first, then as a guest.
    SaveSession one = {.base = 1, .game = 7, .names = "Ann and Ben", .other = pg}, two = {.base = 2, .game = 8, .names = "Cleo and Ann", .other = po};
    CHECK(saveinfo_write(&one, po, own, sizeof own, 100));
    savegames_look(&at, &s);
    CHECK(s.last == GAME_OWN && s.own.info.played == 1 && s.own.file[0].percent == 13);
    CHECK(saveinfo_write(&two, pg, group, sizeof group, 50));
    savegames_look(&at, &s);
    CHECK(s.last == GAME_GROUP && s.group.info.played == 2 && s.order == SAVE_UNKNOWN && !s.refused);
    SaveSession three = {.base = s.own.crc, .game = 9, .names = "Ann and Dan", .other = pg, .refused = s.group.crc};
    own[0x7000] ^= 1;
    CHECK(saveinfo_write(&three, po, own, sizeof own, 10));
    savegames_look(&at, &s);
    CHECK(s.last == GAME_OWN && s.own.info.played == 3 && s.refused);
    // The power went between the save and its .info: that one is the last, also after the next look.
    group[0x7000] ^= 1;
    CHECK(file_save(pg, group, sizeof group));
    savegames_look(&at, &s);
    CHECK(s.last == GAME_GROUP && s.group.info.ok && s.group.info.played == 4 && !s.refused);
    savegames_look(&at, &s);
    CHECK(s.last == GAME_GROUP && s.group.info.played == 4);

    // An own save from before that, and the group's game that began with it: it still counts as the one that goes on.
    make_save(old, 100, 0, 0);
    CHECK(file_save(po, old, sizeof old) && !savegames_host(&at, GAME_OWN, 0, out, &refused) && memcmp(out, old, sizeof out) != 0);
    SaveSession on = {.base = saveinfo_crc(out, sizeof out), .game = 11, .names = "Ben and Ann", .other = po};
    out[0x7000] ^= 1;
    CHECK(saveinfo_write(&on, pg, out, sizeof out, 100));
    savegames_look(&at, &s);
    CHECK(s.order == SAVE_SHARED_NEWER && s.last == GAME_GROUP);
    wipe_saves();
    CHECK(file_save(ps, single, sizeof single) && file_save(po, own, sizeof own) && file_save(pg, group, sizeof group));
    savegames_look(&at, &s);

    // Going on with the group's game keeps the own one. Choosing the own one is remembered.
    CHECK(!savegames_host(&at, GAME_OWN, 0, out, &refused) && refused == s.group.crc && !memcmp(out, own, sizeof own));
    savegames_look(&at, &s);
    CHECK(s.refused && count_saves("kept") == 0);
    CHECK(!savegames_host(&at, GAME_GROUP, 0, out, &refused) && !refused && !memcmp(out, group, sizeof group) && same_file(po, group));
    snprintf(path, sizeof path, "%s/online-kept-1.sav", save_dir);
    CHECK(same_file(path, own));
    CHECK(!savegames_host(&at, GAME_GROUP, 0, out, &refused) && count_saves("kept-2") == 0); // the same again keeps nothing new

    // A damaged file in single play: kept first, then emptied, and the player is told which.
    memcpy(old, single, sizeof old);
    CHECK(savegames_repair(ps, old, news, sizeof news) && !memcmp(old, single, sizeof old) && count_saves("single-kept") == 0);
    spoil_file(old, 1);
    memcpy(out, old, sizeof out);
    CHECK(savegames_repair(ps, old, news, sizeof news) && strstr(news, "File 2 of") && katam_save_files(old, f, &last) == KATAM_SAVE_OK && f[0].used && !f[1].used);
    snprintf(path, sizeof path, "%s/single-kept-1.sav", save_dir);
    CHECK(same_file(path, out));
    CHECK(!savegames_repair("/nonexistent-dir/single.sav", out, news, sizeof news));

    // The copy: into each file, with the power cut at every step. single.sav is always whole, the old one or the new
    // one, and once it is the new one the old one is under its other name.
    int done = 0;
    for (int from = 0; from < 2; from++)
        for (int file = 0; file < 3; file++)
            for (int cut = 0; cut < 16; cut++) {
                wipe_saves();
                CHECK(file_save(po, own, sizeof own) && file_save(pg, group, sizeof group) && file_save(ps, single, sizeof single));
                uint32_t crc = saveinfo_crc(from ? group : own, sizeof own);
                files_fault_after = cut;
                CopyResult res = savegames_copy(&at, from ? GAME_GROUP : GAME_OWN, crc, file, kept);
                bool finished = cut == 0 || files_fault_after > 0;
                files_fault_after = 0;
                CHECK(finished == (res == COPY_DONE) || (res == COPY_DONE && !finished));
                CHECK(file_load_exact(ps, out, sizeof out, NULL) == FILE_OK);
                bool changed = memcmp(out, single, sizeof out) != 0;
                CHECK(changed || res != COPY_DONE);
                if (changed) {
                    KatamSaveFile now[3], was[3];
                    CHECK(katam_save_files(out, now, &last) == KATAM_SAVE_OK && last == file && now[file].percent == (from ? 20 : 13));
                    katam_save_files(single, was, &last);
                    for (int i = 0; i < 3; i++)
                        if (i != file) CHECK(!memcmp(&now[i], &was[i], sizeof was[i]) && !memcmp(out + 24 + i * 1576, single + 24 + i * 1576, 1576));
                    CHECK(!memcmp(out + 4752, single + 4752, sizeof out - 4752));
                    snprintf(path, sizeof path, "%s/single-kept-1.sav", save_dir);
                    CHECK(same_file(path, single));
                }
                if (res == COPY_DONE) CHECK(strstr(kept, "single-kept-1.sav") && count_saves("single-kept") == 1);
                CHECK(same_file(po, own) && same_file(pg, group));
                done += finished;
            }
    CHECK(done >= 12);

    // What must change nothing: a damaged or replaced source, a damaged target, a card that is full at either step.
    wipe_saves();
    uint32_t crc = saveinfo_crc(own, sizeof own);
    CHECK(file_save(po, own, sizeof own) && savegames_copy(&at, GAME_OWN, crc, 1, kept) == COPY_DONE && !kept[0]); // there was no save of single play
    CHECK(file_load_exact(ps, out, sizeof out, NULL) == FILE_OK && katam_save_files(out, f, &last) == KATAM_SAVE_OK && !f[0].used && f[1].percent == 13 && !f[2].used);
    CHECK(file_save(ps, single, sizeof single) && savegames_copy(&at, GAME_OWN, crc + 1, 1, kept) == COPY_NO_SOURCE);
    memcpy(old, own, sizeof old), spoil_file(old, 0);
    CHECK(file_save(po, old, sizeof old) && savegames_copy(&at, GAME_OWN, saveinfo_crc(old, sizeof old), 1, kept) == COPY_NO_SOURCE);
    savegames_look(&at, &s);
    CHECK(!s.own.there && s.own.damaged && s.last == -1 && same_file(ps, single) && count_saves("kept") == 0);
    CHECK(file_save(po, own, sizeof own));
    memset(old, 0x5A, sizeof old);
    CHECK(file_save(ps, old, sizeof old) && savegames_copy(&at, GAME_OWN, crc, 1, kept) == COPY_DAMAGED && same_file(ps, old));
    CHECK(file_save(ps, old, 100) && savegames_copy(&at, GAME_OWN, crc, 1, kept) == COPY_DAMAGED && count_saves("kept") == 0);
    CHECK(file_save(ps, single, sizeof single));
    struct rlimit before, full;
    getrlimit(RLIMIT_FSIZE, &before);
    full = before, full.rlim_cur = 1000;
    setrlimit(RLIMIT_FSIZE, &full);
    CopyResult r1 = savegames_copy(&at, GAME_OWN, crc, 1, kept);
    setrlimit(RLIMIT_FSIZE, &before);
    CHECK(r1 == COPY_NOT_KEPT && same_file(ps, single) && count_saves("kept") == 0);
    // Only the second step fails, because single.sav.new cannot be made. An older kept save stays, this one goes.
    CHECK(saveinfo_keep(ps, old, sizeof old, NULL, kept));
    snprintf(path, sizeof path, "%s.new", ps);
    CHECK(mkdir(path, 0777) == 0);
    CHECK(savegames_copy(&at, GAME_OWN, crc, 1, kept) == COPY_NOT_WRITTEN && !kept[0] && same_file(ps, single) && count_saves("kept") == 1);
    rmdir(path);
    wipe_saves();

    // A save from the network: what a console sends is taken as it is, whatever it was made from. If the game would have
    // to repair it, or the tutorial is open, it is refused, and nothing on the card changes.
    static uint8_t room[KATAM_SAVE_SIZE], sent[KATAM_SAVE_SIZE];
    CHECK(file_save(po, own, sizeof own) && file_save(pg, group, sizeof group) && file_save(ps, single, sizeof single));
    for (int from = 0; from < 4; from++) CHECK(!savegames_host(&at, (GameSource)from, from == GAME_SINGLE, sent, &refused) && savegames_ready(sent, sizeof sent, room));
    CHECK(!savegames_ready(sent, sizeof sent - 1, room) && !savegames_ready(sent, 0, room));
    CHECK(!savegames_ready(single, sizeof single, room)); // the tutorial
    memset(old, 0xFF, sizeof old);
    CHECK(!savegames_ready(old, sizeof old, room));
    CHECK(!savegames_host(&at, GAME_OWN, 0, sent, &refused));
    int no = 0;
    for (int i = 0; i < 4752; i++) { // every byte the game uses
        bool second = i < 24 ? i >= 12 : (i - 24) / 788 % 2;
        memcpy(old, sent, sizeof old);
        old[i] ^= (uint8_t)(1 + rnd(255));
        memcpy(out, old, sizeof out);
        bool ready = savegames_ready(old, sizeof old, room);
        CHECK(ready == second && !memcmp(old, out, sizeof old)); // the game reads a second copy only if the first is bad
        no += !ready;
        spoil_file(old, i % 3);
        CHECK(!savegames_ready(old, sizeof old, room));
    }
    CHECK(no == 4752 / 2 && same_file(ps, single) && same_file(pg, group));
    wipe_saves();

    // An online save of the wrong size is not overwritten, but set aside.
    SaveSession four = {.base = 5, .game = 10, .names = "Ann"};
    CHECK(file_save(pg, "short", 5) && saveinfo_write(&four, pg, group, sizeof group, 1) && same_file(pg, group) && count_saves("guest.sav.bad") == 1);
    wipe_saves();
    rmdir(save_dir);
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

// Screen and row, then the keys, and what is heard.
static void test_menu_sound(void) {
    static const struct { Screen on; int row; unsigned keys; NifState net; bool can; int heard; } t[] = {
        {SCR_MAIN, 0, MK_DOWN, NIF_OFF, false, MENU_CURSOR}, {SCR_MAIN, 0, 0, NIF_OFF, false, -1},
        {SCR_MAIN, 0, MK_A, NIF_OFF, false, MENU_START},     {SCR_MAIN, 1, MK_A, NIF_OFF, false, MENU_OK},
        {SCR_MAIN, 2, MK_A, NIF_OFF, false, MENU_OK},        {SCR_MAIN, 0, MK_START, NIF_OFF, false, MENU_BACK},
        {SCR_MAIN, 0, MK_B, NIF_OFF, false, -1},             {SCR_SETTINGS, 1, MK_A, NIF_OFF, false, MENU_OK},
        {SCR_SETTINGS, 5, MK_A, NIF_OFF, false, MENU_BACK},  {SCR_SETTINGS, 2, MK_B, NIF_OFF, false, MENU_BACK},
        {SCR_SETTINGS, 4, MK_UP, NIF_OFF, false, MENU_CURSOR}, {SCR_LINK, 0, MK_A, NIF_OFF, false, MENU_OK},
        {SCR_LINK, 1, MK_A, NIF_OFF, false, MENU_BACK},      {SCR_FORGET, 0, MK_A, NIF_OFF, false, MENU_OK},
        {SCR_FORGET, 0, MK_B, NIF_OFF, false, MENU_BACK},    {SCR_ONLINE, 0, MK_A, NIF_OFF, false, MENU_OK},
        {SCR_ONLINE, 1, MK_A, NIF_OFF, false, MENU_BACK},    {SCR_CONNECTING, 0, MK_B, NIF_CONNECTING, false, MENU_BACK},
        {SCR_CONNECTING, 0, 0, NIF_LOBBY, false, -1},        {SCR_CONNECTING, 0, 0, NIF_ERROR, false, -1}, // the message has its own
        {SCR_LOBBY, 0, MK_START, NIF_LOBBY, true, MENU_OK},  {SCR_LOBBY, 0, MK_START, NIF_LOBBY, false, MENU_ERROR},
        {SCR_LOBBY, 0, 0, NIF_PLAYING, false, MENU_START},   {SCR_LOBBY, 0, MK_A, NIF_LOBBY, true, -1},
        {SCR_LOBBY, 0, MK_DOWN, NIF_LOBBY, true, MENU_CURSOR}, {SCR_LOBBY, 0, MK_TAP, NIF_LOBBY, true, MENU_CURSOR},
        {SCR_COPY, 2, MK_A, NIF_OFF, false, MENU_OK},        {SCR_COPY, 3, MK_A, NIF_OFF, false, MENU_BACK},
        {SCR_COPY, 0, MK_B, NIF_OFF, false, MENU_BACK},
        {SCR_COPY_SURE, 0, MK_A, NIF_OFF, false, MENU_BACK}, {SCR_COPY_SURE, 1, MK_A, NIF_OFF, false, MENU_OK},
        {SCR_COPY_SURE, 1, MK_B, NIF_OFF, false, MENU_BACK}, {SCR_COPYING, 0, MK_A | MK_B, NIF_OFF, false, -1},
        {SCR_MESSAGE, 0, MK_A, NIF_OFF, false, MENU_OK},     {SCR_MESSAGE, 0, MK_B, NIF_OFF, false, MENU_BACK}};
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        Menu m;
        Config c;
        config_defaults(&c);
        menu_init(&m);
        m.screen = t[i].on, m.cursor = t[i].row;
        m.host = true, m.games = 2;
        const Menu was = m;
        unsigned a = menu_update(&m, &c, t[i].keys, t[i].net, t[i].can, "Bad news.");
        int heard = menu_sound(&was, &m, &c, t[i].keys, a);
        if (heard != t[i].heard) printf("menu sound, line %zu: %d instead of %d\n", i, heard, t[i].heard);
        CHECK(heard == t[i].heard);
    }
}

static void test_menu(void) {
    Menu m;
    Config c;
    char row[80];
    config_defaults(&c);
    menu_init(&m);
#define UP(k, net) menu_update(&m, &c, k, net, true, "Bad news.")
    CHECK(UP(MK_START, NIF_OFF) == ACT_EXIT);
    CHECK(UP(MK_A, NIF_OFF) == ACT_PLAY_SINGLE && m.screen == SCR_GAME && UP(MK_A, NIF_OFF) == 0);
    menu_game_over(&m, false, NULL);
    CHECK(m.screen == SCR_MAIN);
    CHECK(UP(MK_DOWN, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_ONLINE);
    menu_row_text(&m, &c, 0, row, sizeof row);
    CHECK(!strcmp(row, "Enter address") && menu_rows(&m, &c) == 2); // no address to edit yet
    menu_row_text(&m, &c, 1, row, sizeof row);
    CHECK(!strcmp(row, "Back") && UP(MK_DOWN, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_MAIN && m.cursor == 1);
    CHECK(UP(MK_A, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == ACT_ASK_SERVER);
    CHECK(menu_text(&m, &c, TEXT_SERVER, "nope") == 0 && m.screen == SCR_MESSAGE);
    CHECK(UP(MK_B, NIF_OFF) == 0 && m.screen == SCR_ONLINE && m.cursor == 0);
    CHECK(menu_text(&m, &c, TEXT_SERVER, NULL) == 0 && m.screen == SCR_ONLINE && m.cursor == 0 && menu_rows(&m, &c) == 2);
    CHECK(menu_text(&m, &c, TEXT_SERVER, "9.8.7.6:27885") == ACT_SAVE_CONFIG && !strcmp(c.server, "9.8.7.6"));
    menu_row_text(&m, &c, 0, row, sizeof row);
    CHECK(!strcmp(row, "Connect to 9.8.7.6") && m.cursor == 0 && menu_rows(&m, &c) == 3);
    CHECK(UP(MK_DOWN, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == ACT_ASK_SERVER); // "Edit address"
    CHECK(menu_text(&m, &c, TEXT_SERVER, NULL) == 0 && m.cursor == 1 && UP(MK_A, NIF_OFF) == ACT_ASK_SERVER);
    CHECK(menu_text(&m, &c, TEXT_SERVER, "nope") == 0 && UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_ONLINE && m.cursor == 1);
    CHECK(UP(MK_A, NIF_OFF) == ACT_ASK_SERVER && menu_text(&m, &c, TEXT_SERVER, "9.8.7.6") == ACT_SAVE_CONFIG && m.cursor == 0);
    CHECK(UP(MK_A, NIF_OFF) == ACT_ASK_TAG); // first time: a tag is needed
    CHECK(menu_text(&m, &c, TEXT_TAG, "Me") == (ACT_SAVE_CONFIG | ACT_CONNECT | ACT_LOOK) && m.screen == SCR_CONNECTING);
    CHECK(UP(0, NIF_CONNECTING) == 0 && UP(MK_START, NIF_CONNECTING) == 0);
    CHECK(UP(0, NIF_LOBBY) == 0 && m.screen == SCR_LOBBY);
    CHECK(menu_update(&m, &c, MK_START, NIF_LOBBY, false, "") == 0);
    CHECK(UP(MK_START, NIF_LOBBY) == 0); // the saves are not known yet
    Saves none = {.last = -1};
    m.host = true;
    menu_saves(&m, &none);
    CHECK(m.games == 1 && m.game[0].from == GAME_NEW && UP(MK_START, NIF_LOBBY) == ACT_REQUEST_START && UP(MK_START, NIF_STARTING) == 0);
    CHECK(UP(0, NIF_PLAYING) == ACT_PLAY_ONLINE && m.screen == SCR_GAME);
    menu_game_over(&m, true, "Lost.");
    CHECK(m.screen == SCR_MESSAGE && !strcmp(m.message, "Lost.") && UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_ONLINE);
    CHECK(UP(MK_A, NIF_OFF) == (ACT_CONNECT | ACT_LOOK) && UP(0, NIF_ERROR) == ACT_LEAVE && !strcmp(m.message, "Bad news."));
    CHECK(UP(MK_A, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == (ACT_CONNECT | ACT_LOOK) && UP(MK_B, NIF_LOBBY) == ACT_LEAVE);
    CHECK(m.screen == SCR_ONLINE);

    CHECK(UP(MK_B, NIF_OFF) == 0 && m.screen == SCR_MAIN && m.cursor == 1); // on the row it came from

    menu_init(&m);
    m.screen = SCR_SETTINGS, m.cursor = 4;
    menu_row_text(&m, &c, 4, row, sizeof row);
    CHECK(!strcmp(row, "Speed test") && menu_rows(&m, &c) == 6);
    CHECK(UP(MK_A, NIF_OFF) == ACT_SPEED_TEST && m.screen == SCR_SETTINGS && m.cursor == 4);
    CHECK(UP(MK_DOWN, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_MAIN); // "Back" is still the last
    m.screen = SCR_SETTINGS, m.cursor = 3;
    CHECK(UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_LINK && !c.mac_link && menu_rows(&m, &c) == 2);
    menu_row_text(&m, &c, 1, row, sizeof row);
    CHECK(!strcmp(row, "Back")); // nothing to forget while it is off
    CHECK(UP(MK_A, NIF_OFF) == (ACT_SAVE_CONFIG | ACT_LINK) && c.mac_link && menu_rows(&m, &c) == 3);
    CHECK(UP(MK_DOWN, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_FORGET);
    CHECK(UP(MK_START | MK_UP, NIF_OFF) == 0 && m.screen == SCR_FORGET);
    CHECK(UP(MK_B, NIF_OFF) == 0 && m.screen == SCR_LINK);
    m.cursor = 1;
    CHECK(UP(MK_A, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == ACT_FORGET && m.screen == SCR_LINK && c.mac_link);
    CHECK(UP(MK_UP, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == (ACT_SAVE_CONFIG | ACT_LINK) && !c.mac_link && m.cursor < menu_rows(&m, &c));
    CHECK(UP(MK_B, NIF_OFF) == 0 && m.screen == SCR_SETTINGS && UP(MK_B, NIF_OFF) == 0 && m.screen == SCR_MAIN);

    // Which game the lobby starts with.
    Saves have = {.last = GAME_OWN, .own = {.there = true, .file = {{true, true, 34}}}, .single = {.there = true, .file = {{true, true, 12}, {true, false, 0}, {true, true, 43}}}};
    strcpy(have.own.info.names, "Ann and Ben");
    char text[256];
    menu_init(&m);
    m.screen = SCR_LOBBY;
    CHECK(UP(MK_START | MK_DOWN, NIF_LOBBY) == 0 && menu_rows(&m, &c) == 0); // a guest
    m.host = true;
    menu_saves(&m, &have);
    CHECK(m.games == 4 && m.game_now == 0 && m.game[1].from == GAME_SINGLE && m.game[1].file == 0 && m.game[2].file == 2 && m.game[3].from == GAME_NEW); // no damaged one
    menu_row_text(&m, &c, 2, row, sizeof row);
    menu_game_text(&m, text, sizeof text);
    CHECK(!strcmp(row, "My file 3") && !strcmp(text, "Played with Ann and Ben."));
    CHECK(UP(MK_UP, NIF_LOBBY) == 0 && m.game_now == 3 && UP(MK_DOWN, NIF_LOBBY) == 0 && m.game_now == 0 && m.cursor == 0);
    have.own.there = false, have.last = -1;
    menu_saves(&m, &have);
    CHECK(m.games == 3 && m.game_now == 1 && m.game[1].file == 2); // the one that got furthest
    have.own.there = have.group.there = true, have.last = GAME_GROUP, have.order = SAVE_SHARED_NEWER;
    menu_saves(&m, &have);
    CHECK(m.games == 4 && m.game_now == 0 && m.game[0].from == GAME_GROUP);
    menu_row_text(&m, &c, 0, row, sizeof row);
    CHECK(!strcmp(row, "Multiplayer"));
    have.order = SAVE_UNKNOWN; // now the player has to say it, on the same page
    menu_saves(&m, &have);
    menu_row_text(&m, &c, 1, row, sizeof row);
    CHECK(m.games == 5 && m.game_now == -1 && !strcmp(row, "You joined") && UP(MK_START, NIF_LOBBY) == 0);
    CHECK(UP(MK_DOWN, NIF_LOBBY) == 0 && m.game_now == 0 && UP(MK_START, NIF_LOBBY) == ACT_REQUEST_START);
    have.refused = true;
    menu_saves(&m, &have);
    CHECK(m.games == 5 && m.game_now == 0 && m.game[0].from == GAME_OWN);
    m.game_failed = true; // nothing is chosen in place of a game that could not be started
    menu_saves(&m, &have);
    CHECK(m.game_now == -1 && UP(MK_START, NIF_LOBBY) == 0 && UP(MK_DOWN, NIF_LOBBY) == 0 && UP(MK_START, NIF_LOBBY) == ACT_REQUEST_START);
    m.game_failed = false;
    have.own = have.group = (SaveLook){.unreadable = true}, have.last = -1;
    menu_saves(&m, &have);
    menu_game_text(&m, text, sizeof text);
    CHECK(m.game_now == -1 && strstr(text, "could not be read"));

    // Copying to a file of the single player save: two pages, the second one starts on "Cancel".
    have = (Saves){.last = GAME_GROUP, .group = {.there = true, .file = {{true, true, 34}}}, .single = {.there = true, .file = {{true, true, 12}, {true, true, 43}, {true, false, 0}}}};
    menu_init(&m);
    m.cursor = 2;
    CHECK(UP(MK_A, NIF_OFF) == ACT_LOOK && m.screen == SCR_SETTINGS && UP(MK_DOWN, NIF_OFF) == 0 && UP(MK_DOWN, NIF_OFF) == 0 && m.cursor == 2);
    CHECK(UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_SETTINGS); // still looking
    menu_saves(&m, &have);
    CHECK(m.screen == SCR_COPY && m.cursor == 0 && menu_rows(&m, &c) == 4); // no empty one: the first
    menu_row_text(&m, &c, 2, row, sizeof row);
    CHECK(!strcmp(row, "File 3"));
    menu_row_text(&m, &c, 3, row, sizeof row);
    CHECK(!strcmp(row, "Back") && UP(MK_UP, NIF_OFF) == 0 && m.cursor == 3 && UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_SETTINGS && m.cursor == 2);
    CHECK(UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_COPY && UP(MK_B, NIF_OFF) == 0 && m.screen == SCR_SETTINGS && m.cursor == 2);
    CHECK(UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_COPY && m.cursor == 0);
    CHECK(UP(MK_DOWN, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_COPY_SURE && m.cursor == 0 && m.copy_file == 1);
    menu_copy_text(&m, text, sizeof text);
    menu_row_text(&m, &c, 1, row, sizeof row);
    CHECK(strstr(text, "file 2 (43%) will be replaced") && strstr(text, "game (34%)") && !strcmp(row, "Replace file 2"));
    CHECK(UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_COPY && m.cursor == 1); // "Cancel"
    CHECK(UP(MK_A, NIF_OFF) == 0 && UP(MK_B, NIF_OFF) == 0 && m.screen == SCR_COPY && UP(MK_A, NIF_OFF) == 0);
    CHECK(UP(MK_DOWN, NIF_OFF) == 0 && UP(MK_A, NIF_OFF) == ACT_COPY && m.screen == SCR_COPYING);
    CHECK(UP(MK_A | MK_B | MK_START | MK_UP, NIF_OFF) == 0 && m.screen == SCR_COPYING); // nothing until it is done
    menu_copied(&m, COPY_DONE, "sdmc:/3ds/katam/single-kept-1.sav");
    CHECK(m.screen == SCR_MESSAGE && m.done && strstr(m.message, "\nsingle-kept-1.sav"));
    CHECK(UP(MK_A, NIF_OFF) == ACT_LOOK && m.screen == SCR_SETTINGS && m.cursor == 2 && !m.saves_known);
    have.single.file[1] = (KatamSaveFile){0};
    menu_saves(&m, &have);
    CHECK(m.screen == SCR_SETTINGS && UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_COPY && m.cursor == 1); // the empty one
    CHECK(UP(MK_A, NIF_OFF) == 0);
    menu_copy_text(&m, text, sizeof text);
    menu_row_text(&m, &c, 1, row, sizeof row);
    CHECK(strstr(text, "nothing will be overwritten") && !strcmp(row, "Copy to file 2"));
    have.single.file[2] = (KatamSaveFile){.used = true}; // damaged
    for (int k = 0; k < 6; k++) { // "Cancel" is chosen for used, empty and damaged files, also if it was the other one the last time
        menu_saves(&m, &have);
        m.screen = SCR_COPY, m.cursor = k % 3;
        CHECK(UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_COPY_SURE && m.copy_file == k % 3 && m.cursor == 0);
        CHECK(UP(MK_DOWN, NIF_OFF) == 0 && m.cursor == 1 && UP(MK_B, NIF_OFF) == 0 && m.screen == SCR_COPY);
    }
    for (int k = 0; k <= COPY_NOT_WRITTEN; k++) {
        menu_copied(&m, (CopyResult)k, "");
        CHECK(m.message[0] && m.done == (k == COPY_DONE));
    }
    for (int k = 0; k < 5; k++) { // nothing to copy, or nowhere to put it
        Saves bad = have;
        if (k < 3) bad.last = -1, bad.group = (SaveLook){.unreadable = k == 1, .damaged = k == 2};
        else bad.single = (SaveLook){.unreadable = k == 3, .damaged = k == 4};
        menu_init(&m);
        m.screen = SCR_SETTINGS, m.cursor = 2;
        menu_saves(&m, &bad);
        CHECK(UP(MK_A, NIF_OFF) == 0 && m.screen == SCR_MESSAGE && !m.done && UP(MK_B, NIF_OFF) == ACT_LOOK && m.cursor == 2);
    }

    bool session = false; // random use: the session never outlives its screens
    for (int i = 0; i < 1000000; i++) {
        unsigned act = menu_update(&m, &c, rnd(3) ? 1u << rnd(5) : rnd(32),
                                   session ? (NifState)rnd(NIF_ERROR + 1) : NIF_OFF, rnd(2), "Oh no.");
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
            menu_game_over(&m, session, rnd(2) ? "Over." : NULL);
            session = false;
        }
        CHECK(!(act & ACT_REQUEST_START) || (session && m.host && m.game_now >= 0 && m.game_now < m.games));
        CHECK(!(act & ACT_COPY) || (m.saves.last >= 0 && m.copy_file >= 0 && m.copy_file < 3 && m.screen == SCR_COPYING));
        if (m.screen == SCR_COPYING && rnd(4) == 0) menu_copied(&m, (CopyResult)rnd(COPY_NOT_WRITTEN + 1), "a/b.sav");
        CHECK(session == (m.screen == SCR_CONNECTING || m.screen == SCR_LOBBY));
        if (!m.saves_known && rnd(4) == 0) { // the answer to ACT_LOOK
            Saves any = {.order = (SaveOrder)rnd(4), .refused = rnd(2)};
            SaveLook *const looks[3] = {&any.own, &any.group, &any.single};
            for (int l = 0; l < 3; l++) {
                looks[l]->there = rnd(2), looks[l]->unreadable = !looks[l]->there && rnd(2), looks[l]->damaged = !looks[l]->there && rnd(2);
                for (int f = 0; f < 3; f++) looks[l]->file[f] = (KatamSaveFile){rnd(2), rnd(2), (uint8_t)rnd(101)};
            }
            any.last = any.own.there ? GAME_OWN : any.group.there ? GAME_GROUP : -1;
            menu_saves(&m, &any);
        }
        m.host = rnd(3) != 0;
        CHECK(m.game_now >= -1 && (m.game_now <= 0 || m.game_now < MENU_GAMES));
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
    RUN(test_saveinfo)(argv[1]);
    RUN(test_savegames)(argv[1]);
    RUN(test_stub_and_net)();
    RUN(test_menu)();
    RUN(test_menu_sound)();
    test_link_question();
    printf("all passed, %lu checks\n", checks);
    return 0;
}
