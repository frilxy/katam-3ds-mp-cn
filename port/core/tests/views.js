// Which memory differs between consoles that play the same session from different slots?
//   node views.js [seed] [frames] [player mask] [every n frames] [names to skip, regex]
// Prints: first frame, variable or task struct + offset, times seen, example.
'use strict';
const { doors, tourist, Core, players, symbol, REGION, tasks, fn } = require('./core.js');
const [seed = 1, frames = 3600, mask = 15, every = 1] = process.argv.slice(2, 6).map(Number);
const skip = new RegExp(process.argv[6] || '^$');
const RNG = 0x030068D8, LOCAL_TASKS = 0x03006F00;
const room = (x, i) => x.u16(0x02020EE0 + i * 0x1A8 + 0x60);

(async () => {
    const c = [];
    for (let s = 0; s < 4; s++) if (mask >> s & 1) {
        const x = await Core.open();
        x.start(mask, s, seed);
        c.push(x);
    }
    const next = players(seed), seen = new Map(), tour = tourist(seed, doors(c[0])), rooms = new Set();
    let most = 0;
    const note = (f, key, a, b, i) => {
        if (skip.test(key)) return;
        const e = seen.get(key);
        if (e) e.n++;
        else seen.set(key, { f, n: 1, ex: (a >>> 0).toString(16) + ' / ' + (b >>> 0).toString(16) + ' slot ' + i });
    };
    for (let f = 1; f <= frames; f++) {
        const k = next();
        tour(c);
        for (const x of c) x.frame(k, ~mask & 15);
        for (let i = 0; i < 4; i++) rooms.add(room(c[0], i));
        if (c.some((x) => x.u32(RNG) !== c[0].u32(RNG))) { console.log('RNG differs at', f); break; }
        if (f % every) continue;
        const lists = c.map((x) => tasks(x).filter((t) => t.t < LOCAL_TASKS));
        most = Math.max(most, lists[0].length);
        for (let i = 1; i < c.length; i++) {
            if (lists[0].map((t) => t.t).join() !== lists[i].map((t) => t.t).join()) {
                const a = lists[0].map((t) => fn(t.main)), b = lists[i].map((t) => fn(t.main));
                const d = a.findIndex((v, j) => v !== b[j]);
                note(f, 'TASK LIST ' + a[d] + ' / ' + b[d], 0, 0, i);
                continue;
            }
            lists[0].forEach((t, j) => {
                const name = fn(t.main), type = name === 'ObjectMain' ? '.' + c[0].u8(t.p + 0x82).toString(16) : '';
                for (let o = 0; o < t.size; o += 2) {
                    const a = c[0].u16(t.p + o), b = c[i].u16(lists[i][j].p + o);
                    if (a !== b) note(f, name + (o >= 0xb4 ? type : '') + '+0x' + o.toString(16), a, b, i);
                }
            });
        }
        for (const name of ['iwram', 'ewram']) {
            const base = REGION[name][0], ref = new Uint32Array(c[0].bytes(name).slice().buffer);
            for (let i = 1; i < c.length; i++) {
                const b = c[i].bytes(name), o = new Uint32Array(b.buffer, b.byteOffset, b.length >> 2);
                for (let j = 0; j < ref.length; j++) if (ref[j] !== o[j]) {
                    const a = base + j * 4;
                    if (a < 0x02020080 || (a >= 0x03003a20 && a < 0x03006030)) continue; // heaps: see the task structs
                    note(f, symbol(a).split('+')[0], ref[j], o[j], i);
                }
            }
        }
    }
    for (const [n, e] of [...seen].sort((a, b) => a[1].f - b[1].f || (a[0] < b[0] ? -1 : 1)))
        console.log(String(e.f).padStart(6), n.padEnd(34), String(e.n).padStart(7), e.ex);
    console.log('rooms visited', rooms.size, 'most tasks', most, 'last rooms',
        c.map((x) => [0, 1, 2, 3].map((i) => room(x, i)).join(' ')).join(' | '));
})();
