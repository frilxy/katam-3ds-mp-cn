// Thumb, for the few functions that run as the original assembly. Included twice like cpu.h.
#if TIMED
#define NAME(x) x##_timed
#define COST(n) (cyc += (n))
#define LD(a) data_read(a)
#define ST(a) data_write(a)
#else
#define NAME(x) x##_plain
#define COST(n) ((void)0)
#define LD(a) ((void)0)
#define ST(a) ((void)0)
#endif
static void NAME(thumb)(void) {
    uint32_t pc = r[15] & ~1u, next = pc + 2, op, a, v;
    int c = C;
    check(pc, pc, 0);
    op = *(uint16_t *)(mem + pc);
    count++;
    COST(1);
#if TIMED
    fetch(pc);
    cur_ins++;
#endif
    const uint32_t d = op & 7, s = op >> 3 & 7, n = op >> 6 & 7, im5 = op >> 6 & 31, h = op >> 8 & 7, im8 = op & 255;
#define NZ(x) (N = (x) >> 31, Z = !(x))
#define ADDS(x, y, z, to) do { uint32_t x_ = (x), y_ = (y); uint64_t u = (uint64_t)x_ + y_ + (z); v = (uint32_t)u; V = (~(x_ ^ y_) & (x_ ^ v)) >> 31; C = u >> 32 & 1; NZ(v); to; } while (0)
#define RD32(x) (check(x, pc, op), LD(x), *(uint32_t *)(mem + ((x) & ~3u)))
    switch (op >> 11) {
    case 0: case 1: case 2: v = shifted(r[s], op >> 11, im5, &c); r[d] = v; C = c; NZ(v); break;
    case 3: { uint32_t b = op & 0x400 ? n : r[n]; if (op & 0x200) ADDS(r[s], ~b, 1u, r[d] = v); else ADDS(r[s], b, 0u, r[d] = v); break; }
    case 4: r[h] = im8; NZ(im8); break;
    case 5: ADDS(r[h], ~im8, 1u, (void)0); break;
    case 6: ADDS(r[h], im8, 0u, r[h] = v); break;
    case 7: ADDS(r[h], ~im8, 1u, r[h] = v); break;
    case 8:
        if (op & 0x400) {
            uint32_t D = d | (op >> 4 & 8), M = op >> 3 & 15, m = M == 15 ? pc + 4 : r[M];
            switch (op >> 8 & 3) {
            case 0: v = (D == 15 ? pc + 4 : r[D]) + m; if (D == 15) { next = v & ~1u; } else r[D] = v; break;
            case 1: ADDS(D == 15 ? pc + 4 : r[D], ~m, 1u, (void)0); break;
            case 2: if (D == 15) next = m & ~1u; else r[D] = m; break;
            default:
                if (op & 0x80) r[14] = (pc + 2) | 1;
                COST(4);
#if TIMED
                if (op & 0x80) enter(m & ~1u, r[14]);
#endif
                r[15] = m; // sets the state
                return;
            }
        } else {
            uint32_t y = r[s], x = r[d];
            switch (op >> 6 & 15) {
            case 0: r[d] = x & y; NZ(r[d]); break;
            case 1: r[d] = x ^ y; NZ(r[d]); break;
            case 2: r[d] = shifted_reg(x, 0, y & 255, &c); C = c; NZ(r[d]); break;
            case 3: r[d] = shifted_reg(x, 1, y & 255, &c); C = c; NZ(r[d]); break;
            case 4: r[d] = shifted_reg(x, 2, y & 255, &c); C = c; NZ(r[d]); break;
            case 5: { uint32_t cc = (uint32_t)C; ADDS(x, y, cc, r[d] = v); break; }
            case 6: { uint32_t cc = (uint32_t)C; ADDS(x, ~y, cc, r[d] = v); break; }
            case 7: r[d] = shifted_reg(x, 3, y & 255, &c); C = c; NZ(r[d]); break;
            case 8: v = x & y; NZ(v); break;
            case 9: ADDS(~y, 0u, 1u, r[d] = v); break;
            case 10: ADDS(x, ~y, 1u, (void)0); break;
            case 11: ADDS(x, y, 0u, (void)0); break;
            case 12: r[d] = x | y; NZ(r[d]); break;
            case 13: r[d] = x * y; NZ(r[d]); break;
            case 14: r[d] = x & ~y; NZ(r[d]); break;
            default: r[d] = ~y; NZ(r[d]); break;
            }
        }
        break;
    case 9: r[h] = RD32(((pc + 4) & ~3u) + im8 * 4); break;
    case 10: case 11:
        a = r[s] + r[n]; check(a, pc, op);
        switch (op >> 9 & 7) {
        case 0: ST(a); if (a & 3) die("odd address", pc, a); *(uint32_t *)(mem + a) = r[d]; break;
        case 1: ST(a); if (a & 1) die("odd address", pc, a); *(uint16_t *)(mem + a) = (uint16_t)r[d]; break;
        case 2: ST(a); mem[a] = (uint8_t)r[d]; break;
        case 3: LD(a); r[d] = (uint32_t)(int8_t)mem[a]; break;
        case 4: if (a & 3) die("odd address", pc, a); r[d] = RD32(a); break;
        case 5: LD(a); if (a & 1) die("odd address", pc, a); r[d] = *(uint16_t *)(mem + a); break;
        case 6: LD(a); r[d] = mem[a]; break;
        default: LD(a); if (a & 1) die("odd address", pc, a); r[d] = (uint32_t)*(int16_t *)(mem + a); break;
        }
        break;
    case 12: a = r[s] + im5 * 4; check(a, pc, op); ST(a); if (a & 3) die("odd address", pc, a); *(uint32_t *)(mem + a) = r[d]; break;
    case 13: a = r[s] + im5 * 4; if (a & 3) die("odd address", pc, a); r[d] = RD32(a); break;
    case 14: a = r[s] + im5; check(a, pc, op); ST(a); mem[a] = (uint8_t)r[d]; break;
    case 15: a = r[s] + im5; check(a, pc, op); LD(a); r[d] = mem[a]; break;
    case 16: a = r[s] + im5 * 2; check(a, pc, op); ST(a); if (a & 1) die("odd address", pc, a); *(uint16_t *)(mem + a) = (uint16_t)r[d]; break;
    case 17: a = r[s] + im5 * 2; check(a, pc, op); LD(a); if (a & 1) die("odd address", pc, a); r[d] = *(uint16_t *)(mem + a); break;
    case 18: a = r[13] + im8 * 4; ST(a); *(uint32_t *)(mem + a) = r[h]; break;
    case 19: r[h] = RD32(r[13] + im8 * 4); break;
    case 20: r[h] = ((pc + 4) & ~3u) + im8 * 4; break;
    case 21: r[h] = r[13] + im8 * 4; break;
    case 22: case 23:
        if ((op & 0xFF00) == 0xB000) { r[13] += op & 0x80 ? -((op & 0x7F) * 4) : (op & 0x7F) * 4; break; }
        if ((op & 0xFE00) == 0xB400) { // push
            uint32_t list = op & 255, m = (uint32_t)__builtin_popcount(op & 0x1FF);
            a = r[13] -= m * 4;
            ST(a); COST(m / 2);
            for (int i = 0; i < 8; i++) if (list >> i & 1) *(uint32_t *)(mem + a) = r[i], a += 4;
            if (op & 0x100) *(uint32_t *)(mem + a) = r[14];
            break;
        }
        if ((op & 0xFE00) == 0xBC00) { // pop
            a = r[13]; LD(a);
            for (int i = 0; i < 8; i++) if (op >> i & 1) r[i] = *(uint32_t *)(mem + a), a += 4, COST(1);
            if (op & 0x100) { v = *(uint32_t *)(mem + a); a += 4; r[13] = a; r[15] = v; COST(4); return; }
            r[13] = a;
            break;
        }
        die("unknown Thumb instruction", pc, op); break;
    case 24: case 25: {
        a = r[h]; COST(2);
        check(a, pc, op);
        for (int i = 0; i < 8; i++) if (op >> i & 1) {
            if (op & 0x800) { LD(a); r[i] = *(uint32_t *)(mem + a); } else { ST(a); *(uint32_t *)(mem + a) = r[i]; }
            a += 4;
        }
        if (!(op & 0x800) || !(op >> h & 1)) r[h] = a;
        break;
    }
    case 26: case 27: {
        uint32_t cond = op >> 8 & 15;
        if (cond > 13) die("unknown Thumb instruction", pc, op);
        if (passes[cond] >> (N << 3 | Z << 2 | C << 1 | V) & 1) next = pc + 4 + (uint32_t)((int32_t)(int8_t)im8 * 2), COST(1);
        break;
    }
    case 28: next = pc + 4 + (uint32_t)((int32_t)(op << 21) >> 20); COST(1); break;
    case 30: r[14] = pc + 4 + (uint32_t)((int32_t)(op << 21) >> 9); break;
    case 29: case 31:
        v = r[14] + (op & 0x7FF) * 2; r[14] = (pc + 2) | 1; COST(1);
        if (op >> 11 == 29) v &= ~3u; else v |= 1;
#if TIMED
        enter(v & ~1u, r[14]);
#endif
        r[15] = v;
        return;
    default: die("unknown Thumb instruction", pc, op);
    }
#undef NZ
#undef ADDS
#undef RD32
    r[15] = next | 1;
}
#undef NAME
#undef COST
#undef LD
#undef ST
