// Runs the ARM build of ppu_fast.c on this machine, one instruction at a time.
//
//   armsim ELF [FILE...]    the made-up scenes, then every recorded frame in the files
//
// It checks that the ARM code draws exactly what the native build draws, counts executed
// instructions for each function, and gives a rough cycle estimate: one cycle an instruction,
// plus load-use and multiply waits, wrong branch guesses, and L1 misses (16 KB, 4 ways, 32-byte
// lines, assumed to hit in L2). That is a model, not a measurement; only the console can measure.
// Covers the integer ARM instructions gcc makes for this file and stops at any other.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../ppu_bench.h"
#include "record.h"
#include "sim_map.h"

#define L2_CYCLES 20
#define WRONG_BRANCH 6

static uint8_t code[0x20000], ram[SIM_END - SIM_LINES];
static uint32_t r[16], ge;
static int N, Z, C, V;
static uint64_t count, cycles, ready[17], misses, wrong;

static void die(const char *what, uint32_t pc, uint32_t op) {
    fprintf(stderr, "armsim: %s at %08x: %08x\n", what, pc, op);
    exit(2);
}

static uint8_t *at(uint32_t a, uint32_t n) {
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
    if (store) return; // no allocation on a write miss; the write buffer takes it
    misses++;
    cycles += L2_CYCLES;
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
    } else die("unknown instruction", pc, op);
    r[15] = next;
}

// --- running --------------------------------------------------------------

static struct { uint32_t start, end; char name[40]; uint64_t n, c; } fn[128];
static int fns;
static uint32_t entry;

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
            if ((y[3] & 15) != 2 || !y[2] || fns == 128) continue;
            fn[fns].start = y[1];
            fn[fns].end = y[1] + y[2];
            snprintf(fn[fns++].name, 40, "%s", (char *)b + t[4] + y[0]);
        }
    }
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
    memset(ready, 0, sizeof ready);
    memset(l1, 0, sizeof l1);
    for (int i = 0; i < 128; i++) for (uint8_t k = 0; k < 4; k++) l1[i].age[k] = k;
    count = cycles = misses = wrong = 0;
    for (int i = 0; i < fns; i++) fn[i].n = fn[i].c = 0;
    r[13] = SIM_STACK;
    r[14] = 0xFFFFFFF0;
    r[15] = entry;
    int k = 0;
    while (r[15] != 0xFFFFFFF0) {
        uint64_t before = cycles;
        if (r[15] < fn[k].start || r[15] >= fn[k].end)
            for (k = 0; k < fns - 1 && (r[15] < fn[k].start || r[15] >= fn[k].end); k++) {}
        step();
        fn[k].n++;
        fn[k].c += cycles - before;
    }
    int same = !memcmp(want, at(SIM_OUT, sizeof want), sizeof want);
    if (detail) {
        printf("%-42s %5.2f M instr  model %5.2f M cycles = %4.2f ms at 804 MHz  %5.1f K L1 misses  %s\n", name,
               (double)count / 1e6, (double)cycles / 1e6, (double)cycles / 804e3, (double)misses / 1e3,
               same ? "same picture" : "WRONG PICTURE");
        for (int i = 0; i < fns; i++)
            if (fn[i].n * 25 > count)
                printf("      %-16s %4.0f%% of cycles, %6.0f K instr\n", fn[i].name, 100.0 * (double)fn[i].c / (double)cycles,
                       (double)fn[i].n / 1e3);
    }
    return !same;
}

int main(int argc, char **argv) {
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
        printf("%d game frames: mean %.2f M instr, model %.2f ms at 804 MHz\n", n, (double)all_n / n / 1e6, (double)all / n / 804e3);
        worst_c.vram = (const uint8_t *)worst_vram;
        bad += run("slowest game frame", &worst_c, 1);
    }
    printf("ARM build: %s\n", bad ? "WRONG PICTURES" : "every picture equals the native build");
    return bad != 0;
}
