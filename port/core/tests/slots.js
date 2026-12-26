// Same session, same inputs, four local slots: the hash must agree on every frame.
//   node slots.js [seed] [frames] [player mask] [cpu: people drop out to the CPU and return]
'use strict';
const { doors, tourist, Core, players, cpuPlan, tasks, fn } = require('./core.js');
const [seed = 1, frames = 20000, mask = 15] = process.argv.slice(2, 5).map(Number), drop = process.argv[5] === 'cpu';

(async () => {
    const c = [];
    for (let s = 0; s < 4; s++) if (mask >> s & 1) {
        const x = await Core.open();
        x.start(mask, s, seed);
        c.push(x);
    }
    const cpu = cpuPlan(drop ? seed : 0), next = players(seed), tour = tourist(seed, doors(c[0])), rooms = new Set(), hashes = new Set();
    for (let f = 1; f <= frames; f++) {
        const k = next(), away = cpu();
        tour(c);
        for (const x of c) x.frame(k, away);
        for (let i = 0; i < 4; i++) rooms.add(c[0].u16(0x02020EE0 + i * 0x1A8 + 0x60));
        const h = c.map((x) => x.hash());
        hashes.add(h[0].total);
        const i = h.findIndex((x) => x.total !== h[0].total);
        if (i < 0) continue;
        const names = h[0].regions.map((v, r) => v !== h[i].regions[r] && c[0].m.UTF8ToString(c[0].m._NodeHashRegionName(r))).filter(Boolean);
        console.log('FAIL seed', seed, 'frame', f, 'view', i, 'differs in', names.join(), 'after', rooms.size, 'rooms');
        const a = tasks(c[0]).filter((t) => fn(t.main) === 'ObjectMain'), b = tasks(c[i]).filter((t) => fn(t.main) === 'ObjectMain');
        a.forEach((t, j) => {
            for (let o = 0; o < 0xac && b[j]; o += 2) if ((o < 0x10 || o >= 0x38) && c[0].u16(t.p + o) !== c[i].u16(b[j].p + o))
                console.log('  object type', c[0].u8(t.p + 0x82).toString(16), 'room', c[0].u16(t.p + 0x60), 'offset', o.toString(16), c[0].u16(t.p + o).toString(16), c[i].u16(b[j].p + o).toString(16));
        });
        const other = (x) => tasks(x).filter((t) => fn(t.main) !== 'ObjectMain' && t.t < 0x03006F00), p = other(c[0]), q = other(c[i]);
        if (p.map((t) => t.t + fn(t.main)).join() !== q.map((t) => t.t + fn(t.main)).join()) {
            const d = p.findIndex((t, j) => !q[j] || t.t !== q[j].t || t.main !== q[j].main);
            console.log('  task lists differ:', p[d] && fn(p[d].main), '/', q[d] && fn(q[d].main), 'of', p.length, q.length);
        }
        p.forEach((t, j) => {
            for (let o = 0; q[j] && o < t.size; o += 2) if (c[0].u16(t.p + o) !== c[i].u16(q[j].p + o))
                console.log('  ', fn(t.main), 'at', t.p.toString(16), 'offset', o.toString(16), c[0].u16(t.p + o).toString(16), c[i].u16(q[j].p + o).toString(16));
        });
        process.exit(1);
    }
    console.log('ok seed', seed, 'mask', mask, drop ? 'with CPU switches,' : '', frames, 'frames,', rooms.size, 'rooms,', hashes.size, 'different hashes');
})();
