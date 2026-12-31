// The processor, included twice by model.c: TIMED 0 (fast) and 1 (with caches and waiting times).
#if TIMED
#define NAME(x) x##_timed
#define USE(i) do { if (ready[i] > cyc) cyc = ready[i]; } while (0)
#define USE_EARLY(i) do { if (ready[i] && ready[i] + 1 > cyc) cyc = ready[i] + 1; } while (0)
#define WAIT(n) (cyc += (n))
#define DONE(i, n) (ready[i] = (n) ? cyc + (n) : 0)
#define LD(a, n) data_read(a)
#define ST(a, n) data_write(a)
#else
#define NAME(x) x##_plain
#define USE(i) ((void)0)
#define USE_EARLY(i) ((void)0)
#define WAIT(n) ((void)0)
#define DONE(i, n) ((void)0)
#define LD(a, n) ((void)0)
#define ST(a, n) ((void)0)
#endif

static void NAME(run)(uint32_t stop) {
    for (;;) {
        uint32_t pc = r[15];
        if (pc == stop) return;
        if (pc & 1) { NAME(thumb)(); continue; }
        uint32_t i = (pc - CODE) >> 2;
        if (i >= CODE_WORDS) die("runs outside the program", pc, 0);
        uint32_t op = code[i], next = pc + 4;
        uint8_t k = kind[i];
        if (k == K_NEW) k = kind[i] = classify(op);
        if (k == K_WATCH) { watched(pc); k = classify(op); }
        count++;
#if TIMED
        fetch(pc);
        cyc++;
        cur_ins++;
#endif
        uint32_t cond = op >> 28;
        if (cond != 14 && k != K_UNCOND) {
            if (!(passes[cond] >> (N << 3 | Z << 2 | C << 1 | V) & 1)) {
#if TIMED
                if (k == K_B) branch(pc, 0, 1);
                else if (k == K_BX) branch(pc, 0, 1);
#endif
                r[15] = next;
                continue;
            }
        }
        const uint32_t rn = op >> 16 & 15, rd = op >> 12 & 15, rs = op >> 8 & 15, rm = op & 15;
#define R(i) ((i) == 15 ? pc + 8 : r[i])
#define PUT(i, v, w) do { uint32_t v_ = (v); if ((i) == 15) { next = v_; WAIT(4); } else { r[i] = v_; DONE(i, w); } } while (0)
        switch (k) {
        case K_UNCOND: // pld, barriers
            if ((op & 0xFD70F000) == 0xF550F000) {
#if TIMED
                uint32_t off = op & 0x02000000 ? R(rm) << (op >> 7 & 31) : op & 0xFFF;
                USE(rn);
                preload(op & 0x00800000 ? R(rn) + off : R(rn) - off);
#endif
            } else if ((op & 0xFE000000) == 0xFA000000) { // blx label
                r[14] = next;
                next = (pc + 8 + (uint32_t)((int32_t)(op << 8) >> 6) + (op >> 23 & 2)) | 1;
#if TIMED
                enter(next & ~1u, r[14]);
#endif
            } else if (op == 0xF57FF01F) { }
            else if ((op & 0xFE000000) == 0xFC000000 || (op & 0xFF000000) == 0xFE000000) { }
            else die("unknown instruction", pc, op);
            break;
        case K_BX:
            USE(rm);
            next = R(rm);
            if (op & 0x20) {
                r[14] = pc + 4;
                WAIT(5);
#if TIMED
                enter(next & ~1u, r[14]);
#endif
            } else WAIT(rm == 14 ? 3 : 5);
#if TIMED
            if (cond != 14) branch(pc, 1, 1);
#endif
            break;
        case K_B:
#if TIMED
            branch(pc, 1, cond != 14);
#endif
            next = pc + 8 + (uint32_t)((int32_t)(op << 8) >> 6);
            if (op & 0x01000000) {
                r[14] = pc + 4;
#if TIMED
                enter(next, r[14]);
#endif
            }
            break;
        case K_MUL: {
            USE(rm); USE(rs);
            uint32_t v = r[rm] * r[rs];
            if (op & 0x00200000) { USE(rd); v += r[rd]; }
            WAIT(1);
            r[rn] = v; DONE(rn, 2);
            if (op & 0x00100000) { N = v >> 31; Z = !v; WAIT(2); }
            break;
        }
        case K_MULL: {
            USE(rm); USE(rs);
            uint64_t a = r[rm], b = r[rs], v;
            v = op & 0x00400000 ? (uint64_t)((int64_t)(int32_t)a * (int32_t)b) : a * b;
            if (op & 0x00200000) { USE(rn); USE(rd); v += (uint64_t)r[rn] << 32 | r[rd]; }
            WAIT(2);
            r[rd] = (uint32_t)v; DONE(rd, 2);
            r[rn] = (uint32_t)(v >> 32); DONE(rn, 2);
            if (op & 0x00100000) { N = v >> 63; Z = !v; }
            break;
        }
        case K_SMUL: {
            USE(rm); USE(rs);
            int32_t a = (int32_t)r[rm], b = (int32_t)r[rs];
            uint32_t q = op >> 21 & 3;
            b = op & 0x40 ? b >> 16 : (int16_t)b;
            if (q == 1) { uint32_t v = (uint32_t)((int64_t)a * b >> 16); if (!(op & 0x20)) v += r[rd]; r[rn] = v; }
            else {
                a = op & 0x20 ? a >> 16 : (int16_t)a;
                if (q == 2) die("smlal of half-words", pc, op);
                r[rn] = (uint32_t)(a * b) + (q == 0 ? r[rd] : 0);
            }
            DONE(rn, 2);
            break;
        }
        case K_CLZ: USE(rm); PUT(rd, r[rm] ? (uint32_t)__builtin_clz(r[rm]) : 32, 0); break;
        case K_EXCL: { // ldrex, strex
            uint32_t a = r[rn];
            USE(rn);
            if (op & 0x00100000) {
                uint32_t w = op >> 21 & 3; LD(a, 4);
                r[rd] = w == 0 ? *(uint32_t *)(mem + a) : w == 2 ? mem[a] : *(uint16_t *)(mem + a);
                if (w == 1) die("ldrexd", pc, op);
            } else {
                uint32_t w = op >> 21 & 3; ST(a, 4);
                if (w == 0) *(uint32_t *)(mem + a) = r[rm]; else if (w == 2) mem[a] = (uint8_t)r[rm]; else if (w == 3) *(uint16_t *)(mem + a) = (uint16_t)r[rm]; else die("strexd", pc, op);
                r[rd] = 0;
            }
            WAIT(4);
            break;
        }
        case K_HALF: {
            uint32_t q = op >> 5 & 3, off;
            if (op & 0x00400000) off = rs << 4 | rm; else { USE(rm); off = r[rm]; }
            USE(rn);
            uint32_t base = R(rn), moved = op & 0x00800000 ? base + off : base - off, a = op & 0x01000000 ? moved : base;
            check(a, pc, op);
            if (!(op & 0x01000000) || (op & 0x00200000)) r[rn] = moved, DONE(rn, 0);
            if (op & 0x00100000) {
                uint32_t v;
                LD(a, 2);
                if (q != 2 && a & 1) die("odd address", pc, a);
                if (q == 1) v = *(uint16_t *)(mem + a); else if (q == 2) v = (uint32_t)(int8_t)mem[a]; else v = (uint32_t)*(int16_t *)(mem + a);
                PUT(rd, v, 2);
            } else if (q == 1) { USE(rd); ST(a, 2); if (a & 1) die("odd address", pc, a); *(uint16_t *)(mem + a) = (uint16_t)r[rd]; }
            else if (q == 2) { if (a & 3) die("odd address", pc, a); LD(a, 8); r[rd] = *(uint32_t *)(mem + a); r[rd + 1] = *(uint32_t *)(mem + a + 4); DONE(rd, 2); DONE(rd + 1, 2); if (a & 4) WAIT(1); }
            else { if (a & 3) die("odd address", pc, a); USE(rd); USE(rd + 1); ST(a, 8); *(uint32_t *)(mem + a) = r[rd]; *(uint32_t *)(mem + a + 4) = r[rd + 1]; if (a & 4) WAIT(1); }
            break;
        }
        case K_MEDIA: {
            uint32_t q = op >> 20 & 0xFF, sub = op >> 4 & 15, m = r[rm], rot = (op >> 10 & 3) * 8, t = rot ? m >> rot | m << (32 - rot) : m;
            USE(rm);
            if (q == 0x6B && sub == 3) PUT(rd, __builtin_bswap32(m), 0);
            else if (q == 0x6B && sub == 11) PUT(rd, (m & 0xFF00FF) << 8 | (m >> 8 & 0xFF00FF), 0);
            else if (sub == 7 && (q & 0xF8) == 0x68) {
                uint32_t v;
                switch (q & 7) {
                case 6: v = t & 0xFF; break;
                case 7: v = t & 0xFFFF; break;
                case 2: v = (uint32_t)(int8_t)t; break;
                case 3: v = (uint32_t)(int16_t)t; break;
                case 4: v = t & 0xFF00FF; break;
                default: die("unknown extension", pc, op); v = 0;
                }
                if (rn != 15) { USE(rn); v = (q & 7) == 4 ? ((v + r[rn]) & 0xFFFF) | ((v & 0xFFFF0000) + (r[rn] & 0xFFFF0000)) : v + r[rn]; }
                PUT(rd, v, 0);
            } else if (q == 0x68 && (sub & 3) == 1) {
                uint32_t n = op >> 7 & 31;
                USE(rn);
                PUT(rd, op & 0x40 ? (r[rn] & 0xFFFF0000) | ((uint32_t)((int32_t)m >> (n ? n : 31)) & 0xFFFF) : (r[rn] & 0xFFFF) | (m << n & 0xFFFF0000), 0);
            } else if (q == 0x68 && sub == 11) { USE(rn); PUT(rd, (r[rn] & ge) | (m & ~ge), 0); }
            else if (q == 0x65 && sub == 9) { // uadd8
                uint32_t v = 0; ge = 0; USE(rn);
                for (int b = 0; b < 32; b += 8) { uint32_t s = (r[rn] >> b & 255) + (m >> b & 255); v |= (s & 255) << b; if (s > 255) ge |= 255u << b; }
                PUT(rd, v, 0);
            } else if ((q == 0x6E || q == 0x6F || q == 0x6A || q == 0x6B) && (sub & 3) == 1) {
                int32_t v = (int32_t)m; uint32_t n = op >> 7 & 31, bits = op >> 16 & 31;
                v = op & 0x40 ? v >> (n ? n : 31) : (int32_t)((uint32_t)v << n);
                if (q >= 0x6E) { int32_t hi = bits > 30 ? 0x7FFFFFFF : (int32_t)((1u << bits) - 1); v = v < 0 ? 0 : v > hi ? hi : v; }
                else { int32_t hi = bits > 30 ? 0x7FFFFFFF : (int32_t)((1u << bits) - 1); v = v < -hi - 1 ? -hi - 1 : v > hi ? hi : v; }
                PUT(rd, (uint32_t)v, 0);
            } else die("unknown media instruction", pc, op);
            break;
        }
        case K_MEM_REG: case K_MEM_IMM: {
            uint32_t off;
            if (k == K_MEM_REG) { int c = C; USE(rm); off = shifted(r[rm], op >> 5 & 3, op >> 7 & 31, &c); if (op >> 7 & 31 && (op >> 5 & 0x7F) != 8) WAIT(1); }
            else off = op & 0xFFF;
            USE(rn);
            uint32_t base = R(rn), moved = op & 0x00800000 ? base + off : base - off, a = op & 0x01000000 ? moved : base;
            check(a, pc, op);
            if (op & 0x00100000) {
                uint32_t v;
                LD(a, 4);
                if (op & 0x00400000) v = mem[a]; else { if (a & 3) die("odd address", pc, a); v = *(uint32_t *)(mem + a); }
                if (!(op & 0x01000000) || (op & 0x00200000)) r[rn] = moved, DONE(rn, 0);
                PUT(rd, v, 2);
            } else {
                USE(rd);
                uint32_t v = rd == 15 ? pc + 8 : r[rd];
                ST(a, 4);
                if (op & 0x00400000) mem[a] = (uint8_t)v; else { if (a & 3) die("odd address", pc, a); *(uint32_t *)(mem + a) = v; }
                if (!(op & 0x01000000) || (op & 0x00200000)) r[rn] = moved, DONE(rn, 0);
            }
            break;
        }
        case K_BLOCK: {
            USE(rn);
            uint32_t list = op & 0xFFFF, n = (uint32_t)__builtin_popcount(list), base = r[rn];
            uint32_t a = op & 0x00800000 ? base + (op >> 24 & 1) * 4 : base - n * 4 + (op >> 24 & 1 ? 0 : 4);
            uint32_t end = op & 0x00800000 ? base + n * 4 : base - n * 4;
            check(a, pc, op); check(a + n * 4 - 4, pc, op);
            if (a & 3) die("odd address", pc, a);
            if (op & 0x00100000) {
                if (op & 0x00200000) r[rn] = end;
                for (uint32_t j = 0, b = 0; j < 16; j++) {
                    if (!(list >> j & 1)) continue;
                    if (!b || !(a & 31)) LD(a, 4);
                    if (!(++b & 1)) WAIT(1);
                    uint32_t v = *(uint32_t *)(mem + a);
                    if (j == 15) next = v; else { r[j] = v; DONE(j, 2); }
                    a += 4;
                }
                if (list >> 15) WAIT(3);
            } else {
                for (uint32_t j = 0, b = 0; j < 16; j++) {
                    if (!(list >> j & 1)) continue;
                    USE(j);
                    if (!b || !(a & 31)) ST(a, 4);
                    if (!(++b & 1)) WAIT(1);
                    *(uint32_t *)(mem + a) = j == rn ? base : R(j);
                    a += 4;
                }
                if (op & 0x00200000) r[rn] = end;
            }
            DONE(rn, 0);
            break;
        }
        case K_DATA: {
            uint32_t q = op >> 21 & 15, s = op >> 20 & 1, b, v = 0;
            int c = C;
            if (op & 0x02000000) { uint32_t n = rs * 2; b = op & 0xFF; if (n) { b = b >> n | b << (32 - n); c = b >> 31; } }
            else if (op & 0x10) {
                WAIT(1); USE_EARLY(rm); USE(rs);
                b = shifted_reg(R(rm), op >> 5 & 3, r[rs] & 255, &c);
            } else {
                if (op & 0xFE0) USE_EARLY(rm); else USE(rm);
                b = shifted(R(rm), op >> 5 & 3, op >> 7 & 31, &c);
            }
            uint32_t a = 0;
            if (q != 13 && q != 15) { USE(rn); a = R(rn); }
#define ADD(x, y, z) do { uint64_t u = (uint64_t)(x) + (y) + (z); v = (uint32_t)u; if (s) { V = (~((x) ^ (y)) & ((x) ^ v)) >> 31; C = u >> 32 & 1; N = v >> 31; Z = !v; } } while (0)
            uint32_t nb = ~b, na = ~a, cc = (uint32_t)C;
            switch (q) {
            case 0: v = a & b; goto logic;
            case 1: v = a ^ b; goto logic;
            case 2: ADD(a, nb, 1u); break;
            case 3: ADD(b, na, 1u); break;
            case 4: ADD(a, b, 0u); break;
            case 5: ADD(a, b, cc); break;
            case 6: ADD(a, nb, cc); break;
            case 7: ADD(b, na, cc); break;
            case 8: v = a & b; goto test;
            case 9: v = a ^ b; goto test;
            case 10: ADD(a, nb, 1u); goto none;
            case 11: ADD(a, b, 0u); goto none;
            case 12: v = a | b; goto logic;
            case 13: v = b; goto logic;
            case 14: v = a & ~b; goto logic;
            default: v = ~b;
            logic: if (s) { N = v >> 31; Z = !v; C = c; } break;
            test: N = v >> 31; Z = !v; C = c; goto none;
            }
            PUT(rd, v, 0);
            none: break;
        }
        case K_VFP: next = vfp(op, pc, next); WAIT(TIMED ? 2 : 0); break;
        case K_VMEM: {
            uint32_t n = op & 255, dbl = op >> 8 & 1, d = dbl ? (rd | (op >> 18 & 16)) * 2 : rd << 1 | (op >> 22 & 1), base = R(rn);
            USE(rn);
            uint32_t up = op >> 23 & 1, before = op >> 24 & 1, wb = op >> 21 & 1, words, a;
            if (before && !wb) { a = up ? base + n * 4 : base - n * 4; words = dbl ? 2 : 1; }
            else { a = up ? base : base - n * 4; words = dbl ? n & ~1u : n; if (wb) r[rn] = up ? base + n * 4 : base - n * 4; }
            check(a, pc, op);
            for (uint32_t j = 0; j < words; j++, a += 4) {
                if (op & 0x00100000) { if (!j || !(a & 31)) LD(a, 4); vreg.u[d + j] = *(uint32_t *)(mem + a); }
                else { if (!j || !(a & 31)) ST(a, 4); *(uint32_t *)(mem + a) = vreg.u[d + j]; }
            }
            WAIT(words / 2);
            break;
        }
        case K_COP: // barriers, thread register
            if (op & 0x00100000) { if ((op & 0x0FFF0FFF) == 0x0E1D0F70) r[rd] = 0x1FF000; }
            break;
        case K_NOP: break;
        default: die("unknown instruction", pc, op);
        }
        r[15] = next;
#undef R
#undef PUT
#undef ADD
    }
}
#undef NAME
#undef USE
#undef USE_EARLY
#undef WAIT
#undef DONE
#undef LD
#undef ST
#undef TIMED
