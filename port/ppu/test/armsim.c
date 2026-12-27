// Runs the ARM build of ppu_fast.c on this machine, one instruction at a time.
//
//   armsim ELF [FILE...]           the made-up scenes, then every recorded frame in the files
//   armsim -wide ELF ROM FILE...   ppu_wide.c, on scenes recorded by wide_record.js; the pointers
//                                  in them are used as they are, at the addresses of the game
//   armsim -frame ELF ROM FILE...  the same frames with everything around the renderer, in parts
//
// It checks that the ARM code draws exactly what the native build draws, counts executed
// instructions for each function, and gives a rough cycle estimate: one cycle an instruction,
// plus load-use and multiply waits, wrong branch guesses, and L1 misses (16 KB, 4 ways, 32-byte
// lines, assumed to hit in L2). That is a model, not a measurement; only the console can measure.
// Covers the integer ARM instructions gcc makes for this file and stops at any other.
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../ppu_bench.h"
#include "record.h"
#include "sim_map.h"

// The New 3DS. For an Old 3DS, without L2: MHZ=268 LOAD=42 STORE=40 in the environment.
static uint32_t load_cycles = 20, store_cycles = 0; // a line read past L1, a line written past it
static double mhz = 804;
#define WRONG_BRANCH 6

static uint8_t code[0x300000], ram[SIM_END - SIM_LINES];
static uint32_t r[16], ge;
static int N, Z, C, V;
static uint64_t count, cycles, ready[17], misses, wrong;

static void die(const char *what, uint32_t pc, uint32_t op) {
    fprintf(stderr, "armsim: %s at %08x: %08x\n", what, pc, op);
    exit(2);
}

// For -wide: memory at the game's addresses.
static struct { uint32_t start, size; uint8_t *p; } region[10];

static uint8_t *at(uint32_t a, uint32_t n) {
    for (int i = 0; i < 10 && region[i].size; i++)
        if (a >= region[i].start && a - region[i].start + n <= region[i].size) return region[i].p + (a - region[i].start);
    if (region[0].size && a < SIM_CODE) die("bad address", r[15], a);
    if (a >= SIM_LINES && a + n <= SIM_END) return ram + (a - SIM_LINES);
    if (a >= SIM_CODE && a + n <= SIM_CODE + sizeof code) return code + (a - SIM_CODE);
    die("bad address", r[15], a);
    return NULL;
}

static struct { uint32_t tag[4]; uint8_t age[4]; } l1[128];
static void touch(uint32_t a, int store) {
    uint32_t line = a >> 5, set = line & 127;
    for (int i = 0; i < 4; i++)
        if (l1[set].tag[i] == line) {
            for (int k = 0; k < 4; k++) if (l1[set].age[k] < l1[set].age[i]) l1[set].age[k]++;
            l1[set].age[i] = 0;
            return;
        }
    if (store) { // no allocation on a write miss; the write buffer takes it
        static uint32_t open_line[4], next_line;
        for (int i = 0; i < 4; i++) if (open_line[i] == line) return;
        open_line[next_line++ & 3] = line;
        cycles += store_cycles;
        return;
    }
    misses++;
    cycles += load_cycles;
    int old = 0;
    for (int i = 1; i < 4; i++) if (l1[set].age[i] > l1[set].age[old]) old = i;
    for (int k = 0; k < 4; k++) l1[set].age[k]++;
    l1[set].tag[old] = line;
    l1[set].age[old] = 0;
}

static uint32_t load(uint32_t a, uint32_t n) {
    uint32_t v = 0;
    touch(a, 0);
    memcpy(&v, at(a, n), n);
    return v;
}
static void store(uint32_t a, uint32_t v, uint32_t n) {
    touch(a, 1);
    memcpy(at(a, n), &v, n);
}

static uint32_t reg(uint32_t i) {
    if (ready[i] > cycles) cycles = ready[i];
    return i == 15 ? r[15] + 8 : r[i];
}
static uint32_t early(uint32_t i) { // the shifter needs its input one cycle sooner
    if (ready[i] && ready[i] + 1 > cycles) cycles = ready[i] + 1;
    return reg(i);
}

static uint32_t shift(uint32_t v, uint32_t type, uint32_t n, int imm, int *c) {
    if (imm && n == 0) {
        if (type == 0) return v;
        if (type == 3) { uint32_t o = (uint32_t)*c << 31 | v >> 1; *c = v & 1; return o; }
        n = 32;
    }
    if (n == 0) return v;
    switch (type) {
    case 0: *c = n <= 32 ? n == 32 ? v & 1 : v >> (32 - n) & 1 : 0; return n < 32 ? v << n : 0;
    case 1: *c = n <= 32 ? v >> (n - 1) & 1 : 0; return n < 32 ? v >> n : 0;
    case 2: if (n > 31) { *c = v >> 31; return (uint32_t)((int32_t)v >> 31); }
            *c = v >> (n - 1) & 1; return (uint32_t)((int32_t)v >> n);
    default: n &= 31; if (n) v = v >> n | v << (32 - n); *c = v >> 31; return v;
    }
}

static int passes(uint32_t cond) {
    int t;
    switch (cond >> 1) {
    case 0: t = Z; break;
    case 1: t = C; break;
    case 2: t = N; break;
    case 3: t = V; break;
    case 4: t = C && !Z; break;
    case 5: t = N == V; break;
    case 6: t = !Z && N == V; break;
    default: return 1;
    }
    return t ^ (cond & 1);
}

static uint32_t add(uint32_t a, uint32_t b, uint32_t c, int s) {
    uint64_t u = (uint64_t)a + b + c;
    uint32_t o = (uint32_t)u;
    if (s) { C = u >> 32 & 1; V = (~(a ^ b) & (a ^ o)) >> 31; N = o >> 31; Z = !o; }
    return o;
}

static uint8_t guess[128];
static void branch(uint32_t pc, int taken, int conditional) {
    if (conditional) {
        uint8_t *g = &guess[pc >> 2 & 127];
        if ((*g >= 2) != taken) { wrong++; cycles += WRONG_BRANCH; }
        if (taken && *g < 3) ++*g;
        if (!taken && *g) --*g;
    }
}

static void step(void) {
    uint32_t pc = r[15], op, next = pc + 4;
    memcpy(&op, at(pc, 4), 4);
    count++;
    cycles++;
    uint32_t cond = op >> 28, rn = op >> 16 & 15, rd = op >> 12 & 15, rs = op >> 8 & 15, rm = op & 15;
    int is_branch = (op & 0x0E000000) == 0x0A000000 || (op & 0x0FFFFFD0) == 0x012FFF10;
    if (cond == 15) {
        if ((op & 0xFD70F000) == 0xF550F000) { r[15] = next; return; } // pld
        die("unknown instruction", pc, op);
    }
    if (!passes(cond)) {
        if (is_branch) branch(pc, 0, 1);
        r[15] = next;
        return;
    }
    if (is_branch) branch(pc, 1, cond != 14);
#define SET(i, v, wait) do { uint32_t v_ = (v); if ((i) == 15) next = v_ & ~1u; else { r[i] = v_; ready[i] = (wait) ? cycles + (wait) : 0; } } while (0)

    if ((op & 0x0FFFFFD0) == 0x012FFF10) { // bx, blx
        uint32_t to = reg(rm);
        if (op & 0x20) SET(14, pc + 4, 0);
        next = to;
    } else if ((op & 0x0E000000) == 0x0A000000) { // b, bl
        if (op & 0x01000000) SET(14, pc + 4, 0);
        next = pc + 8 + (uint32_t)((int32_t)(op << 8) >> 6);
    } else if ((op & 0x0FC000F0) == 0x00000090) { // mul, mla
        uint32_t v = reg(rm) * reg(rs) + (op & 0x00200000 ? reg(rd) : 0);
        cycles++;
        SET(rn, v, 2);
        if (op & 0x00100000) { N = v >> 31; Z = !v; }
    } else if ((op & 0x0F8000F0) == 0x00800090) { // long multiply
        uint64_t a = reg(rm), b = reg(rs), v;
        v = op & 0x00400000 ? (uint64_t)((int64_t)(int32_t)a * (int32_t)b) : a * b;
        if (op & 0x00200000) v += (uint64_t)reg(rn) << 32 | reg(rd);
        cycles += 2;
        SET(rd, (uint32_t)v, 2);
        SET(rn, (uint32_t)(v >> 32), 2);
    } else if ((op & 0x0F900090) == 0x01000080) { // smla, smul of half-words
        int32_t a = (int32_t)reg(rm), b = (int32_t)reg(rs);
        uint32_t kind = op >> 21 & 3;
        b = op & 0x40 ? b >> 16 : (int16_t)b;
        if (kind == 1) { // smlaw, smulw
            uint32_t v = (uint32_t)((int64_t)a * b >> 16);
            SET(rn, v + (op & 0x20 ? 0 : reg(rd)), 2);
        } else {
            a = op & 0x20 ? a >> 16 : (int16_t)a;
            if (kind == 2) die("smlal of half-words", pc, op);
            SET(rn, (uint32_t)(a * b) + (kind == 0 ? reg(rd) : 0), 2);
        }
    } else if ((op & 0x0FFF0FF0) == 0x016F0F10) { // clz
        uint32_t v = reg(rm);
        SET(rd, v ? (uint32_t)__builtin_clz(v) : 32, 0);
    } else if ((op & 0x0E000090) == 0x00000090 && (op & 0x60)) { // half-words and pairs
        uint32_t kind = op >> 5 & 3, off = op & 0x00400000 ? rs << 4 | rm : reg(rm);
        uint32_t base = reg(rn), moved = op & 0x00800000 ? base + off : base - off;
        uint32_t a = op & 0x01000000 ? moved : base;
        if (!(op & 0x01000000) || (op & 0x00200000)) SET(rn, moved, 0);
        if (op & 0x00100000) {
            uint32_t v = load(a, kind == 2 ? 1 : 2);
            if (kind == 2) v = (uint32_t)(int8_t)v;
            if (kind == 3) v = (uint32_t)(int16_t)v;
            SET(rd, v, 2);
        } else if (kind == 1) store(a, reg(rd), 2);
        else if (kind == 2) { SET(rd, load(a, 4), 2); SET(rd + 1, load(a + 4, 4), 2); }
        else { store(a, reg(rd), 4); store(a + 4, reg(rd + 1), 4); }
    } else if ((op & 0x0E000010) == 0x06000010) { // media
        uint32_t k = op >> 20 & 0xFF, sub = op >> 4 & 15, m = reg(rm), rot = (op >> 10 & 3) * 8;
        uint32_t t = rot ? m >> rot | m << (32 - rot) : m;
        if (k == 0x6B && sub == 3) SET(rd, __builtin_bswap32(m), 0);
        else if (k == 0x6B && sub == 11) SET(rd, (m & 0xFF00FF) << 8 | (m >> 8 & 0xFF00FF), 0);
        else if (sub == 7 && (k & 0xF8) == 0x68) {
            uint32_t v;
            switch (k & 7) {
            case 6: v = t & 0xFF; break;
            case 7: v = t & 0xFFFF; break;
            case 2: v = (uint32_t)(int8_t)t; break;
            case 3: v = (uint32_t)(int16_t)t; break;
            case 4: v = t & 0xFF00FF; break;
            default: die("unknown extension", pc, op); v = 0;
            }
            if (rn != 15) v = (k & 7) == 4 ? ((v + reg(rn)) & 0xFFFF) | ((v & 0xFFFF0000) + (reg(rn) & 0xFFFF0000)) : v + reg(rn);
            SET(rd, v, 0);
        } else if (k == 0x68 && (sub & 3) == 1) { // pkhbt, pkhtb
            uint32_t n = op >> 7 & 31;
            uint32_t v = op & 0x40 ? (reg(rn) & 0xFFFF0000) | ((uint32_t)((int32_t)m >> (n ? n : 31)) & 0xFFFF)
                                   : (reg(rn) & 0xFFFF) | (m << n & 0xFFFF0000);
            SET(rd, v, 0);
        } else if (k == 0x68 && sub == 11) { // sel
            SET(rd, (reg(rn) & ge) | (m & ~ge), 0);
        } else if ((k == 0x6E || k == 0x6A) && (sub & 3) == 1) { // usat, ssat
            int32_t v = (int32_t)m;
            uint32_t n = op >> 7 & 31, bits = op >> 16 & 31;
            v = op & 0x40 ? v >> (n ? n : 31) : (int32_t)((uint32_t)v << n);
            if (k == 0x6E) { int32_t hi = (int32_t)((1u << bits) - 1); v = v < 0 ? 0 : v > hi ? hi : v; }
            else { int32_t hi = (int32_t)((1u << bits) - 1); v = v < -hi - 1 ? -hi - 1 : v > hi ? hi : v; }
            SET(rd, (uint32_t)v, 0);
        } else die("unknown media instruction", pc, op);
    } else if ((op & 0x0C000000) == 0x04000000) { // word and byte load, store
        int c = C;
        uint32_t off = op & 0x02000000 ? shift(reg(rm), op >> 5 & 3, op >> 7 & 31, 1, &c) : op & 0xFFF;
        uint32_t base = reg(rn), moved = op & 0x00800000 ? base + off : base - off;
        uint32_t a = op & 0x01000000 ? moved : base, n = op & 0x00400000 ? 1 : 4;
        uint32_t v = 0;
        if (!(op & 0x00100000)) v = reg(rd);
        if (!(op & 0x01000000) || (op & 0x00200000)) SET(rn, moved, 0);
        if (op & 0x00100000) SET(rd, load(a, n), 2);
        else store(a, v, n);
    } else if ((op & 0x0E000000) == 0x08000000) { // block transfer
        uint32_t list = op & 0xFFFF, n = (uint32_t)__builtin_popcount(list), base = reg(rn);
        uint32_t a = op & 0x00800000 ? base + (op >> 24 & 1) * 4 : base - n * 4 + (op >> 24 & 1 ? 0 : 4);
        cycles += n / 2;
        if (op & 0x00200000) SET(rn, op & 0x00800000 ? base + n * 4 : base - n * 4, 0);
        for (uint32_t i = 0; i < 16; i++) {
            if (!(list >> i & 1)) continue;
            if (op & 0x00100000) SET(i, load(a, 4), 2);
            else store(a, i == rn ? base : reg(i), 4);
            a += 4;
        }
        if (list >> 15 && (op & 0x00100000)) cycles += 3;
    } else if ((op & 0x0C000000) == 0) { // data processing
        uint32_t kind = op >> 21 & 15, s = op >> 20 & 1, b, v = 0;
        int c = C, write = 1;
        if ((kind & 12) == 8 && !s) die("unknown instruction", pc, op);
        if (op & 0x02000000) {
            uint32_t n = rs * 2;
            b = op & 0xFF;
            if (n) { b = b >> n | b << (32 - n); c = b >> 31; }
        } else if (op & 0x10) {
            cycles++;
            b = shift(early(rm), op >> 5 & 3, reg(rs) & 255, 0, &c);
        } else {
            uint32_t n = op >> 7 & 31;
            b = shift(op & 0xFE0 ? early(rm) : reg(rm), op >> 5 & 3, n, 1, &c);
        }
        uint32_t a = kind == 13 || kind == 15 ? 0 : reg(rn);
        int arithmetic = 0;
        switch (kind) {
        case 0: v = a & b; break;
        case 1: v = a ^ b; break;
        case 2: v = add(a, ~b, 1, (int)s); arithmetic = 1; break;
        case 3: v = add(b, ~a, 1, (int)s); arithmetic = 1; break;
        case 4: v = add(a, b, 0, (int)s); arithmetic = 1; break;
        case 5: v = add(a, b, (uint32_t)C, (int)s); arithmetic = 1; break;
        case 6: v = add(a, ~b, (uint32_t)C, (int)s); arithmetic = 1; break;
        case 7: v = add(b, ~a, (uint32_t)C, (int)s); arithmetic = 1; break;
        case 8: v = a & b; write = 0; break;
        case 9: v = a ^ b; write = 0; break;
        case 10: add(a, ~b, 1, 1); arithmetic = 1; write = 0; break;
        case 11: add(a, b, 0, 1); arithmetic = 1; write = 0; break;
        case 12: v = a | b; break;
        case 13: v = b; break;
        case 14: v = a & ~b; break;
        default: v = ~b; break;
        }
        if (s && !arithmetic) { N = v >> 31; Z = !v; C = c; }
        if (write) SET(rd, v, 0);
    } else if ((op & 0x0F600F00) == 0x0D000B00) { // vldr, vstr of a double, which gcc uses to copy 8 bytes
        static uint32_t d[16][2];
        uint32_t a = reg(rn) + (op & 0x00800000 ? 1u : ~0u) * ((op & 255) * 4), k = op >> 12 & 15;
        for (int i = 0; i < 2; i++) {
            if (op & 0x00100000) d[k][i] = load(a + (uint32_t)i * 4, 4);
            else store(a + (uint32_t)i * 4, d[k][i], 4);
        }
        cycles++;
    } else die("unknown instruction", pc, op);
    r[15] = next;
}

// --- running --------------------------------------------------------------

static struct { uint32_t start, end; char name[40]; uint64_t n, c; } fn[256];
static int fns;
static uint32_t entry;
// Functions whose cycles are counted with everything that they call.
static struct { const char *name; uint32_t start, back, stack; int inside; uint64_t from, c; } watch[6];
static struct { char name[24]; uint32_t at; } object[8]; // variables called sim_...
static int objects;

static void load_elf(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(2); }
    static uint8_t b[1 << 20];
    size_t size = fread(b, 1, sizeof b, f);
    fclose(f);
    uint32_t w[13];
    memcpy(w, b, 52);
    entry = w[6];
    uint32_t ph = w[7], sh = w[8];
    uint16_t phs, phn, shs, shn;
    memcpy(&phs, b + 42, 2); memcpy(&phn, b + 44, 2); memcpy(&shs, b + 46, 2); memcpy(&shn, b + 48, 2);
    for (int i = 0; i < phn; i++) {
        uint32_t p[8];
        memcpy(p, b + ph + (uint32_t)i * phs, 32);
        if (p[0] == 1 && p[4] && p[1] + p[4] <= size) memcpy(at(p[2], p[4]), b + p[1], p[4]);
    }
    for (int i = 0; i < shn; i++) {
        uint32_t s[10], t[10];
        memcpy(s, b + sh + (uint32_t)i * shs, 40);
        if (s[1] != 2) continue; // symbol table
        memcpy(t, b + sh + s[6] * shs, 40);
        for (uint32_t o = 0; o < s[5]; o += 16) {
            uint32_t y[4];
            memcpy(y, b + s[4] + o, 16);
            const char *symbol = (char *)b + t[4] + y[0];
            if ((y[3] & 15) == 1 && !strncmp(symbol, "sim_", 4) && objects < 8) {
                snprintf(object[objects].name, sizeof object[0].name, "%s", symbol);
                object[objects++].at = y[1];
            }
            if ((y[3] & 15) != 2 || !y[2] || fns == 256) continue;
            for (int k = 0; k < 6; k++)
                if (watch[k].name && !strcmp(watch[k].name, symbol)) watch[k].start = y[1];
            fn[fns].start = y[1];
            fn[fns].end = y[1] + y[2];
            snprintf(fn[fns++].name, 40, "%s", (char *)b + t[4] + y[0]);
        }
    }
}

static uint64_t *heat; // cycles of each instruction, for HEAT=file

static void execute(uint32_t stack) {
    for (int i = 0; i < 6; i++) watch[i].inside = 0, watch[i].c = 0;
    memset(ready, 0, sizeof ready);
    memset(l1, 0, sizeof l1);
    for (int i = 0; i < 128; i++) for (uint8_t k = 0; k < 4; k++) l1[i].age[k] = k;
    count = cycles = misses = wrong = 0;
    for (int i = 0; i < fns; i++) fn[i].n = fn[i].c = 0;
    r[13] = stack;
    r[14] = 0xFFFFFFF0;
    r[15] = entry;
    int k = 0;
    while (r[15] != 0xFFFFFFF0) {
        uint64_t before = cycles;
        uint32_t was = r[15];
        for (int i = 0; i < 6 && watch[i].name; i++) {
            if (!watch[i].inside && r[15] == watch[i].start)
                watch[i].inside = 1, watch[i].back = r[14], watch[i].stack = r[13], watch[i].from = cycles;
            else if (watch[i].inside && r[15] == watch[i].back && r[13] == watch[i].stack)
                watch[i].inside = 0, watch[i].c += cycles - watch[i].from;
        }
        if (r[15] < fn[k].start || r[15] >= fn[k].end)
            for (k = 0; k < fns - 1 && (r[15] < fn[k].start || r[15] >= fn[k].end); k++) {}
        step();
        fn[k].n++;
        if (heat) heat[(was - SIM_CODE) / 4 & 0x7FFFF] += cycles - before;
        fn[k].c += cycles - before;
    }
}

static void report(const char *name, int same) {
    printf("%-42s %5.2f M instr  model %5.2f M cycles = %4.2f ms at %.0f MHz  %5.1f K L1 misses  %s\n", name,
           (double)count / 1e6, (double)cycles / 1e6, (double)cycles / (mhz * 1e3), mhz, (double)misses / 1e3,
           same ? "same picture" : "WRONG PICTURE");
    for (int i = 0; i < fns; i++)
        if (fn[i].n * 100 > count)
            printf("      %-16s %4.0f%% of cycles, %6.0f K instr\n", fn[i].name, 100.0 * (double)fn[i].c / (double)cycles,
                   (double)fn[i].n / 1e3);
}

static int run(const char *name, const PpuCapture *c, int detail) {
    static PpuFrame f;
    static PpuWork w;
    static uint32_t want[PPU_W * PPU_H / 2];
    ppu_capture_draw(c, &f, &w, 0, (uint16_t *)(void *)want, PPU_W);

    memset(ram, 0xA5, sizeof ram);
    memcpy(at(SIM_LINES, sizeof c->line), c->line, sizeof c->line);
    memcpy(at(SIM_PAL, 1024), c->pal, 1024);
    memcpy(at(SIM_OAM, 1024), c->oam, 1024);
    memcpy(at(SIM_VRAM, PPU_VRAM_SIZE), c->vram, PPU_VRAM_SIZE);
    execute(SIM_STACK);
    int same = !memcmp(want, at(SIM_OUT, sizeof want), sizeof want);
    if (detail) report(name, same);
    return !same;
}

// One recorded frame: a header, the scene, VRAM, the game's work RAM and the right picture.
typedef struct { uint32_t scene, size, frame, room, note, notes, kept, number; } WideHead;
typedef struct { uint8_t iwram[0x8000], io[0x400], pal[0x400], oam[0x400], notes[200 * 64]; } WideRest;
enum { WIDE_RAM = 0x40000, WIDE_W = 400, WIDE_H = 240 };

static uint8_t *variable(const char *name, uint32_t n) {
    for (int i = 0; i < objects; i++)
        if (!strcmp(object[i].name, name)) return at(object[i].at, n);
    die(name, 0, 0);
    return NULL;
}

static uint32_t call(uint32_t a, uint32_t b, uint32_t c) {
    r[0] = a, r[1] = b, r[2] = c;
    execute(SIM_WIDE + 0x80000 - 64);
    return r[0];
}

// The parts of one frame, in cycles.
enum { NOTING, SKIPPED, CLASSIC, WIDE_ALL, WIDE_CHECK, WIDE_DRAW, WIDE_FIRST, WIDE_FILL, TWO_FIRST, TWO_FILL, CONV_CLASSIC, CONV_WIDE, PARTS };
static const char *const part_name[PARTS] = {
    "noting the sprites, every simulated frame", "scanlines without a picture, every simulated frame",
    "classic frame, all of it", "wide frame, all of it", "  of that: self-check and scene", "  of that: renderer",
    "wide frame, the background is new", "wide frame, keeping rows of the background",
    "  the same on two cores, background is new", "  the same on two cores, keeping rows",
    "conversion to a texture, classic", "conversion to a texture, wide",
};

static int right_picture(const uint16_t *want) {
    uint32_t w = call(3, 0, 0), p;
    memcpy(&p, variable("sim_picture", 4), 4);
    if (w != WIDE_W && w != 268) return 0;
    int lines = w == WIDE_W ? WIDE_H : 160; // the middle size has fewer
    const uint16_t *is = (const uint16_t *)(const void *)at(p, WIDE_W * WIDE_H * 2);
    static int told;
    for (int i = 0; i < WIDE_W * lines; i++)
        if (is[i] != want[i]) {
            if (told++ < 5) printf("x %d y %d is %04x, should be %04x\n", i % WIDE_W, i / WIDE_W, is[i], want[i]);
            return 0;
        }
    return 1;
}

static int frame_parts(const WideHead *h, const WideRest *rest, const uint8_t *clean, const uint16_t *want, uint64_t part[PARTS],
                       int detail) {
    memcpy(code, clean, sizeof code);
    call(0, 0, 0);
    memcpy(variable("sim_notes", sizeof rest->notes), rest->notes, h->note * 200);
    memcpy(variable("sim_number", 4), &h->number, 4);
    if (detail && getenv("HEAT")) heat = calloc(0x80000, 8);
    call(1, h->notes, h->note);
    part[NOTING] = cycles;
    part[WIDE_FILL] = 0;
    int same = 1;
    for (int i = 0; i < 18; i++) { // new, 16 times a part of the background, then all of it is kept
        call(5, h->notes, h->kept);
        call(2, 0, 0);
        uint64_t took = cycles;
        if (i == 0) part[WIDE_FIRST] = took;
        if (detail && i == 0 && getenv("HEAT")) {
            FILE *o = fopen(getenv("HEAT"), "w");
            for (int k = 0; o && k < 0x80000; k++) if (heat[k]) fprintf(o, "%x %llu\n", SIM_CODE + k * 4, (unsigned long long)heat[k]);
            if (o) fclose(o);
        }
        if (detail && i < 2) report(i ? "the second time, keeping rows" : "the first time, nothing kept", 1);
        else if (i < 17 && took > part[WIDE_FILL]) part[WIDE_FILL] = took;
        part[WIDE_ALL] = took;
        if (i < 17) same &= right_picture(want);
    }
    part[WIDE_DRAW] = watch[1].c + watch[2].c + watch[3].c;
    part[WIDE_CHECK] = watch[0].c - part[WIDE_DRAW];
    if (detail) report("wide frame", 1);
    same &= right_picture(want);
    call(8, 0, 0);
    part[CONV_WIDE] = cycles;
    // The same on two cores: what both halves do at the same time counts once.
    memcpy(code, clean, sizeof code);
    call(0, 0, 0);
    memcpy(variable("sim_notes", sizeof rest->notes), rest->notes, h->note * 200);
    memcpy(variable("sim_number", 4), &h->number, 4);
    call(1, h->notes, h->note);
    call(7, 1, 0);
    for (int i = 0; i < 17; i++) {
        call(5, h->notes, h->kept);
        call(2, 0, 0);
        uint64_t less = watch[4].c < watch[5].c ? watch[4].c : watch[5].c, took = cycles - less;
        if (i == 0) part[TWO_FIRST] = took;
        else if (i == 1 || took > part[TWO_FILL]) part[TWO_FILL] = took;
        same &= right_picture(want);
    }
    call(7, 0, 0);
    call(4, 0, 0);
    call(2, 0, 0);
    part[CLASSIC] = cycles;
    call(8, 0, 0);
    part[CONV_CLASSIC] = cycles;
    call(6, 0, 0);
    call(2, 0, 0);
    part[SKIPPED] = cycles;
    return same;
}

static int wide_main(int argc, char **argv) {
    static WideRest rest;
    static uint8_t clean[sizeof code];
    int parts = !strcmp(argv[1], "-frame");
    uint64_t part[PARTS], sum[PARTS] = {0}, most[PARTS] = {0};
    static uint8_t vram[PPU_VRAM_SIZE], ewram[WIDE_RAM], scene[0x10000], own[0x80000];
    static uint16_t want[WIDE_W * WIDE_H];
    uint8_t *rom = calloc(1, 0x1000000);
    int bad = 0, n = 0, slow = 0;
    uint64_t all = 0, worst = 0;
    char name[80];
    watch[0].name = "DrawFrame", watch[1].name = "ppu_wide_begin", watch[2].name = "ppu_wide_work_begin";
    watch[3].name = "ppu_wide_lines", watch[4].name = "sim_upper", watch[5].name = "sim_lower";
    load_elf(argv[2]);
    memcpy(clean, code, sizeof code);
    FILE *f = fopen(argv[3], "rb");
    if (!f || !fread(rom, 1, 0x1000000, f)) return perror(argv[3]), 2;
    fclose(f);
    for (int pass = 0; pass < 2; pass++) { // the second time only the slowest and the first frame, in detail
        int index = 0;
        for (int i = 4; i < argc; i++) {
            WideHead h;
            f = fopen(argv[i], "rb");
            while (f && fread(&h, sizeof h, 1, f) == 1) {
                if (h.size > sizeof scene || fread(scene, h.size, 1, f) != 1 || fread(vram, sizeof vram, 1, f) != 1 ||
                    fread(ewram, sizeof ewram, 1, f) != 1 || fread(want, sizeof want, 1, f) != 1 ||
                    fread(&rest, offsetof(WideRest, notes) + 200 * h.note, 1, f) != 1) die("short file", 0, 0);
                index++;
                if (pass && index != slow && index != 1) continue;
                memset(own, 0xA5, sizeof own);
                region[0].start = SIM_WIDE, region[0].size = sizeof own, region[0].p = own;
                region[1].start = h.scene, region[1].size = h.size, region[1].p = scene;
                region[2].start = 0x06000000, region[2].size = sizeof vram, region[2].p = vram;
                region[3].start = 0x02000000, region[3].size = sizeof ewram, region[3].p = ewram;
                region[4].start = 0x08000000, region[4].size = 0x1000000, region[4].p = rom;
                region[5].start = 0x03000000, region[5].size = sizeof rest.iwram, region[5].p = rest.iwram;
                region[6].start = 0x04000000, region[6].size = sizeof rest.io, region[6].p = rest.io;
                region[7].start = 0x05000000, region[7].size = sizeof rest.pal, region[7].p = rest.pal;
                region[8].start = 0x07000000, region[8].size = sizeof rest.oam, region[8].p = rest.oam;
                memcpy(own, &h.scene, 4);
                if (parts) {
                    int same = frame_parts(&h, &rest, clean, want, part, pass && index == slow);
                    if (pass) continue;
                    for (int k = 0; k < PARTS; k++) {
                        sum[k] += part[k];
                        if (part[k] > most[k]) most[k] = part[k];
                    }
                    if (part[WIDE_FILL] > worst) worst = part[WIDE_FILL], slow = index;
                    bad += !same;
                    n++;
                    continue;
                }
                execute(SIM_WIDE + sizeof own - 64);
                int same = !memcmp(want, own + (SIM_WIDE_OUT - SIM_WIDE), sizeof want);
                if (pass) {
                    snprintf(name, sizeof name, "%s, frame %u in room %u", index == slow ? "slowest" : "first", h.frame, h.room);
                    report(name, same);
                    continue;
                }
                bad += !same;
                all += cycles;
                n++;
                if (cycles > worst) worst = cycles, slow = index;
            }
            if (f) fclose(f);
        }
        if (!pass && n && parts) {
            printf("%d frames, model at %.0f MHz, L1 empty at the start of each part    mean ms  worst ms\n", n, mhz);
            for (int k = 0; k < PARTS; k++) printf("  %-52s %15.3f %9.3f\n", part_name[k], (double)sum[k] / n / (mhz * 1e3), (double)most[k] / (mhz * 1e3));
        } else if (!pass && n) printf("%d wide frames: model mean %.2f ms, worst %.2f ms at %.0f MHz\n", n, (double)all / n / (mhz * 1e3), (double)worst / (mhz * 1e3), mhz);
    }
    printf("ARM build: %s\n", bad ? "WRONG PICTURES" : "every picture equals the web build");
    return bad != 0 || !n;
}

int main(int argc, char **argv) {
    const char *set;
    if ((set = getenv("MHZ"))) mhz = atof(set);
    if ((set = getenv("LOAD"))) load_cycles = (uint32_t)atoi(set);
    if ((set = getenv("STORE"))) store_cycles = (uint32_t)atoi(set);
    if (argc > 4 && (!strcmp(argv[1], "-wide") || !strcmp(argv[1], "-frame"))) return wide_main(argc, argv);
    static PpuCapture c;
    static uint32_t vram[PPU_VRAM_SIZE / 4];
    static Record rec;
    const char *name;
    int bad = 0;
    if (argc < 2) return 2;
    load_elf(argv[1]);
    for (int i = 0; (name = ppu_bench_scene(i, &c, vram)); i++) bad += run(name, &c, 1);
    uint64_t all = 0, all_n = 0, worst = 0;
    int n = 0;
    static PpuCapture worst_c;
    static uint32_t worst_vram[PPU_VRAM_SIZE / 4];
    for (int i = 2; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        while (f && fread(&rec, sizeof rec, 1, f) == 1) {
            // The affine position is not recorded; rebuild it as the scanline loop does.
            int32_t x[2], y[2];
            for (int b = 0; b < 2; b++) {
                x[b] = (int32_t)((rec.io[0][20 + b * 8] | (uint32_t)rec.io[0][21 + b * 8] << 16) << 4) >> 4;
                y[b] = (int32_t)((rec.io[0][22 + b * 8] | (uint32_t)rec.io[0][23 + b * 8] << 16) << 4) >> 4;
            }
            for (int l = 0; l < PPU_H; l++) {
                ppu_capture_line(&c.line[l], rec.io[l], rec.io[l][0], x, y);
                for (int b = 0; b < 2; b++) x[b] += (int16_t)rec.io[l][17 + b * 8], y[b] += (int16_t)rec.io[l][19 + b * 8];
            }
            ppu_capture_memory(&c, rec.vram, rec.pal, rec.oam);
            bad += run("", &c, 0);
            all += cycles;
            all_n += count;
            n++;
            if (cycles > worst) {
                worst = cycles;
                worst_c = c;
                memcpy(worst_vram, rec.vram, sizeof rec.vram);
            }
        }
        if (f) fclose(f);
    }
    if (n) {
        printf("%d game frames: mean %.2f M instr, model %.2f ms at %.0f MHz\n", n, (double)all_n / n / 1e6, (double)all / n / (mhz * 1e3), mhz);
        worst_c.vram = (const uint8_t *)worst_vram;
        bad += run("slowest game frame", &worst_c, 1);
    }
    printf("ARM build: %s\n", bad ? "WRONG PICTURES" : "every picture equals the native build");
    return bad != 0;
}
