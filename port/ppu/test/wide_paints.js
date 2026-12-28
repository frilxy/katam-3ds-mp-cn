// Our spray paints (port/core/paints.h) in the game: two sessions play the same, one with the paints that move, one with
// COBALT, whose colours tell the parts of the Kirby apart. Every pixel that differs has to be what the rule gives for its place.
//   node wide_paints.js [seed] [frames]
//   node wide_paints.js [seed] [frames] OUT ...           also pictures of these frames: OUT_f.ppm
'use strict';
const { Wide } = require('./wide.js'), path = require('path');
const { players, tourist, doors } = require(path.resolve(__dirname, '../../core/tests/core.js'));
const [seed = 1, frames = 1500] = process.argv.slice(2, 4).map(Number), out = process.argv[4], shots = new Set(process.argv.slice(5).map(Number));
const COBALT = 14, RAINBOW = 20, GOLD = 21, SILVER = 22, CRYSTAL = 23;

(async () => {
    const a = await Wide.open(1), b = await Wide.open(1), mine = [RAINBOW, CRYSTAL, GOLD, SILVER];
    a.start(15, 0, seed, mine); b.start(15, 0, seed, [COBALT, COBALT, COBALT, COBALT]);
    const next = players(seed), tour = tourist(seed, doors(a));
    let right = 0, blended = 0, wrong = 0, signs = 0, plain = 0, worst = '';
    const seen = new Set();
    for (let f = 0; f < frames; f++) {
        const k = next();
        tour([a, b]);
        a.frame(k, 0, 0); b.frame(k, 0, 0);
        // The colours of the four Kirbys in this picture: the game may have tinted them. entry: from COBALT's colour to the palettes and numbers.
        const pa = a.m._WideTestPalette() >> 1, pb = b.m._WideTestPalette() >> 1, entry = new Map();
        for (let bank = 0; bank < 4; bank++) for (let e = 2; e < 12; e++) {
            const c = b.m.HEAPU16[pb + 256 + bank * 16 + e] & 0x7FFF;
            entry.set(c, [...(entry.get(c) || []), [bank, e]]);
        }
        const at = a.m._WideTestSheens(), h = new Int16Array(a.m.HEAPU16.buffer), sheens = [];
        for (let i = 0; at && i < a.m.HEAP32[at >> 2]; i++) {
            const s = at + 8 + i * 266;
            sheens.push({ x: h[s >> 1], y: h[(s >> 1) + 1], set: a.m.HEAPU8[s + 4], row: a.m.HEAPU8.subarray(s + 10, s + 266) });
        }
        const pals = at + 8 + 4 * 266 + 8, pal = (set, row, e) => a.m.HEAPU16[(pals >> 1) + set * 256 + row * 16 + e] & 0x7FFF, bankOf = (set) => a.m.HEAPU8[at + 8 + 4 * 266 + set];
        const p = a.picture(), q = b.picture();
        if (p.reason !== q.reason || p.reason !== 'ok') { a.m._WideTestClassic(); continue; }
        seen.add(a.room());
        const x = a.m.HEAPU16.subarray(p.pixels >> 1, (p.pixels >> 1) + p.stride * p.height), y = b.m.HEAPU16.subarray(q.pixels >> 1, (q.pixels >> 1) + q.stride * q.height);
        // The phone and the lives stand still.
        const icon = (from, to) => { for (let n = 0; n < 16; n++) if ((b.m.HEAPU16[pb + 240 + n] & 0x7FFF) === from && (a.m.HEAPU16[pa + 240 + n] & 0x7FFF) === to) return true; return false; };
        let bad = 0;
        for (let v = 0; v < p.height; v++) for (let u = 0; u < p.width; u++) {
            const was = y[v * p.stride + u] & 0x7FFF, is = x[v * p.stride + u] & 0x7FFF, e = entry.get(was);
            if (was === is) { if (e) plain++; continue; }
            if (!e) { blended++; continue; }
            const still = (v >= p.height - 16 && u < 160) || (v < 24 && u < 34);
            const ok = still && icon(was, is) || e.some(([bank, n]) => {
                const mine = sheens.filter((s) => bankOf(s.set) === bank);
                if (!mine.length) return (a.m.HEAPU16[pa + 256 + bank * 16 + n] & 0x7FFF) === is;
                return mine.some((s) => Math.abs(u - s.x) <= 64 && Math.abs(v - s.y) <= 64 && pal(s.set, s.row[(u - s.x + v - s.y + 128) & 255], n) === is);
            });
            // Signs far from their Kirby are drawn around a middle of their own: one of the rows then.
            const far = !ok && e.some(([bank, n]) => sheens.some((s) => bankOf(s.set) === bank && (Math.abs(u - s.x) > 48 || Math.abs(v - s.y) > 48) &&
                [...Array(a.m.HEAPU8[at + 8 + 4 * 266 + 4 + s.set]).keys()].some((r) => pal(s.set, r, n) === is)));
            if (ok) right++; else if (far) signs++; else wrong++, bad++;
        }
        if (bad && !worst) worst = `frame ${f}, room ${a.room()}: ${bad} pixels`;
        if (shots.has(f)) a.write(`${out}_${f}.ppm`, p.pixels, p.width, p.height, p.stride);
    }
    console.log(`${wrong ? 'FAIL' : 'ok'} moving paints, seed ${seed}: ${frames} frames, ${seen.size} rooms; ${right} pixels as the rule says, ${wrong} not; ${signs} of signs, ${blended} blended, ${plain} the same in both ${worst}`);
    process.exitCode = wrong ? 1 : 0;
})();
