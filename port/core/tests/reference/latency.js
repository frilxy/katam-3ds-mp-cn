// Button press to Kirby's state and to the picture, in game frames, the original against ours.
//   node latency.js [seed] [frames] [probe every n frames]
// Both play the same buttons. At a probe both go on from the same moment twice, once with the buttons
// as they were and once with one of them changed. The first frame that differs is the answer: 0 is
// the frame that read the change. A picture of frame n is on screen from the VBlank that ends it.
'use strict';
const { Core, offline } = require('../core.js');
const { Ref, Compare, ourFrame, at } = require('./reference.js');
const [seed = 1, frames = 9000, every = 23] = process.argv.slice(2, 5).map(Number);
const KEYS = { A: 1, B: 2, Right: 16, Left: 32, Up: 64, Down: 128, R: 256, L: 512, Start: 8 }, LOOK = 12;
const VIDEO = [[0x04000000, 0x56], [0x05000000, 0x400], [0x06000000, 0x18000], [0x07000000, 0x400]];

(async () => {
    const r = await Ref.open(), c = await Core.open(), cmp = new Compare(r, c), next = offline(seed);
    const kirby = at('gKirbys'), table = new Map(), kept = c.save();
    const heap = r.m.HEAPU8, copy = new Uint8Array(heap.length);
    const bytes = (x, a, n) => { const o = x === r ? r.offset(a) : a; return Buffer.from(x.m.HEAPU8.slice(o, o + n)); };
    const look = (x, k, step) => {
        const out = [];
        for (let i = 0; i < LOOK; i++) {
            step(k);
            const p = x === c ? c.m._NodeFramebuffer() : 0;
            out.push({ state: bytes(x, kirby, 0x1A8), memory: Buffer.concat(VIDEO.map(([a, n]) => bytes(x, a, n))),
                screen: p ? Buffer.from(c.m.HEAPU8.slice(p, p + 240 * 160 * 4)) : null });
        }
        return out;
    };
    const first = (a, b, what) => a.findIndex((v, i) => v[what] && !v[what].equals(b[i][what]));
    let probes = 0, unequal = 0, held = [0, 0, 0, 0], hidden = 0;
    // The moments inside a frame of the original: scan line of the read, and of the end of the copy.
    const read = new Map(), line = () => r.m._gba_info(1) & 0xFFFF;
    r.on(at('GetInput'), () => { const l = line(); read.set(l, (read.get(l) || 0) + 1); });
    for (let f = 0; f < frames; f++) {
        if (f > 2700 && f % every === 0 && r.u32(at('gGameplayHudTask'))) {
            const [name, bit] = Object.entries(KEYS)[probes % 9], other = [held[0] ^ bit, 0, 0, 0];
            const label = (held[0] & bit ? 'release ' : 'press ') + name;
            if ((other[0] & 15) !== 15) {
                probes++;
                copy.set(heap);
                const a = look(r, held, (k) => r.frame(k));
                heap.set(copy);
                const b = look(r, other, (k) => r.frame(k));
                heap.set(copy);
                c.save(kept);
                const x = look(c, held, (k) => ourFrame(c, k, 0, 0));
                c.load(kept);
                const y = look(c, other, (k) => ourFrame(c, k, 0, 0));
                c.load(kept);
                const them = [first(a, b, 'state'), first(a, b, 'memory')], us = [first(x, y, 'state'), first(x, y, 'memory'), first(x, y, 'screen')];
                if (them[0] !== us[0] || them[1] !== us[1]) { unequal++; if (unequal < 6) console.log('frame', f, label, 'original', them.join(), 'ours', us.join()); }
                if (us[2] !== us[1]) hidden++;
                const row = table.get(label) || table.set(label, { n: 0, state: {}, memory: {}, screen: {} }).get(label);
                row.n++;
                for (const [i, w] of ['state', 'memory', 'screen'].entries()) row[w][us[i]] = (row[w][us[i]] || 0) + 1;
            }
        }
        held = next();
        if ((held[0] & 15) === 15) held[0] &= ~8;
        r.frame(held);
        ourFrame(c, held);
        const d = cmp.state();
        if (d.length) { console.log('FAIL frame', f, d[0].label, d[0].field); process.exit(1); }
    }
    for (const [l, v] of table) console.log(l.padEnd(14), 'x' + v.n, ...['state', 'memory', 'screen'].map((w) => w + ' ' + Object.entries(v[w]).map(([k, n]) => (k < 0 ? 'none' : k) + ':' + n).join(' ')));
    console.log('the original reads the buttons at scan line', [...read].sort((p, q) => q[1] - p[1]).slice(0, 6).map((e) => e.join(' x')).join(', '));
    console.log(unequal ? 'FAIL' : 'ok', 'seed', seed, probes, 'probes,', unequal, 'with another delay than the original,', hidden, 'where memory changed before anything visible did');
    process.exit(unequal ? 1 : 0);
})();
