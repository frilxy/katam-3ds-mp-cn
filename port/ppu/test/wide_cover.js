// An enemy that is inside the ground which the wide picture has around a small room is behind that ground.
//   node wide_cover.js [seeds]    a Sparky at the left end of room 110 is knocked into the wall. SEEN=1: without the rule, must fail
//   node wide_cover.js rooms [part parts]    two Kirbys in every small room: only enemies and their shots may be drawn less, only
//                                 over the ground or next to the room's end, and never in the original's view
'use strict';
const { Wide, doors } = require('./wide.js'), { tasks, fn } = require('../../core/tests/core.js');
const K = 0x02020EE0, LEVEL = 0x02023530, SPARKY = 0x19, NONE = [0, 0, 0, 0], W = 400, H = 240, args = process.argv.slice(2);
const i32 = (c, a) => c.u32(a) | 0;

// Pixels that the rule changes in the picture that is on the screen now, as [x, y].
function changed(c) {
    const m = c.m, copy = () => { const p = c.picture(), out = new Uint16Array(W * H); for (let y = 0; y < H; y++) out.set(m.HEAPU16.subarray((p.pixels >> 1) + y * p.stride, (p.pixels >> 1) + y * p.stride + W), y * W); return out; };
    const now = copy(), out = [];
    m._WideTestNoCover(1); m._WideTestRedraw();
    const seen = copy();
    m._WideTestNoCover(process.env.SEEN ? 1 : 0); m._WideTestRedraw();
    for (let i = 0; i < now.length; i++) if (now[i] !== seen[i]) out.push([i % W, i / W | 0]);
    return out;
}
// The colours of the sprites in the scene whose figure is at a place, as [x, y] in the picture.
const SIZE = [[8, 8], [16, 16], [32, 32], [64, 64], [16, 8], [32, 8], [32, 16], [64, 32], [8, 16], [8, 32], [16, 32], [32, 64]];
function pixels(c, at, top) {
    const m = c.m, h = m.HEAPU16, s16 = (a) => h[a >> 1] << 16 >> 16, out = [];
    const list = m._WideTestScene() + m._WideTestSceneSize() - 0x6000 - 4 - 256 * 20;
    for (let i = 0, e = list; i < c.u32(list - 4); i++, e += 20) {
        if (Math.abs(s16(e + 16) - at) > 1 || Math.abs(s16(e + 18) - top) > 1) continue;
        const a0 = h[e + 4 >> 1], a1 = h[e + 6 >> 1], a2 = h[e + 8 >> 1], n = h[e + 10 >> 1], tiles = c.u32(e + 12), [w, tall] = SIZE[a0 >> 14 << 2 | a1 >> 14];
        for (let y = 0; y < tall; y++) for (let x = 0; x < w; x++) {
            const tx = a1 & 0x1000 ? w - 1 - x : x, ty = a1 & 0x2000 ? tall - 1 - y : y, tile = (a2 & 0x3FF) + (ty >> 3) * (w >> 3) + (tx >> 3);
            if (tile < n && m.HEAPU8[tiles + tile * 32 + (ty & 7) * 4 + ((tx & 7) >> 1)] >> (tx & 1) * 4 & 15) out.push([s16(e) + x, s16(e + 2) + y]);
        }
    }
    return out;
}
function enter(c, d, players) {
    const mask = 15 & ~players, slots = [0, 1, 2, 3].filter((i) => players >> i & 1);
    for (const i of slots) for (let t = 0; t < 300 && !c.m._NodeWarp(i, ...d); t++) c.frame(NONE, mask, 0);
    for (let t = 0; t < 300 && c.room() !== d[0]; t++) c.frame(NONE, mask, 0);
    return c.room() === d[0];
}
const heal = (c, i) => { if (c.m.HEAPU8[K + i * 0x1A8 + 0x100] << 24 > 0) c.m.HEAPU8[K + i * 0x1A8 + 0x100] = 6; };

async function sparky(seeds) {
    const c = await Wide.open(1), m = c.m;
    let pictures = 0, over = 0, alone = 0, partly = 0;
    if (process.env.SEEN) m._WideTestNoCover(1);
    for (let seed = 1; seed <= seeds; seed++) {
        c.start(1, 0, seed);
        for (let i = 0; i < 120; i++) c.frame(NONE, 14, 0);
        if (!enter(c, [110, 4, 32], 1)) throw Error('room 110 not reached');
        for (let i = 0; i < 40; i++) c.frame(NONE, 14, 0);
        const find = () => tasks(c).filter((t) => fn(t.main) === 'ObjectMain' && c.u8(t.p + 0x82) === SPARKY && i32(c, t.p + 0x44) > 0x1C000)[0];
        let o = find();
        m.HEAP32[o.p + 0x40 >> 2] = 12 * 256;
        m.HEAP32[K + 0x40 >> 2] = (26 + seed % 8) * 256;
        m.HEAP32[K + 0x44 >> 2] = i32(c, o.p + 0x44);
        for (let f = 0; f < 320 && (o = find()); f++) {
            heal(c, 0);
            c.frame([f < 60 ? 0x20 : 0, 0, 0, 0], 14, 0);
            if (!(o = find())) continue;
            const x = i32(c, o.p + 0x40) >> 8, y = i32(c, o.p + 0x44) >> 8;
            if (x > 0) continue;
            pictures++;
            const p = c.picture(), l = pixels(c, x - (i32(c, LEVEL + 0xC) >> 8) + p.left, y - (i32(c, LEVEL + 0x10) >> 8) + p.top);
            // Not over the ground, and nothing of it unless the original shows some of it as well.
            if (l.some(([px, py]) => m._WideTestGround(px, py) && px < p.left - 8)) over++;
            else if (l.length && !l.some(([px, py]) => px >= p.left && py >= p.top && py < p.top + 160)) alone++;
            else if (l.length) partly++;
        }
    }
    const good = pictures > 100 && partly && !over && !alone;
    console.log(`${good ? 'ok' : 'FAIL'} cover: ${pictures} pictures with a Sparky in the wall, ${over} show it over the wall, ${alone} only where the original does not, ${partly} as much of it as the original`);
    process.exit(good ? 0 : 1);
}

async function rooms(part, parts) {
    const c = await Wide.open(1), m = c.m, hit = new Set(), bad = [];
    let x = 77 + part, looked = 0, covered = 0, pixels = 0;
    const r = (n) => { x = Math.imul(x, 1103515245) + 12345 & 0x7fffffff; return (x >> 8) % n; };
    c.start(3, 0, 1);
    for (let i = 0; i < 120; i++) c.frame(NONE, 12, 0);
    const list = [...new Map(doors(c).filter((d) => d[0] < 980).map((d) => [d[0], d])).values()].filter((d, i) => i % parts === part);
    for (const d of list) {
        if (!enter(c, d, 3)) continue;
        c.frame(NONE, 12, 0);
        if (!m._WideTestPieces()) continue;
        const k = [0, 0];
        for (let f = 0; f < 900 && c.room() === d[0]; f++) {
            for (const i of [0, 1]) { if (f % 15 === 0) k[i] = [0x10, 0x20, 0x10, 0x20, 0x80, 0][r(6)] | [0, 1, 1, 2, 2][r(5)]; heal(c, i); }
            c.frame([k[0], k[1], 0, 0], 12, 0);
            const p = c.picture();
            if (f % 3 || p.reason !== 'ok' || !m._WideTestPieces()) continue;
            looked++;
            const l = changed(c);
            if (!l.length) continue;
            covered++; pixels += l.length; hit.add(d[0]);
            const out = l.find(([x, y]) => x >= p.left && x < p.left + 240 && y >= p.top && y < p.top + 160);
            if (out && bad.length < 10) bad.push(`room ${d[0]} frame ${f}: changed in the original's view at ${out}`);
        }
    }
    const good = !bad.length && looked > 1000;
    for (const b of bad) console.log(b);
    console.log(`${good ? 'ok' : 'FAIL'} cover: ${looked} pictures, something covered in ${covered} (${pixels} pixels), rooms ${[...hit].join(' ')}`);
    process.exit(good ? 0 : 1);
}
(args[0] === 'rooms' ? rooms(+(args[1] || 0), +(args[2] || 1)) : sparky(+(args[0] || 12))).catch((e) => { console.error(e); process.exit(2); });
