// Four consoles in one online game: New 3DS wide, New 3DS classic, Old 3DS classic, Old 3DS wide. Each has another local player, its
// own pattern of rollbacks (New: up to 12 frames back, Old: up to 4) after wrong buttons, and switches the view at random. An Old 3DS
// leaves the picture out after a rollback. The state that consoles compare has to be the same on all four after every frame.
//   node viewpair.js [seed] [frames] [pause] [narrow]       default 1 12000
//   pause    somebody opens the pause menu every 700 frames and walks through its pages
//   narrow   control: the second console wakes objects by the original view instead of the wide one. Has to fail
// Needs the build of port/ppu/test/wide.mk (WIDE_BUILD).
'use strict';
const { Wide, players, doors, tourist, tasks } = require('../../ppu/test/wide.js');
const args = process.argv.slice(2), seed = Number(args[0] || 1), frames = Number(args[1] || 12000), pause = args.includes('pause'), narrow = args.includes('narrow');
const CONSOLES = [{ wide: 1, back: 12 }, { wide: 0, back: 12 }, { wide: 0, back: 4, old: true }, { wide: 1, back: 4, old: true }], NONE = [0, 0, 0, 0];
let x = seed * 31 + 7, held = NONE, who = 0;
const random = (n) => { x = Math.imul(x, 1103515245) + 12345 & 0x7fffffff; return (x >> 8) % n; };

function menu(k, f) { // play, Start, the pages of the menu, out with B
    const t = f % 700;
    if (t < 400) return k;
    if (t === 400) who = random(4);
    if (t < 440) return NONE.map((_, i) => i === who && t % 20 < 4 ? 8 : 0);
    if (t >= 640) return NONE.map(() => t % 20 < 4 ? 2 : 0);
    if (t % 6 === 0) held = NONE.map(() => random(3) ? 0 : [1, 4, 4, 0x10, 0x20, 0x40, 0x80, 0x100, 0x200, 2, 8][random(11)]);
    return t % 6 < 3 ? held : NONE;
}

(async () => {
    const c = [];
    for (const [i, o] of CONSOLES.entries()) {
        const w = await Wide.open(o.wide);
        if (narrow && i === 1) w.m._WideTestRule(0);
        w.start(15, (i + seed) % 4, seed);
        w.kept = w.save();
        c.push(w);
    }
    const next = players(seed), wrong = players(seed + 1000), tour = tourist(seed, doors(c[0])), rooms = new Set(), kinds = new Set();
    const n = { wide: 0, backs: 0, replays: 0, switches: 0, menus: 0 }, drawn = [0, 0, 0, 0];
    for (let f = 1; f <= frames; f++) {
        const k = pause ? menu(next(), f) : next();
        tour(c);
        c.forEach((w, i) => {
            const o = CONSOLES[i], back = f % (5 + i) ? 0 : 1 + random(o.back);
            if (!random(50)) { w.m._WideTestSet(random(2)); n.switches++; }
            if (back) {
                w.save(w.kept);
                for (let j = 1; j <= back; j++) w.frame(wrong(), 0, j === back ? 0 : 3);
                w.load(w.kept);
                n.backs++; n.replays += back;
            }
            const out = o.old && back;
            w.frame(k, 0, out ? 1 : 0);
            if (!out) drawn[i]++;
        });
        n.wide += c[0].picture().reason === 'ok';
        n.menus += !!(c[0].u32(0x03002440) & 0x400);
        const h = c.map((w) => w.hash());
        if (h.some((y) => y.total !== h[0].total)) {
            const parts = h[0].regions.map((v, i) => h.some((y) => y.regions[i] !== v) ? c[0].m.UTF8ToString(c[0].m._NodeHashRegionName(i)) : '').filter(Boolean);
            console.log(`FAIL seed ${seed}, frame ${f}, room ${c[0].room()}: ${parts.join()} differ, states ${h.map((y) => y.total).join(' ')}`);
            process.exit(1);
        }
        for (let i = 0; i < 4; i++) rooms.add(c[0].u16(0x02020EE0 + i * 0x1A8 + 0x60));
        if (f % 20 === 0) for (const t of tasks(c[0])) kinds.add(t.main);
    }
    console.log(`ok seed ${seed}${pause ? ' with menus' : ''}: ${frames} frames equal on 4 consoles, ${rooms.size} rooms, ${kinds.size} kinds of tasks, ${n.backs} rollbacks, ${n.replays} wrong frames taken back, ${n.switches} switches, wide ${n.wide}, menu ${n.menus}, pictures ${drawn.join('/')}`);
    process.exit(0);
})().catch((e) => { console.log('FAIL', e.stack); process.exit(1); });
