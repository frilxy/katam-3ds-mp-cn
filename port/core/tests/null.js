// Situations in which the original reads through NULL during play: a lit fuse, Droppy or Dark Meta Knight goes
// away while something that belongs to it still runs. Every load and store of the game is checked, as in memory.js.
// All of memory below 0x02000000 is forbidden. The flag that ends an object is the one the game sets when nobody is near.
//   node null.js [seed]
'use strict';
const { Core, tasks, fn, offline, players } = require('./core.js');
const scan = require('./reference/scan.js');
const seed = +(process.argv[2] || 1), KIRBY = 0x02020EE0, SIZE = 0x1A8, HP = 0x100, LIVES = 0x102, ABILITY = 0x103;
const LISTS = 0x08d637ac, PROPS = 0x089331ac, FLAGS = 8, HEALTH = 0x80, TYPE = 0x82, inRom = (a) => a >= 0x08000000 && a < 0x09000000;
const CASES = [
    { name: 'a lit fuse is left behind', type: 0x78, effect: 'sub_080949C8', light: true, end: true },
    { name: 'Droppy goes with an ability on its way', type: 0x32, effect: 'sub_08097C74', ability: 1, end: true },
    { name: 'Dark Meta Knight is beaten, his tornado is not', type: 0x4E, effect: 'sub_080FE76C', beat: true },
];
function places(c, type) {
    const out = [];
    for (let q = 0; q < 983; q++) {
        const at = c.u16(PROPS + q * 0x28 + 0x20), a = at < 287 ? c.u32(LISTS + at * 4) >>> 0 : 0;
        if (!inRom(a)) continue;
        for (let o = c.u32(a) >>> 0, n = 0; inRom(o) && n < 200 && c.u8(o + 1); n++, o += c.u8(o + 1))
            if (c.u8(o + 12) === type) { out.push([q, c.u16(o + 6) >> 4, c.u16(o + 8) >> 4]); break; }
    }
    return out;
}
(async () => {
    let bad = 0;
    for (const t of CASES) {
        const c = await Core.open(null, null, scan.options()), list = places(c, t.type), next = players(seed), h = c.m.HEAPU8;
        c.start(15, 0, seed);
        const before = scan.count();
        let seen = 0, after = 0, at = -1, f = 0;
        for (; f < 60000 && after < 200; f++) {
            const room = Math.floor(f / 3000) % (list.length || 1), here = c.u16(KIRBY + 0x60), all = tasks(c);
            if (!list.length) break;
            for (let i = 0; i < 4; i++) { h[KIRBY + i * SIZE + HP] = 6; h[KIRBY + i * SIZE + LIVES] = 3; if (t.ability && !seen) h[KIRBY + i * SIZE + ABILITY] = t.ability; }
            if (!seen && f > 60 && f % 100 === 1 && here !== list[room][0]) for (let i = 0; i < 4; i++) c.m._NodeWarp(i, ...list[room]);
            const objects = all.filter((x) => fn(x.main) === 'ObjectMain' && c.u8(x.p + TYPE) === t.type);
            if (t.light && !seen && here === list[room][0]) for (const x of objects) c.m.HEAPU32[x.p + FLAGS >> 2] |= 0x40000;
            if (all.some((x) => fn(x.main) === t.effect)) {
                if (!seen) at = f;
                seen++;
                if (seen === 2 && t.end) for (const x of objects) c.m.HEAPU32[x.p + FLAGS >> 2] |= 0x1000;
                if (seen === 2 && t.beat) for (const x of objects) c.m.HEAPU16[x.p + HEALTH >> 1] = 0;
            }
            if (seen >= 2) after++;
            scan.frame = f;
            scan.watch(true);
            c.frame(next(), 0, 3);
            scan.watch(false);
        }
        const hits = scan.count() - before, fail = hits || seen < 3;
        bad += fail ? 1 : 0;
        console.log(fail ? 'FAIL' : 'ok', t.name + ':', list.length, 'rooms, in frame', at + ',', seen, 'frames with it,', hits, 'places outside memory');
    }
    if (bad) scan.report();
    process.exit(bad ? 1 : 0);
})();
