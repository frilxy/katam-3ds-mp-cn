// model.c: runs the console's own build of the game (ARM instructions) on this computer, with a model of the ARM11's caches and
// waits, and says what the ticks of an online game cost. The model is fitted to the speed test and to the logs of a New 2DS XL
// and an Old 3DS (README.md); only the console can measure.
//
//   model ELF RECORDING.rec                  one line of results; the state is compared with the recording's hashes
//     VIEW=wide|classic   SLOT=n             whose picture (default wide, 0)
//     CPU=new|old                            the console
//     FROM=f TO=f                            the frames that are timed (default: all). The others run without caches and are fast
//     EVERY=n                                after every n-th timed frame also a rollback of 12 (default 6, 0 = none)
//     FRAMES=file                            a line for every timed frame
//     LATE=n                                 the other players' buttons arrive n frames late: guessed (the last known ones), rolled back and
//                                            corrected as net/rollback.c does. The states of the confirmed frames are compared
//     STATES=file                            the state after every 10th frame: written, or with LATE compared, instead of the
//                                            recording's hashes. For recordings that are older than the game library
//     WATCH=function                         also the longest time that this one took in a frame, with all it calls
//     SPOIL=address                          control for LATE: every restore gets this byte wrong, which must be reported
//     COUNT=1                                no caches: instructions per drawn frame, fast. For the search
//                                            All times are in ms, corrected to what the console's logs say (kFit)
//     PROFILE=file                           time by function, in the slowest frame; with REPLAYS=1 in the slowest rollback of 12
//
// A recording is a gzip file: "KREC", frames, seed, player mask, size of the save, the save; then per frame 4 words of buttons,
// a byte for the CPU players, the number of steps, and the steps: 0 slot room x y = the game's own warp, 1/2/4 address value = a write,
// 3 slot ability and five zeros = the game hands out an ability
// before the frame, 8 hash = the state after it.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <zlib.h>

#define CODE 0x00100000u
#define CODE_WORDS (0x00D00000u / 4)
static uint8_t *mem;
static uint32_t *code;
static uint8_t kind[CODE_WORDS];
static uint32_t r[16], ge;
static int N, Z, C, V;
static uint64_t count;
static union { uint32_t u[64]; float f[64]; double d[32]; } vreg;
static uint32_t fpscr;
static uint16_t passes[16];

static struct { uint32_t start, end; char name[48]; } *fn;
static int fns;
static const char *where(uint32_t a) { for (int i = 0; i < fns; i++) if (a >= fn[i].start && a < fn[i].end) return fn[i].name; return "?"; }
static uint32_t frame_now;
static void die(const char *what, uint32_t pc, uint32_t op) {
    fprintf(stderr, "sim: %s at %08x (%s, from %s): %08x, frame %u\n", what, pc, where(pc), where(r[14]), op, frame_now);
    exit(2);
}
static inline void check(uint32_t a, uint32_t pc, uint32_t op) {
    static const uint32_t top[16] = {0, 0, 0x02040000, 0x03008000, 0x04001000, 0x05001000, 0x06018000, 0x07001000, 0x09000000, 0x09020000, 0x0B000000, 0x0B020000};
    if (a >> 24 ? a >= top[a >> 28 ? 15 : a >> 24] : a < CODE) die("bad address", pc, a);
    (void)op;
}

// ---- Caches ------------------------------------------------------------------------------------
typedef struct { uint32_t l2, memory, walk, write, has_l2, mhz, write_mem; } Model;
// Fitted to the console: 1 MB of random reads 58 ns (196 without L2, 257 at 268 MHz without), 387 KB copied within L2 in 0.90 ms,
// snapshot 1.02 ms, restore 1.44 ms. Old: fitted to a real one on 27 Dec, version 11: replay 0.86, lean snapshot 1.08, restore 1.01 (model: 0.86, 1.07, 1.07).
static const Model kNew = {28, 110, 20, 30, 1, 804, 35}, kOld = {0, 46, 30, 20, 0, 268, 16};
static Model M;
static uint64_t cyc, ready[17];
static uint64_t imiss, dmiss, l2miss, tmiss, wrong, wlines;
static uint64_t cur_ins;
typedef struct { uint32_t tag[4], stamp[4]; } Set4;
static Set4 l1i[128], l1d[128];
static uint64_t arrive[128][4];
static struct { uint32_t tag[16], stamp[16]; } l2[4096]; // 2 MB, 16 ways
static uint32_t now4;
static struct { uint32_t tag[2], last; } tlb[32];
static uint64_t bus_free;
// In a frame that starts with empty caches most lines come from the row of memory that the last one came from, which is faster than
// the random reads above. Fitted to 2926 frames of a New 2DS XL, version 0.12.0: rest 0.13 ms a frame, 0.21 without the empty caches.
static int in_game; static const uint32_t kSameRow = 35;

static uint32_t from_l2(uint32_t line) { // cycles until the line is there
    if (!M.has_l2) return M.memory;
    uint32_t s = line & 4095; int old = 0;
    for (int i = 0; i < 16; i++) {
        if (l2[s].tag[i] == line) { l2[s].stamp[i] = ++now4; return M.l2; }
        if (l2[s].stamp[i] < l2[s].stamp[old]) old = i;
    }
    l2miss++;
    l2[s].tag[old] = line; l2[s].stamp[old] = ++now4;
    static uint32_t row[8]; const uint32_t page = line >> 6; const int same = row[page & 7] == page; // 2 KB in each of 8 banks
    row[page & 7] = page;
    return in_game && same ? kSameRow : M.memory;
}
static void translate(uint32_t a) {
    static uint32_t micro; uint32_t p = a >> 12;
    if (p == micro) return;
    micro = p;
    uint32_t s = p & 31;
    if (tlb[s].tag[0] == p) { tlb[s].last = 0; return; }
    if (tlb[s].tag[1] == p) { tlb[s].last = 1; return; }
    tlb[s].last ^= 1; tlb[s].tag[tlb[s].last] = p;
    tmiss++; cyc += M.walk;
}
// After every picture C3D_FrameEnd(0) has the system write back and empty the caches, the 2 MB of L2 included: the next refresh starts cold.
static void flush_caches(void) {
    memset(l1d, 0, sizeof l1d);
    if (M.has_l2) memset(l2, 0, sizeof l2);
}
static uint64_t fn_c[60000], fn_n[60000], fn_i[60000], fn_d[60000], fn_calls[60000], fn_all[60000];
static uint16_t fn_of[CODE_WORDS];
static uint32_t cur_fn; static uint64_t cur_from, cur_i, cur_d, last_line = ~0ull;



static void settle(void) { // book what the current function has used
    fn_c[cur_fn] += cyc - cur_from; fn_n[cur_fn] += cur_ins; fn_i[cur_fn] += imiss - cur_i; fn_d[cur_fn] += dmiss - cur_d;
    cur_from = cyc; cur_ins = 0; cur_i = imiss; cur_d = dmiss;
}
static inline void fetch(uint32_t pc) {
    uint32_t f = fn_of[(pc - CODE) >> 2];
    if (f != cur_fn) { settle(); cur_fn = f; }
    uint32_t line = pc >> 5;
    if (line == last_line) return;
    last_line = line;
    Set4 *s = &l1i[line & 127]; int old = 0;
    for (int i = 0; i < 4; i++) {
        if (s->tag[i] == line) { s->stamp[i] = ++now4; return; }
        if (s->stamp[i] < s->stamp[old]) old = i;
    }
    translate(pc);
    imiss++;
    s->tag[old] = line; s->stamp[old] = ++now4;
    cyc += from_l2(line);
}
static int d_find(uint32_t line) {
    Set4 *s = &l1d[line & 127];
    for (int i = 0; i < 4; i++) if (s->tag[i] == line) { s->stamp[i] = ++now4; return i; }
    return -1;
}
static int d_fill(uint32_t line, uint64_t at) {
    Set4 *s = &l1d[line & 127]; int old = 0;
    for (int i = 1; i < 4; i++) if (s->stamp[i] < s->stamp[old]) old = i;
    s->tag[old] = line; s->stamp[old] = ++now4; arrive[line & 127][old] = at;
    return old;
}
static void data_read(uint32_t a) {
    uint32_t line = a >> 5; int w = d_find(line);
    if (w >= 0) { uint64_t t = arrive[line & 127][w]; if (t > cyc) cyc = t; return; }
    translate(a);
    dmiss++;
    uint64_t had = l2miss, t = (cyc > bus_free ? cyc : bus_free) + from_l2(line);
    bus_free = t - (l2miss != had || !M.has_l2 ? M.memory / 2 : 0);
    cyc = t;
    d_fill(line, t);
}
static void preload(uint32_t a) {
    uint32_t line = a >> 5;
    if (d_find(line) >= 0) return;
    translate(a);
    dmiss++;
    uint64_t had = l2miss, t = (cyc > bus_free ? cyc : bus_free) + from_l2(line);
    bus_free = t - (l2miss != had || !M.has_l2 ? M.memory / 2 : 0);
    d_fill(line, t);
}
static void data_write(uint32_t a) {
    static uint32_t open_line[4], n; 
    uint32_t line = a >> 5;
    if (d_find(line) >= 0) return;
    for (int i = 0; i < 4; i++) if (open_line[i] == line) return;
    translate(a);
    open_line[n++ & 3] = line; wlines++;
    uint32_t had = (uint32_t)l2miss, c = M.write;
    if (M.has_l2) { from_l2(line); if ((uint32_t)l2miss != had) c = M.write_mem; }
    // a few lines wait in the write buffer; a stream goes at the speed of the memory
    if (bus_free > cyc + 3 * c) cyc = bus_free - 3 * c;
    bus_free = (cyc > bus_free ? cyc : bus_free) + c;
}
static uint8_t guess[128]; static uint32_t guess_pc[128];
static inline void branch(uint32_t pc, int taken, int conditional) {
    if (!conditional) return;
    uint32_t i = pc >> 2 & 127; int g;
    if (guess_pc[i] != pc) { // not in the table: backwards is taken
        g = (int32_t)(code[(pc - CODE) >> 2] << 8) < 0;
        if (taken) { guess_pc[i] = pc; guess[i] = 2; }
    } else {
        g = guess[i] >= 2;
        if (taken && guess[i] < 3) guess[i]++;
        if (!taken && guess[i]) guess[i]--;
    }
    if (g != taken) { wrong++; cyc += 6; }
}
static struct { uint32_t back, fn, sp; uint64_t from; } calls[512]; static int depth;
static inline void enter(uint32_t to, uint32_t back) {
    uint32_t f = (to - CODE) >> 2 < CODE_WORDS ? fn_of[(to - CODE) >> 2] : 0;
    fn_calls[f]++;
    while (depth && calls[depth - 1].sp < r[13]) { depth--; int again = 0; for (int i = 0; i < depth; i++) again |= calls[i].fn == calls[depth].fn; if (!again) fn_all[calls[depth].fn] += cyc - calls[depth].from; }
    while (depth && calls[depth - 1].sp == r[13]) { depth--; int again = 0; for (int i = 0; i < depth; i++) again |= calls[i].fn == calls[depth].fn; if (!again) fn_all[calls[depth].fn] += cyc - calls[depth].from; }
    if (depth < 512) calls[depth].back = back, calls[depth].fn = f, calls[depth].sp = r[13], calls[depth++].from = cyc;
}

// ---- Instructions --------------------------------------------------------------------------------
enum { K_NEW, K_UNCOND, K_BX, K_B, K_MUL, K_MULL, K_SMUL, K_CLZ, K_EXCL, K_HALF, K_MEDIA, K_MEM_REG, K_MEM_IMM, K_BLOCK, K_DATA, K_VFP, K_VMEM, K_COP, K_NOP, K_BAD, K_WATCH };
static void watched(uint32_t pc);
static uint8_t classify(uint32_t op) {
    if (op >> 28 == 15) return K_UNCOND;
    if ((op & 0x0FFFFFD0) == 0x012FFF10) return K_BX;
    if ((op & 0x0E000000) == 0x0A000000) return K_B;
    if ((op & 0x0FC000F0) == 0x00000090) return K_MUL;
    if ((op & 0x0F8000F0) == 0x00800090) return K_MULL;
    if ((op & 0x0F900090) == 0x01000080) return K_SMUL;
    if ((op & 0x0FFF0FF0) == 0x016F0F10) return K_CLZ;
    if ((op & 0x0F800FF0) == 0x01800F90) return K_EXCL;
    if ((op & 0x0FFFF000) == 0x0320F000) return K_NOP;
    if ((op & 0x0E000090) == 0x00000090 && (op & 0x60)) return K_HALF;
    if ((op & 0x0E000010) == 0x06000010) return K_MEDIA;
    if ((op & 0x0E000000) == 0x06000000) return K_MEM_REG;
    if ((op & 0x0E000000) == 0x04000000) return K_MEM_IMM;
    if ((op & 0x0E000000) == 0x08000000) return K_BLOCK;
    if ((op & 0x0C000000) == 0) return (op >> 23 & 3) == 2 && !(op >> 20 & 1) ? K_BAD : K_DATA;
    if ((op & 0x0E000E00) == 0x0C000A00) return (op & 0x0FE00000) == 0x0C400000 ? K_VFP : K_VMEM;
    if ((op & 0x0F000E00) == 0x0E000A00) return K_VFP;
    if ((op & 0x0F000000) == 0x0E000000) return K_COP;
    return K_BAD;
}
static uint32_t shifted_reg(uint32_t v, uint32_t type, uint32_t n, int *c) {
    if (n == 0) return v;
    switch (type) {
    case 0: *c = n <= 32 ? n == 32 ? v & 1 : v >> (32 - n) & 1 : 0; return n < 32 ? v << n : 0;
    case 1: *c = n <= 32 ? v >> (n - 1) & 1 : 0; return n < 32 ? v >> n : 0;
    case 2: if (n > 31) { *c = v >> 31; return (uint32_t)((int32_t)v >> 31); }
            *c = v >> (n - 1) & 1; return (uint32_t)((int32_t)v >> n);
    default: n &= 31; if (n) v = v >> n | v << (32 - n); *c = v >> 31; return v;
    }
}
static inline uint32_t shifted(uint32_t v, uint32_t type, uint32_t n, int *c) { // by a constant
    if (n == 0) {
        if (type == 0) return v;
        if (type == 3) { uint32_t o = (uint32_t)*c << 31 | v >> 1; *c = v & 1; return o; }
        n = 32;
    }
    return shifted_reg(v, type, n, c);
}
static uint32_t to_int(double v, int is_signed) {
    if (v != v) return 0;
    if (is_signed) return v >= 2147483647.0 ? 0x7FFFFFFF : v <= -2147483648.0 ? 0x80000000 : (uint32_t)(int32_t)v;
    return v >= 4294967295.0 ? 0xFFFFFFFF : v <= 0 ? 0 : (uint32_t)v;
}
static uint32_t vfp(uint32_t op, uint32_t pc, uint32_t next) {
    const uint32_t rd = op >> 12 & 15, rn = op >> 16 & 15, dbl = op >> 8 & 1;
    if ((op & 0x0FE00000) == 0x0C400000) { // two core registers
        uint32_t m = dbl ? ((op & 15) | (op >> 1 & 16)) * 2 : (op & 15) << 1 | (op >> 5 & 1);
        if (op & 0x00100000) r[rd] = vreg.u[m], r[rn] = vreg.u[m + 1]; else vreg.u[m] = r[rd], vreg.u[m + 1] = r[rn];
        return next;
    }
    if (op & 0x10) {
        uint32_t q = op >> 20 & 15;
        if (q >= 14) { // fpscr
            if (q == 15) { if (rd == 15) { N = fpscr >> 31; Z = fpscr >> 30 & 1; C = fpscr >> 29 & 1; V = fpscr >> 28 & 1; } else r[rd] = fpscr; }
            else fpscr = r[rd];
            return next;
        }
        uint32_t s = dbl ? (rn | (op >> 3 & 16)) * 2 + (op >> 21 & 1) : rn << 1 | (op >> 7 & 1);
        if (op & 0x00100000) r[rd] = vreg.u[s]; else vreg.u[s] = r[rd];
        return next;
    }
    uint32_t D = dbl ? rd | (op >> 18 & 16) : rd << 1 | (op >> 22 & 1), Nn = dbl ? rn | (op >> 3 & 16) : rn << 1 | (op >> 7 & 1),
             Mm = dbl ? (op & 15) | (op >> 1 & 16) : (op & 15) << 1 | (op >> 5 & 1), q = (op >> 20 & 11), low = op >> 6 & 1;
    double a = dbl ? vreg.d[Nn] : vreg.f[Nn], b = dbl ? vreg.d[Mm] : vreg.f[Mm], d = dbl ? vreg.d[D] : vreg.f[D], v;
#define OUT(x) do { if (dbl) vreg.d[D] = (x); else vreg.f[D] = (float)(x); } while (0)
    switch (q) {
    case 0: v = low ? d - a * b : d + a * b; OUT(v); return next;
    case 1: v = low ? -d - a * b : a * b - d; OUT(v); return next;
    case 2: v = a * b; OUT(low ? -v : v); return next;
    case 3: OUT(low ? a - b : a + b); return next;
    case 8: OUT(a / b); return next;
    case 11: {
        uint32_t e = rn, hi = op >> 7 & 1;
        if (e == 0) { if (!low) die("vfp constant", pc, op); if (!hi) { if (dbl) vreg.d[D] = vreg.d[Mm]; else vreg.u[D] = vreg.u[Mm]; } else OUT(fabs(b)); return next; }
        if (e == 1) { OUT(hi ? sqrt(b) : -b); return next; }
        if (e == 4 || e == 5) {
            if (e == 5) b = 0;
            fpscr &= 0x0FFFFFFF;
            fpscr |= d != d || b != b ? 0x30000000 : d == b ? 0x60000000 : d < b ? 0x80000000 : 0x20000000;
            return next;
        }
        if (e == 7) { // between sizes
            if (dbl) { uint32_t s = rd << 1 | (op >> 22 & 1); vreg.f[s] = (float)vreg.d[Mm]; }
            else { uint32_t s = rd | (op >> 18 & 16); vreg.d[s] = vreg.f[Mm]; }
            return next;
        }
        if (e == 8) { uint32_t s = (op & 15) << 1 | (op >> 5 & 1); OUT(hi ? (double)(int32_t)vreg.u[s] : (double)vreg.u[s]); return next; }
        if (e == 12 || e == 13) { uint32_t s = rd << 1 | (op >> 22 & 1); vreg.u[s] = to_int(hi ? b : nearbyint(b), e == 13); return next; }
    }
    }
    die("unknown floating point", pc, op);
    return next;
}
#define TIMED 0
#include "thumb.h"
#include "cpu.h"
#define TIMED 1
#include "thumb.h"
#include "cpu.h"

// ---- The program ---------------------------------------------------------------------------------
static struct Var { uint32_t at, size; char name[48]; uint8_t said; } var[20000]; static int vars;
static uint32_t sym(const char *name) {
    for (int i = 0; i < fns; i++) if (!strcmp(fn[i].name, name)) return fn[i].start;
    fprintf(stderr, "no %s\n", name); exit(2);
}
static int by_start(const void *a, const void *b) { uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }
static void load_elf(const char *path) {
    FILE *f = fopen(path, "rb"); if (!f) { perror(path); exit(2); }
    static uint8_t *b; fseek(f, 0, SEEK_END); size_t size = (size_t)ftell(f); rewind(f); b = malloc(size); if (fread(b, 1, size, f) != size) exit(2); fclose(f);
    uint32_t w[13]; memcpy(w, b, 52);
    uint16_t phn, shn, shs; memcpy(&phn, b + 44, 2); memcpy(&shs, b + 46, 2); memcpy(&shn, b + 48, 2);
    for (int i = 0; i < phn; i++) { uint32_t p[8]; memcpy(p, b + w[7] + (uint32_t)i * 32, 32); if (p[0] == 1 && p[4]) memcpy(mem + p[2], b + p[1], p[4]); }
    fn = calloc(60000, sizeof *fn); fns = 1; strcpy(fn[0].name, "(other)");
    for (int i = 0; i < shn; i++) {
        uint32_t s[10], t[10]; memcpy(s, b + w[8] + (uint32_t)i * shs, 40); if (s[1] != 2) continue;
        memcpy(t, b + w[8] + s[6] * shs, 40);
        for (uint32_t o = 0; o < s[5]; o += 16) { uint32_t y[4]; memcpy(y, b + s[4] + o, 16);
            if ((y[3] & 15) == 1 && y[2] && vars < 20000) { var[vars].at = y[1]; var[vars].size = y[2]; snprintf(var[vars++].name, 48, "%s", (char *)b + t[4] + y[0]); }
            if ((y[3] & 15) != 2 || fns == 60000) continue;
            fn[fns].start = y[1] & ~1u; fn[fns].end = (y[1] & ~1u) + (y[2] ? y[2] : 4); snprintf(fn[fns++].name, 48, "%s", (char *)b + t[4] + y[0]); }
    }
    qsort(fn + 1, (size_t)fns - 1, sizeof *fn, by_start);
    for (int i = 1; i < fns; i++) for (uint32_t a = fn[i].start; a < fn[i].end && (a - CODE) / 4 < CODE_WORDS; a += 4) fn_of[(a - CODE) / 4] = (uint16_t)i;
}
#define STACK 0x00FF0000u
#define BACK 0x0FFFFFFCu
static int timed;
static uint32_t call(uint32_t to, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    r[0] = a, r[1] = b, r[2] = c, r[3] = d, r[13] = STACK, r[14] = BACK, r[15] = to;
    if (timed) { memset(ready, 0, sizeof ready); last_line = ~0ull; run_timed(BACK); settle(); depth = 0; } else run_plain(BACK);
    return r[0];
}

// ---- What is full ----------------------------------------------------------------------------------
// Notes when one of these has nothing left to give, and how far the pools were filled after a frame.
#define EWRAM_END 0x0203ADE4u  // what the game's memory functions return then
#define SPARE_TASK 0x03007ED0u // task.c: behind the local ones
static struct { uint32_t at, back[64]; int backs; } give[3]; // TaskCreate, EwramMalloc, VramMalloc
static struct { uint32_t tasks, locals, attacks, sprites, channels, heap, tiles, refused, left_out, no_heap, no_tiles, solids, list_full; } most;
static uint32_t leave_free_at, note_count_at, add_at, solid_at;
static uint8_t replaying;
static uint32_t first_full; // the first frame in which something was refused
static uint32_t watch_pc, watch_calls, watch_first; // WATCH
static uint32_t word(uint32_t a) { uint32_t v; memcpy(&v, mem + a, 4); return v; }
static uint32_t half(uint32_t a) { uint16_t v; memcpy(&v, mem + a, 2); return v; }
static void watched(uint32_t pc) {
    if (pc == watch_pc) { if (!watch_calls++) watch_first = frame_now; return; }
    if (pc == add_at || pc == solid_at) { // of the room's lists of what can touch what, one entry is the end mark
        uint32_t n = pc == add_at ? mem[0x02022EB0 + r[1] * 2 + mem[r[0]] - 1u] : mem[0x02022F40 + r[1]], room = pc == add_at ? 31 : 7;
        if (replaying) return;
        if (n >= room) most.list_full++; else if (pc == add_at) { if (n + 1 > most.attacks) most.attacks = n + 1; } else if (n + 1 > most.solids) most.solids = n + 1;
        return;
    }
    for (int g = 0; g < 3; g++) {
        if (pc == give[g].at) {
            uint32_t back = r[14]; int k = 0;
            while (k < give[g].backs && give[g].back[k] != back) k++;
            if (k == give[g].backs && k < 64 && !(back & 3) && (back - CODE) >> 2 < CODE_WORDS) { give[g].back[give[g].backs++] = back; kind[(back - CODE) >> 2] = K_WATCH; }
        }
        for (int k = 0; k < give[g].backs; k++) if (give[g].back[k] == pc) {
            if (replaying) continue;
            uint32_t was = most.left_out + most.refused + most.no_heap + most.no_tiles;
            if (g == 0 && (r[0] >> 24 == 2 || r[0] == SPARE_TASK || r[0] == 0x03002500)) { if (mem[leave_free_at]) most.left_out++; else most.refused++; }
            if (g == 1 && r[0] == EWRAM_END) most.no_heap++;
            if (g == 2 && r[0] == EWRAM_END) most.no_tiles++;
            if (!was && was != most.left_out + most.refused + most.no_heap + most.no_tiles) first_full = frame_now;
        }
    }
}
static void watch(void) {
    static const char *const name[3] = {"TaskCreate", "EwramMalloc", "VramMalloc"};
    for (int g = 0; g < 3; g++) { give[g].at = sym(name[g]); kind[(give[g].at - CODE) >> 2] = K_WATCH; }
    add_at = sym("PortCollisionAdd"), solid_at = sym("PortSolidAdd"); kind[(add_at - CODE) >> 2] = kind[(solid_at - CODE) >> 2] = K_WATCH;
    for (int i = 0; i < vars; i++) { if (!strcmp(var[i].name, "sLeaveFree")) leave_free_at = var[i].at; if (!strcmp(var[i].name, "sNotes")) note_count_at = var[i].at + 200 * 56; }
    if (!leave_free_at || !note_count_at) { fprintf(stderr, "the pools have other names now\n"); exit(2); }
}
#define MOST(what, v) do { uint32_t v_ = (v); if (v_ > most.what) most.what = v_; } while (0)
static void fill(void) {
    uint32_t n = 0, l = 0, c = 0, h = 0, t = 0;
    for (uint32_t t_ = word(0x03002560); t_ != 0x03000000 && n < 300; t_ = 0x03000000 + half(t_ + 4)) n += t_ < 0x03006F00;
    for (uint32_t i = 0; i < 32; i++) l += word(0x03006F00 + i * 0x70 + (i < 28 ? 0 : (i - 28) * 0x74) + 0x14) != 0;
    for (uint32_t i = 0; i < 12; i++) c += (mem[0x03000560 + 0x50 + i * 0x40] & 0xC7) != 0;
    for (uint32_t p = 0x02000000; p && h < 0x20000; p = word(p)) { int32_t s = (int32_t)word(p + 4); if (s < 0) h += (uint32_t)-s; if (!word(p)) break; }
    uint32_t slots = half(0x03002488) / 4; for (uint32_t i = 0; i < slots && i < 256; ) { uint32_t k = mem[0x030064B0 + i]; t += k; i += k ? k : 1; }
    MOST(tasks, n); MOST(locals, l); MOST(channels, c); MOST(heap, h / 1024); MOST(tiles, slots ? t * 100 / slots : 0); MOST(sprites, word(note_count_at));
}

static void say_most(void) {
    printf("  most: tasks %u, local effects %u of 32, in the lists of a room %u of 31, solid %u of 7, sprites %u of 200, sound channels %u, heap %u KB, sprite memory %u%% | effects left out %u, tasks refused %u, no memory %u, no sprite memory %u, list full %u, first in frame %u\n",
        most.tasks, most.locals, most.attacks, most.solids, most.sprites, most.channels, most.heap, most.tiles, most.left_out, most.refused, most.no_heap, most.no_tiles, most.list_full, first_full);
}

// ---- Recordings ------------------------------------------------------------------------------------
#define KEYS 0x00FE0000u
#define SAVE 0x0B000000u // the save memory's copy, in the space above the ring
#define SLOTS 14         // net/rollback.c: a snapshot every 3 frames
#define SLOT(i) (0x0A100000u + (uint32_t)(i) * 0x80000u)
static uint8_t *rec, **at; static uint32_t frames;
static uint32_t F_frame, F_save, F_load, F_hash, F_warp, F_convert, F_draw, F_mix;
static uint16_t u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t u32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static const uint8_t *load_recording(const char *path) { // the save
    gzFile f = gzopen(path, "rb"); if (!f) { perror(path); exit(2); }
    size_t room = 1 << 20, n = 0; int k; rec = malloc(room);
    while ((k = gzread(f, rec + n, (unsigned)(room - n))) > 0) if ((n += (size_t)k) == room) rec = realloc(rec, room *= 2);
    gzclose(f);
    if (n < 20 || memcmp(rec, "KREC", 4)) { fprintf(stderr, "%s is not a recording\n", path); exit(2); }
    rec = realloc(rec, n + 64);
    frames = u32(rec + 4); at = malloc((frames + 1) * sizeof *at);
    uint8_t *p = rec + 20 + u32(rec + 16);
    for (uint32_t i = 0; i < frames; i++) {
        at[i] = p; uint32_t steps = p[9]; p += 10;
        for (uint32_t j = 0; j < steps; j++) p += *p == 0 ? 6 : *p == 8 ? 9 : 5 + *p;
        if (p > rec + n) { fprintf(stderr, "%s ends in frame %u\n", path, i); exit(2); }
    }
    return rec + 20;
}
static uint64_t hash(void) { int was = timed; timed = 0; call(F_hash, KEYS + 16, 0, 0, 0); timed = was; uint64_t h; memcpy(&h, mem + KEYS + 16, 8); return h; }
static uint32_t option(const char *name, uint32_t usual) { const char *v = getenv(name); return v ? (uint32_t)strtoul(v, NULL, 0) : usual; }
static int checked, look = 1; // look: compare with the hashes in the recording. CHECK=0 for another version of the game
static uint16_t guessed[4]; static int guess_on; // instead of the recording's buttons
static void frame(uint32_t f, uint32_t flags) {
    const uint8_t *p = at[f] + 10; int was = timed; uint64_t want = 0; int have = 0;
    timed = 0; frame_now = f;
    for (int n = at[f][9]; n--; ) {
        if (*p == 0) { call(F_warp, p[1], u16(p + 2), p[4], p[5]); p += 6; }
        else if (*p == 8) { memcpy(&want, p + 1, 8); have = 1; p += 9; }
        else if (*p == 3) { // as Recorder.gain
            uint32_t k = 0x02020EE0u + p[1] * 0x1A8u, state = sym("sub_0805C618"); uint16_t last = 0x16;
            mem[k + 0xDD] = p[2]; memcpy(mem + k + 0xD6, &last, 2); memcpy(mem + k + 0x78, &state, 4); p += 8;
        }
        else { memcpy(mem + u32(p + 1), p + 5, *p); p += 5 + *p; }
    }
    memcpy(mem + KEYS, guess_on ? (const void *)guessed : at[f], 8);
    timed = was;
    in_game = 1; call(F_frame, KEYS, at[f][8], flags, 0); in_game = 0;
    if (have && look) { uint64_t h = hash(); checked++; if (h != want) { printf("FAIL frame %u: state %016llx, the recording says %016llx\n", f, (unsigned long long)h, (unsigned long long)want); exit(1); } }
}
// From the model to a console in an online game: 41,800 frames of the logs of a New 2DS XL (three games, version 11, 2 and 3 players)
// against the model in the same frames; the game again from the log of version 0.12.0, see kSameRow. Old: 335 frames of a single player's log and the speed test; its snapshots and replays while
// online are assumed. shell: what is not in the game library, that is the map, the upload, the network, the name tags.
static const struct { double game, game_ms, convert, shell, save, load, replay; } kFit[2] = {{1.27, 0, 1.63, 0.73, 1.28, 1.07, 1.20}, {1.13, 0, 1.13, 0.95, 1.2, 1.2, 1.2}};
#define FITX(x) kFit[o_].x
static double ms(uint64_t c) { return (double)c / (M.mhz * 1000.0); }
static int more(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? 1 : x > y ? -1 : 0; }
static double part(double *v, uint32_t n, double p) { if (!n) return 0; qsort(v, n, sizeof *v, more); return v[(uint32_t)((n - 1) * p)]; }

// ---- Late buttons ----------------------------------------------------------------------------------
static int late_game(uint32_t slot, uint32_t late, uint32_t from, uint32_t to, const char *name) {
    uint64_t *right = calloc(to + 1, sizeof *right); // 0: not known
    if (getenv("STATES")) {
        FILE *f = fopen(getenv("STATES"), "r"); unsigned i; unsigned long long h; if (!f) { perror(getenv("STATES")); return 2; }
        while (fscanf(f, "%u %llx", &i, &h) == 2) if (i < to) right[i] = h;
        fclose(f);
    } else if (look) for (uint32_t i = 0; i < to; i++) { const uint8_t *p = at[i] + 10; for (int k = at[i][9]; k--; p += *p == 0 ? 6 : *p == 8 ? 9 : 5 + *p) if (*p == 8) memcpy(&right[i], p + 1, 8); }
    const int o_ = M.mhz < 400; uint64_t *state = calloc(to + 1, sizeof *state);
    uint16_t (*used)[4] = calloc(to + 1, sizeof *used);
    double *v = calloc(to + 1, sizeof *v), sum = 0, worst = 0; uint32_t n = 0, worst_at = 0, back = 0, replays = 0, wrong = 0, compared = 0, blank = 0;
    look = 0;
    for (uint32_t i = 0; i < to; i++) {
        int in = i >= from, went = 0; double t = 0; uint64_t a;
        timed = i + 40 >= from;
        if (i >= late) { // the buttons of frame i - late are here
            uint32_t f = i - late;
            if (memcmp(used[f], at[f], 8)) {
                uint32_t first = f / 3 * 3; wrong++; went = 1;
                a = cyc; call(F_load, SLOT(first / 3 % SLOTS), 0, 0, 0); t += ms(cyc - a) * FITX(load);
                if (getenv("SPOIL")) mem[option("SPOIL", 0)] ^= 1;
                for (uint32_t q = first; q < i; q++) {
                    if (q > first && q % 3 == 0) { a = cyc; call(F_save, SLOT(q / 3 % SLOTS), 0, 0, 0); t += ms(cyc - a) * FITX(save); }
                    for (uint32_t k = 0; k < 4; k++) used[q][k] = q <= f || k == slot ? u16(at[q] + k * 2) : u16(at[f] + k * 2);
                    memcpy(guessed, used[q], 8); guess_on = 1;
                    a = cyc; frame(q, 3); t += ms(cyc - a) * FITX(replay); replays++;
                    state[q] = hash();
                }
                if (in) back++;
            }
            // frame f is confirmed now
            if (right[f] && ++compared && right[f] != state[f]) { printf("FAIL %s, slot %u, %u late, frame %u: state %016llx instead of %016llx\n", name, slot, late, f, (unsigned long long)state[f], (unsigned long long)right[f]); return 1; }
        }
        if (i % 3 == 0) { a = cyc; call(F_save, SLOT(i / 3 % SLOTS), 0, 0, 0); t += ms(cyc - a) * FITX(save); }
        for (uint32_t k = 0; k < 4; k++) used[i][k] = k == slot ? u16(at[i] + k * 2) : i >= late && i > 0 ? u16(at[i - late] + k * 2) : 0;
        memcpy(guessed, used[i], 8); guess_on = 1;
        int draw = timed && !(o_ && went && blank < 2); blank = draw ? 0 : blank + 1; // pacing.c: two in a row at most
        a = cyc; frame(i, draw ? 0 : timed ? 1 : 3); t += ms(cyc - a) * FITX(game) + FITX(game_ms);
        if (timed && !draw) t += FITX(shell);
        if (draw) { a = cyc; call(F_convert, 0, 0, 0, 0); t += ms(cyc - a) * FITX(convert) + FITX(shell); flush_caches(); }
        state[i] = hash();
        if (in) { v[n++] = t; sum += t; if (t > worst) worst = t, worst_at = i; }
    }
    printf("%s ok, slot %u, buttons %u late: %u states equal, %u wrong guesses, %u ticks went back, %u frames replayed | tick %.2f, 99%% %.2f, worst %.2f in %u\n", name, slot, late, compared, wrong, back, replays, sum / (n ? n : 1), part(v, n, 0.01), worst, worst_at);
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 3) { fprintf(stderr, "model ELF RECORDING\n"); return 2; }
    for (int c = 0; c < 16; c++) for (int x = 0; x < 16; x++) {
        int n = x >> 3 & 1, z = x >> 2 & 1, cc = x >> 1 & 1, v = x & 1, t;
        switch (c >> 1) { case 0: t = z; break; case 1: t = cc; break; case 2: t = n; break; case 3: t = v; break; case 4: t = cc && !z; break; case 5: t = n == v; break; case 6: t = !z && n == v; break; default: t = 1; }
        if (c < 14 && c & 1) t = !t;
        if (t) passes[c] |= (uint16_t)(1 << x);
    }
    mem = mmap(NULL, 0x10000000, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    code = (uint32_t *)(void *)(mem + CODE);
    load_elf(argv[1]);
    const char *rom = getenv("KATAM_ROM");
    FILE *f = fopen(rom ? rom : "rom/katam.gba", "rb"); if (!f || fread(mem + 0x08000000, 1, 0x1000000, f) != 0x1000000) { fprintf(stderr, "no ROM\n"); return 2; } fclose(f);
    const uint8_t *save = load_recording(argv[2]);
    look = (int)option("CHECK", 1);
    M = getenv("CPU") && !strcmp(getenv("CPU"), "old") ? kOld : kNew;
    F_frame = sym("guest_frame"), F_save = sym("guest_save"), F_load = sym("guest_load"), F_hash = sym("guest_hash"), F_warp = sym("guest_warp"), F_convert = sym("guest_convert");
    F_draw = sym("CtrRenderFrame"), F_mix = sym("PortMixerRender");
    uint32_t name = 0; for (const char *s = argv[2]; *s; s++) if (*s == '/') name = (uint32_t)(s + 1 - argv[2]);
    uint32_t save_size = u32(rec + 16), slot = option("SLOT", 0), from = option("FROM", 0), to = option("TO", frames), every = option("EVERY", 6), counting = option("COUNT", 0);
    if (save_size) memcpy(mem + SAVE, save, save_size);
    mem[KEYS + 64] = 0; memcpy(mem + KEYS + 32, &(uint32_t[]){save_size ? SAVE : 0, save_size}, 8);
    if (!call(sym("guest_init"), slot, u32(rec + 8), u32(rec + 12), KEYS + 32)) { fprintf(stderr, "no start\n"); return 1; }
    call(sym("guest_wide"), !(getenv("VIEW") && !strcmp(getenv("VIEW"), "classic")), 0, 0, 0);
    if (to > frames) to = frames;
    FILE *out = getenv("FRAMES") ? fopen(getenv("FRAMES"), "w") : NULL;
    if (out) fprintf(out, counting ? "frame instructions\n" : "frame game draw convert sound snapshot restore replay tick0 tick1 tick4 tick8 tick12\n");
    if (getenv("LATE")) return late_game(slot, option("LATE", 6), from, to, argv[2] + name);
    FILE *states = getenv("STATES") ? fopen(getenv("STATES"), "w") : NULL;
    watch();
    int draw_fn = fn_of[(F_draw - CODE) >> 2], mix_fn = fn_of[(F_mix - CODE) >> 2];
    int watch_fn = getenv("WATCH") ? fn_of[(sym(getenv("WATCH")) - CODE) >> 2] : 0; double watch_ms = 0; uint32_t watch_at = 0;
    if (watch_fn) { watch_pc = sym(getenv("WATCH")); kind[(watch_pc - CODE) >> 2] = K_WATCH; }
    uint32_t n = 0, warm = from > 40 ? from - 40 : 0;
    double *v[8]; for (int i = 0; i < 8; i++) v[i] = calloc(frames + 1, sizeof(double)); // frame, game, draw, convert, sound, tick4, tick8, tick12
    const int o_ = M.mhz < 400;
#define FIT(x) kFit[o_].x
    uint32_t deep = 0, worst_at = 0, worst12_at = 0; double worst = 0, worst12 = 0, snap_sum = 0, load_sum = 0, replay_sum = 0, replay_most = 0; uint32_t snaps = 0, loads = 0, replays = 0;
    static uint64_t was_c[60000], best_c[60000]; const int profile = getenv("PROFILE") ? 1 + !!getenv("REPLAYS") : 0; double chain[15];
    for (uint32_t i = 0; i < to; i++) {
        if (counting) {
            uint64_t c = count; frame(i, i < from ? 1 : 0); if (i >= from) fill(); if (i >= from && out) fprintf(out, "%u %llu\n", i, (unsigned long long)(count - c));
            if (i >= from) v[0][n++] = (double)(count - c); if (i >= from && (double)(count - c) > worst) worst = (double)(count - c), worst_at = i;
            continue;
        }
        int on = i >= warm, in = i >= from; double save_ms = 0;
        timed = on;
        if (i % 3 == 0) { uint64_t a = cyc; call(F_save, SLOT(i / 3 % SLOTS), 0, 0, 0); if (in) { save_ms = ms(cyc - a) * FIT(save); snap_sum += save_ms; snaps++; } }
        if (!on) { frame(i, 3); if (states && i % 10 == 9) fprintf(states, "%u %llx\n", i, (unsigned long long)hash()); continue; }
        uint64_t a = cyc, d = fn_all[draw_fn], x = fn_all[mix_fn], w = fn_all[watch_fn];
        if (profile == 1) memcpy(was_c, fn_c, sizeof was_c);
        frame(i, 0);
        double all = ms(cyc - a) * FIT(game) + FIT(game_ms), draw = ms(fn_all[draw_fn] - d) * FIT(game), sound = ms(fn_all[mix_fn] - x) * FIT(game);
        if (watch_fn && ms(fn_all[watch_fn] - w) * FIT(game) > watch_ms) watch_ms = ms(fn_all[watch_fn] - w) * FIT(game), watch_at = i;
        a = cyc; call(F_convert, 0, 0, 0, 0); double conv = ms(cyc - a) * FIT(convert) + FIT(shell); flush_caches();
        timed = 0;
        if (states && i % 10 == 9) fprintf(states, "%u %llx\n", i, (unsigned long long)hash());
        if (!in) continue;
        fill();
        double t[5] = {all + conv + save_ms, 0, 0, 0, 0}, restore = 0, one = 0;
        if (all + conv > worst) { worst = all + conv; worst_at = i; if (profile == 1) for (int k = 0; k < fns; k++) best_c[k] = fn_c[k] - was_c[k]; }
        v[0][n] = all + conv, v[1][n] = all - draw - sound, v[2][n] = draw, v[3][n] = conv, v[4][n++] = sound;
        if (every && i % every == every - 1 && i >= 15) { // back from the start of frame i+1, all frames again
            static const uint32_t depth[5] = {0, 1, 4, 8, 12}; double cost[13] = {0}, saves[13] = {0};
            uint32_t first = (i + 1 - 12) / 3 * 3, begin = i + 1 - 12; int looked = look; look = 0; replaying = timed = 1; if (profile == 2) memcpy(was_c, fn_c, sizeof was_c);
            a = cyc; call(F_load, SLOT(first / 3 % SLOTS), 0, 0, 0); restore = ms(cyc - a) * FIT(load);
            double extra = 0;
            for (uint32_t q = first; q <= i; q++) {
                double sv = 0;
                if (q > first && q % 3 == 0) { a = cyc; call(F_save, SLOT(q / 3 % SLOTS), 0, 0, 0); sv = ms(cyc - a) * FIT(save); }
                a = cyc; frame(q, 3); double c = ms(cyc - a) * FIT(replay);
                replay_sum += c; replays++; if (c > replay_most) replay_most = c; one += c;
                if (q < begin) extra += c; else cost[i + 1 - q] = c, saves[i + 1 - q] = sv; // by how far back it lies: 12 .. 1
            }
            replaying = timed = 0; look = looked; load_sum += restore; loads++;
            uint64_t h = hash(); (void)h;
            for (int k = 1; k < 5; k++) { // the snapshot lies up to 2 frames further back
                double s = restore; uint32_t g = i + 1 - depth[k], more_ = g % 3;
                for (uint32_t q = 1; q <= depth[k] + more_ && q <= 12; q++) s += cost[q] + (q < depth[k] + more_ ? saves[q] : 0);
                if (depth[k] == 12) s += extra;
                t[k] = t[0] + s;
            }
            // An Old 3DS leaves the picture out in a tick that replays (pacing.c).
            double less = o_ ? draw + conv - FIT(shell) : 0;
            for (int k = 1; k < 5; k++) t[k] -= less;
            v[5][deep] = t[2], v[6][deep] = t[3], v[7][deep++] = t[4];
            if (t[4] > worst12) { worst12 = t[4], worst12_at = i; if (profile == 2) { for (int k = 0; k < fns; k++) best_c[k] = fn_c[k] - was_c[k]; for (int k = 0; k < 13; k++) chain[k] = cost[k]; } }
        }
        if (out) fprintf(out, "%u %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f\n", i, all - draw - sound, draw, conv, sound, save_ms, restore, one / 12, t[0], t[1], t[2], t[3], t[4]);
    }
    if (out) fclose(out);
    if (states) fclose(states);
    if (counting && watch_fn) printf("  %s: %u calls, the first in frame %u\n", getenv("WATCH"), watch_calls, watch_first);
    if (counting) { printf("%s ok, %d hashes; instructions a frame: average %.0f, worst %.0f in frame %u\n", argv[2] + name, checked, ({ double s = 0; for (uint32_t i = 0; i < n; i++) s += v[0][i]; s / (n ? n : 1); }), worst, worst_at); say_most(); return 0; }
    double s[5] = {0}; for (int k = 0; k < 5; k++) { for (uint32_t i = 0; i < n; i++) s[k] += v[k][i]; s[k] /= n ? n : 1; }
    double top[5]; for (int k = 0; k < 5; k++) top[k] = part(v[k], n, 0);
    printf("%s ok, %d hashes, %u frames | frame %.2f, worst %.2f in %u (parts, average/worst: game %.2f/%.2f draw %.2f/%.2f convert+shell %.2f/%.2f sound %.2f/%.2f) | snapshot %.2f restore %.2f replay %.2f/%.2f | tick with 4, 8, 12 replays%s, worst: %.2f %.2f %.2f in %u\n",
        argv[2] + name, checked, n, s[0], worst, worst_at, s[1], top[1], s[2], top[2], s[3], top[3], s[4], top[4], snap_sum / (snaps ? snaps : 1), load_sum / (loads ? loads : 1), replay_sum / (replays ? replays : 1), replay_most,
        o_ ? " and no picture" : "", part(v[5], deep, 0), part(v[6], deep, 0), part(v[7], deep, 0), worst12_at);
    say_most();
    if (watch_fn) printf("  %s: at most %.2f ms, in frame %u; %u calls, the first in frame %u\n", getenv("WATCH"), watch_ms, watch_at, watch_calls, watch_first);
    if (getenv("PROFILE")) {
        FILE *o = fopen(getenv("PROFILE"), "w"); fprintf(o, "# frame %u, model's ms by function\n", profile == 2 ? worst12_at : worst_at); if (profile == 2) { fprintf(o, "# replays, ms:"); for (int k = 12; k; k--) fprintf(o, " %.2f", chain[k]); fprintf(o, "\n"); }
        for (int k = 0; k < 40; k++) { int b = 0; for (int j = 1; j < fns; j++) if (best_c[j] > best_c[b]) b = j; if (!best_c[b]) break; fprintf(o, "%8.3f %s\n", ms(best_c[b]), fn[b].name); best_c[b] = 0; }
        fclose(o);
    }
    return 0;
}
