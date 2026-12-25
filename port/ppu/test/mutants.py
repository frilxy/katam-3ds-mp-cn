"""Puts one bug at a time into ppu_fast.c and checks that the random states notice it."""
import os, shlex, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

cc, ref, tmp = sys.argv[1:]
BUGS = [
    ('if (cnt & 0x40) sy -= ', 'if (0) sy -= '),
    ('if (tall && (sy & 256)) map += wide ? 0x1000 : 0x800', 'if (tall && (sy & 256)) map += 0x800'),
    ('n == 1 ? first & last : first', 'n == 1 ? last : first'),
    ('ENTRY(), last)', 'ENTRY(), ~0ull)'),
    ('(uint32_t)(mask >> 32)', '~0u'),
    ('if (UNLIKELY(off >= t->limit)) return;', ''),
    ('uint32_t outside = cnt & 0x2000 ? 0 : ~mask', 'uint32_t outside = ~mask'),
    ('if (wide) t &= ~1u;\n        if (t >= 0x400)', 'if (t >= 0x400)'),
    ('if (t >= 0x400) continue;\n        Spot', 'Spot'),
    ('(one_d ? (uint32_t)(s->w >> 3) << wide : 32)', '((uint32_t)(s->w >> 3) << wide)'),
    ('if (s->mode == 1) o->semi_blocks', 'if (0) o->semi_blocks'),
    ('kind = t2 & touched ? DEEP : MIX', 'kind = MIX'),
    ('uint32_t touched = semi ? t1 | 16 : t1', 'uint32_t touched = t1'),
    ('(effect == 1 ? DEEP_T1 : 0)', 'DEEP_T1'),
    ('over - (over >> 5)', '0'),
    ('if (right > PPU_W || right < left)', 'if (right > PPU_W)'),
    ('if (bottom > PPU_H || bottom < top)', 'if (bottom > PPU_H)'),
    ('if (!lp->o.window || in == out) return;', 'return;'),
    ('if (lp.eva > 16) lp.eva = 16;', ''),
    ('if (lp.evy > 16) lp.evy = 16;', ''),
    ('if (w->fade_key == key) return;', 'if (w->fade_key != ~0u) return;'),
    ('z[0] = z[1] = z[2] = z[3] = 0', 'z[0] = z[1] = z[2] = 0'),
    ('if (blocks & better) o->clash = 1;', ''),
    ('for (int q = 0; q < prio; q++) better', 'for (int q = 1; q < prio; q++) better'),
    ('u >= w8 || v >= h8', 'u >= w8'),
    ('if (lp.o.window) memset', 'if (0) memset'),
    ('{15, 7, 12, 0', '{15, 15, 12, 0'),
    ('if (control & 0x20) {', 'if (1) {'),
    ('mix(w->pal_owner->pal[256 + i]', 'mix(pal[i]'),
    ('((e & OBJ_SEMI) || flags)', '(1)'),
    ('? x - 512 : x', '? x - 511 : x'),
    ('for (int k = 3; k >= 0; k--) {\n        uint32_t bits', 'for (int k = 0; k < 4; k++) {\n        uint32_t bits'),
]
src = open('ppu_fast.c').read()

def run(i):
    old, new = BUGS[i]
    if src.count(old) < 1: return i, 'NOT FOUND'
    c, exe = f'{tmp}/mutant{i}.c', f'{tmp}/mutant{i}'
    try:
        open(c, 'w').write(src.replace(old, new, 1))
        flags = [a for a in shlex.split(cc) if a != '-g']
        subprocess.run(flags + [c, 'ppu_capture.c', 'ppu_port.c', 'ppu_bench.c', 'test/test_ppu.c', ref, '-o', exe], check=True)
        r = subprocess.run([exe, 'fuzz', '1', '3000'], capture_output=True, text=True, errors='replace')
        return i, 'survived' if r.returncode == 0 else 'caught'
    finally:
        for f in (c, exe):
            if os.path.exists(f): os.remove(f)

with ThreadPoolExecutor(4) as pool:
    results = list(pool.map(run, range(len(BUGS))))
for i, r in results:
    if r != 'caught': print(f'{r}: {BUGS[i][0]!r} -> {BUGS[i][1]!r}')
print(f"{sum(r == 'caught' for _, r in results)} of {len(BUGS)} bugs caught")
sys.exit(any(r != 'caught' for _, r in results))
