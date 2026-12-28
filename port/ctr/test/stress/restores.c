// restores.c: all memory after rollbacks, byte for byte. The console's own build of the game (ARM instructions, model.c without its
// caches) runs twice in this program:
//   straight    one frame after the other, each with its picture, as in the original
//   rollback    goes back 1 to 12 frames in every frame and plays them again without pictures; in every 5th it first plays the whole
//               way with wrong buttons, saving over the snapshots as net/rollback.c does. Every 8th new frame has a picture
// Compared: after every restore, the memory with the one that was saved (all of it) and with the straight run; after every replayed
// frame and every new one, the memory with the straight run. That is all of the GBA's memory and the port's part of a snapshot.
//
//   restores ELF RECORDING.rec:SLOT[:LEAVES][/c]...     one game after the other in the same program and the same ring
//     SLOT: whose console. LEAVES: this player goes after a third of the game, which is noticed 11 frames late. /c: classic view
//     Every other game keeps a snapshot of every third frame only, as the console does; the rest one of every frame
//     FRAMES=n       only the first n frames of each
//     SPOIL=address  control: every restore gets this byte wrong. Must fail, also next to the bytes that are left out
//     NOTURN=1       control: ListTurn() does nothing. Must fail in the recordings turn1 to turn3
//     TURNS=n        fails if Dark Mind turned the list of sprites while it was only counted (ListTurn()) less than n times
//
// Left out are exactly the bytes that port/ppu/test/wide_unread.js proves unread (LEFT_OUT and OAM in wide.js): the list of sprites and
// the places in it, and OAM after a frame without a picture. While Dark Mind has turned the picture over, the list is made in every
// frame, so OAM counts then. After every restore these bytes get random values: who reads them shows here, too.
#define main model_main
#include "model.c"
#undef main

static const struct { uint32_t at, size; } kAll[] = {{0x02000000, 0x40000}, {0x03000000, 0x8000}, {0x04000000, 0x400}, {0x05000000, 0x400}, {0x06000000, 0x18000}, {0x07000000, 0x400}, {0x09000000, 0x8000}};
static const struct { uint32_t at, size; } kUnread[] = {{0x030031C0, 0x400}, {0x030035F0, 0x80}};
#define PARTS 7
#define OAM_PART 5
#define TURNED 0x0203AD20u // gUnk_0203AD20, 8: the picture is upside down
typedef struct { uint8_t m[PARTS][0x40000], affine[16]; } Copy;
static uint8_t *side[2]; static uint32_t affine_at;
static void turn_to(int s) { mem = side[s]; code = (uint32_t *)(void *)(mem + CODE); }
static uint32_t rnd = 77;
static uint32_t chance(uint32_t n) { rnd ^= rnd << 13; rnd ^= rnd >> 17; rnd ^= rnd << 5; return rnd % n; }
static void copy(Copy *c) { for (int i = 0; i < PARTS; i++) memcpy(c->m[i], mem + kAll[i].at, kAll[i].size); memcpy(c->affine, mem + affine_at, 16); }

// The address of the first difference, 0: none. all: also what nobody reads.
static uint32_t differs(const Copy *c, int all, int oam) {
    for (int i = 0; i < PARTS; i++) {
        if (i == OAM_PART && !oam && !all) continue;
        if (!memcmp(c->m[i], mem + kAll[i].at, kAll[i].size)) continue;
        for (uint32_t j = 0; j < kAll[i].size; j++) if (c->m[i][j] != mem[kAll[i].at + j]) {
            uint32_t a = kAll[i].at + j, unread = 0;
            for (int k = 0; k < 2 && !all; k++) unread |= a - kUnread[k].at < kUnread[k].size;
            if (!unread) return a;
        }
    }
    return memcmp(c->affine, mem + affine_at, 16) ? affine_at : 0;
}
static const char *game; static uint32_t now_;
static int fail(const char *what, uint32_t f, uint32_t a, const Copy *c) {
    uint32_t want = 0; for (int i = 0; i < PARTS; i++) if (a - kAll[i].at < kAll[i].size) want = c->m[i][a - kAll[i].at];
    printf("FAIL %s, tick %u: %s frame %u differs at %08x: %02x, not %02x\n", game, now_, what, f, a, mem[a], want);
    return 1;
}

static uint32_t F_whole;
static struct { uint64_t frames, restores, replays, wrong, wholes, drawn, turned, menus, unread; uint32_t turns; } sum;
static uint32_t gone_from; static uint8_t gone;
// The frame with the recording's steps. wrong: other buttons for the others. late: the one who left is still taken for a person
// The recording writes to a boss where he is in the recorded game. In another game than that one (wrong, or somebody left) there may be
// no object, but heap that the game never had, and no snapshot looks there (heap_top in katam_lean.h). So there it does not write.
static void play(uint32_t f, uint32_t flags, int wrong, uint32_t slot, int late) {
    static uint8_t row[10 + 255 * 9]; uint8_t *was = at[f], *p = was + 10, *to = row + 10;
    const int other = wrong || (gone && f >= gone_from);
    memcpy(row, was, 10); row[9] = 0;
    for (int n = was[9]; n--; ) {
        uint32_t size = *p == 0 ? 6 : *p == 8 ? 9 : 5u + *p;
        if (!(other && (*p == 8 || ((*p == 1 || *p == 2 || *p == 4) && u32(p + 1) < 0x02020000)))) memcpy(to, p, size), to += size, row[9]++;
        p += size;
    }
    if (gone && f >= gone_from && !late) row[8] |= gone;
    guess_on = wrong;
    if (wrong) for (uint32_t k = 0; k < 4; k++) guessed[k] = k == slot ? u16(was + k * 2) : (uint16_t)(chance(3) ? 1u << chance(10) : chance(1024) & 0x3F3);
    at[f] = row; frame(f, flags); at[f] = was; guess_on = 0;
}
static int turned(void) { return (word(TURNED) & 8) != 0; }

static int run(const char *what) {
    static char path[400]; static Copy straight[32], own[SLOTS]; static int ran; // straight[f % 32]: after frame f - 1
    uint32_t slot = 0, leaves = 9; int classic;
    snprintf(path, sizeof path, "%s", what); game = what;
    char *c = strstr(path, "/c"); if ((classic = c && !c[2])) *c = 0;
    if ((c = strrchr(path, '.')) && (c = strchr(c, ':'))) { *c++ = 0; sscanf(c, "%u:%u", &slot, &leaves); }
    for (const char *s = what; *s; s++) if (*s == '/' && strcmp(s, "/c")) game = s + 1;
    free(rec); free(at);
    const uint8_t *save = load_recording(path); uint32_t size = u32(rec + 16), step = ran++ % 2 ? 3 : 1, limit = option("FRAMES", frames);
    if (limit < frames) frames = limit;
    for (int s = 0; s < 2; s++) {
        turn_to(s);
        if (size) memcpy(mem + SAVE, save, size);
        mem[KEYS + 64] = 0; memcpy(mem + KEYS + 32, &(uint32_t[]){size ? SAVE : 0, size}, 8);
        if (!call(sym("guest_init"), slot, u32(rec + 8), u32(rec + 12), KEYS + 32)) { printf("FAIL %s: no start\n", game); return 1; }
        call(sym("guest_wide"), !classic, 0, 0, 0);
    }
    gone = leaves < 4 ? (uint8_t)(1 << leaves) : 0; gone_from = frames / 36 * 12; // so that the tick that notices goes back 12
    const uint32_t state = call(sym("guest_size"), 0, 0, 0, 0), spoil = option("SPOIL", 0);
    uint8_t valid[SLOTS] = {0}, oam[SLOTS] = {0}; int had_oam = 1; uint32_t a;
    turn_to(0); copy(&straight[0]);
#define KEEP(q, good) do { uint32_t k_ = (q) / step % SLOTS; call(F_save, SLOT(k_), 0, 0, 0); copy(&own[k_]); valid[k_] = (good); oam[k_] = (uint8_t)had_oam; } while (0)
#define BACK_TO(q) do { \
        uint32_t k_ = (q) / step % SLOTS; call(F_load, SLOT(k_), 0, 0, 0); sum.restores++; \
        if ((a = differs(&own[k_], 1, 1))) return fail("the restored snapshot before", q, a, &own[k_]); \
        if (valid[k_] && (a = differs(&straight[(q) % 32], 0, oam[k_]))) return fail("restored, the memory before", q, a, &straight[(q) % 32]); \
        had_oam = oam[k_]; \
        for (int u_ = 0; u_ < 2; u_++) for (uint32_t j_ = 0; j_ < kUnread[u_].size; j_ += 4) { uint32_t v_ = chance(~0u); memcpy(mem + kUnread[u_].at + j_, &v_, 4); } \
        if (!had_oam) for (uint32_t j_ = 0; j_ < 0x400; j_ += 4) { uint32_t v_ = chance(~0u); memcpy(mem + 0x07000000 + j_, &v_, 4); } \
        if (spoil) mem[spoil] ^= 1; \
    } while (0)
    for (uint32_t i = 0; i < frames; i++) {
        now_ = i;
        turn_to(0); play(i, 0, 0, slot, 0); copy(&straight[(i + 1) % 32]); // the hashes in the recording are compared here
        sum.turned += (uint64_t)turned(); sum.menus += (word(0x03002440) & 0x4C00) != 0;
        turn_to(1);
        const int looked = look; look = 0;
        const int unnoticed = gone && i >= gone_from && i < gone_from + 11;
        uint32_t back = 1 + i % 12, first = (i < back ? 0 : i - back) / step * step;
        if (i % step == 0) KEEP(i, !unnoticed || i <= gone_from);
        play(i, 3, 1, slot, unnoticed); had_oam = turned(); sum.wrong++;
        BACK_TO(first);
        if (i % 25 == 24) { // a whole snapshot, into a place full of something else
            uint32_t to = SLOT(SLOTS); for (uint32_t j = 0; j < state; j += 4) { uint32_t v = chance(~0u); memcpy(mem + to + j, &v, 4); }
            static Copy here; copy(&here); call(F_whole, to, 0, 0, 0);
            play(first, 3, 1, slot, unnoticed); call(F_load, to, 0, 0, 0); sum.wholes++;
            if ((a = differs(&here, 1, 1))) return fail("the whole snapshot before", first, a, &here);
        }
        if (i % 5 == 0) {
            for (uint32_t q = first; q < i; q++) { if (q > first && q % step == 0) KEEP(q, 0); play(q, 3, 1, slot, unnoticed); had_oam = turned(); sum.wrong++; }
            BACK_TO(first);
        }
        for (uint32_t q = first; q <= i; q++) {
            const int right = !unnoticed || q < gone_from, draw = q == i && i % 8 == 0;
            if (q > first && q % step == 0) KEEP(q, !unnoticed || q <= gone_from);
            play(q, draw ? 0 : 3, 0, slot, unnoticed); sum.replays++; sum.drawn += (uint64_t)draw;
            had_oam = draw || turned();
            if (right && (a = differs(&straight[(q + 1) % 32], 0, had_oam))) return fail(draw ? "with a picture, the memory after" : "played again, the memory after", q, a, &straight[(q + 1) % 32]);
        }
        look = looked;
    }
    sum.frames += frames;
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "restores ELF RECORDING:SLOT[:LEAVES][/c]...\n"); return 2; }
    for (int c = 0; c < 16; c++) for (int x = 0; x < 16; x++) { // as in model.c
        int n = x >> 3 & 1, z = x >> 2 & 1, cc = x >> 1 & 1, v = x & 1, t;
        switch (c >> 1) { case 0: t = z; break; case 1: t = cc; break; case 2: t = n; break; case 3: t = v; break; case 4: t = cc && !z; break; case 5: t = n == v; break; case 6: t = !z && n == v; break; default: t = 1; }
        if (c < 14 && c & 1) t = !t;
        if (t) passes[c] |= (uint16_t)(1 << x);
    }
    for (int s = 0; s < 2; s++) side[s] = mmap(NULL, 0x10000000, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    turn_to(0); load_elf(argv[1]);
    const char *rom = getenv("KATAM_ROM");
    FILE *f = fopen(rom ? rom : "rom/katam.gba", "rb"); if (!f || fread(mem + 0x08000000, 1, 0x1000000, f) != 0x1000000) { fprintf(stderr, "no ROM\n"); return 2; } fclose(f);
    memcpy(side[1] + CODE, side[0] + CODE, CODE_WORDS * 4); memcpy(side[1] + 0x08000000, side[0] + 0x08000000, 0x1000000);
    M = kNew; look = (int)option("CHECK", 1);
    F_frame = sym("guest_frame"), F_save = sym("guest_save"), F_load = sym("guest_load"), F_hash = sym("guest_hash"), F_warp = sym("guest_warp"), F_whole = sym("guest_whole");
    for (int i = 0; i < vars; i++) if (!strcmp(var[i].name, "sAffine")) affine_at = var[i].at;
    if (!affine_at) { fprintf(stderr, "no sAffine\n"); return 2; }
    watch_pc = sym("ListTurn"); kind[(watch_pc - CODE) >> 2] = K_WATCH;
    if (option("NOTURN", 0)) for (int s = 0; s < 2; s++) memcpy(side[s] + watch_pc, &(uint32_t){0xE12FFF1E}, 4); // bx lr
    for (int i = 2; i < argc; i++) if (run(argv[i])) return 1;
    printf("ok %d games, %llu frames, %d states as recorded: %llu restores (%llu whole), %llu frames played again, %llu with wrong buttons, %llu drawn | %llu frames upside down, ListTurn() %u times, %llu with a menu or a kept picture\n", argc - 2, (unsigned long long)sum.frames, checked,
        (unsigned long long)(sum.restores + sum.wholes), (unsigned long long)sum.wholes, (unsigned long long)sum.replays, (unsigned long long)sum.wrong, (unsigned long long)sum.drawn, (unsigned long long)sum.turned, watch_calls, (unsigned long long)sum.menus);
    if (watch_calls < option("TURNS", 0)) { printf("FAIL: ListTurn() ran %u times, not %u\n", watch_calls, option("TURNS", 0)); return 1; }
    return 0;
}
