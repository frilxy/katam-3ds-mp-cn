// Looks for buttons that take two people through as much of the game as possible, from the start of
// an online game with a blank save. No position is ever written, so consoles can repeat it.
//   node make_routes.js SEED FRAMES OUT_1 OUT_2     writes two routes ("frames mask" per line)
'use strict';
const fs = require('fs');
const { Core } = require(__dirname + '/../../port/core/tests/core.js');
const [seed, frames, ...out] = process.argv.slice(2).map((v, i) => i < 2 ? +v : v);
const STEP = 240, TRIES = 400, KIRBY = (i) => 0x02020EE0 + i * 0x1A8;
let x = 12345;
const rnd = (n) => { x ^= x << 13; x >>>= 0; x ^= x >>> 17; x ^= x << 5; x >>>= 0; return x % n; };

// A few hundred frames of walking one way, with jumps, inhaling and tries at doors.
function moves() {
    const l = [], way = rnd(4) ? [0x10, 0x20][rnd(2)] : 0;
    for (let n = 0; n < STEP;) {
        const kind = rnd(12), d = Math.min(STEP - n, 4 + rnd(28));
        l.push([d, kind < 4 ? way | 1 : kind < 6 ? way : kind < 8 ? 0x40 : kind === 8 ? way | 2 : kind === 9 ? 0x80 : kind === 10 ? 0 : (way ^ 0x30) & 0x30]);
        n += d;
    }
    return l;
}
const expand = (l) => l.flatMap(([n, k]) => Array(n).fill(k));

(async () => {
    const c = await Core.open(Buffer.alloc(0x8000, 0xff));
    c.start(3, 0, seed);
    const at = c.save(), best = c.save(), seen = [new Set(), new Set()], path = [[], []];
    const rooms = [new Set(), new Set()], where = (i) => c.u16(KIRBY(i) + 0x60);
    for (let f = 0; f < frames; f += STEP) {
        let top = null;
        for (let t = 0; t < TRIES; t++) {
            c.load(at);
            const plan = [moves(), moves()], keys = plan.map(expand), cells = [new Set(), new Set()], went = [new Set(), new Set()];
            for (let k = 0; k < STEP; k++) {
                c.frame([keys[0][k], keys[1][k]], 12);
                if (k % 8 === 0) for (const i of [0, 1]) {
                    const r = where(i), cell = [r, c.u32(KIRBY(i) + 0x40) >> 13, c.u32(KIRBY(i) + 0x44) >> 13].join();
                    if (!seen[i].has(cell)) cells[i].add(cell);
                    if (!rooms[i].has(r)) went[i].add(r);
                }
            }
            const score = [0, 1].reduce((n, i) => n + cells[i].size + 30 * went[i].size, 0) - 40 * [0, 1].filter((i) => (c.u8(KIRBY(i) + 0x100) << 24 >> 24) <= 0).length;
            if (!top || score > top.score) { top = { score, plan, cells, went }; c.save(best); }
        }
        c.load(best); c.save(at);
        for (const i of [0, 1]) { path[i].push(...top.plan[i]); top.cells[i].forEach((v) => seen[i].add(v)); top.went[i].forEach((v) => rooms[i].add(v)); }
    }
    out.forEach((file, i) => fs.writeFileSync(file, path[i].map(([n, k]) => n + ' ' + k.toString(16)).join('\n') + '\n'));
    console.log(rooms.map((r, i) => 'player ' + (i + 1) + ': rooms ' + [...r].join(' ')).join('\n'));
})();
