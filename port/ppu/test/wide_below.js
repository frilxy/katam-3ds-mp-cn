// The wide picture never shows a row below the lowest one that the original can show, nor a column or row beyond its other
// ends in a room that is large enough. Kirby dies 2 pixels above the end of a room, and what falls down a pit comes to rest
// there, 38 rows below the original's picture: nothing of it may look as if it could be reached.
//   node wide_below.js [ROOM,...]
'use strict';
const { Wide, doors } = require('./wide.js');
const K = 0x02020EE0, L = 0x02023530, NONE = [0, 0, 0, 0], ONLY = process.argv[2] && process.argv[2].split(',').map(Number);
const MORE = [415, 803, 909, 910, 911, 912, 913, 914, 915, 916, 950, 951, 955, 956, 957, 969]; // no door leads there. Not 919: it has no ends
const PIT = { room: 404, column: 27, rows: [4, 9], x: 432 }; // blocks with bombs, on them a switch, below them a gap in the floor
const bad = [];
let pictures = 0, low = 0;

const put = (c, x, y) => { c.m.HEAP32[K + 0x40 >> 2] = x * 256; c.m.HEAP32[K + 0x44 >> 2] = y * 256; };
const heal = (c) => { if (c.m.HEAPU8[K + 0x100] << 24 > 0) c.m.HEAPU8[K + 0x100] = 6; };
function go(c, d) {
    for (let t = 0; c.room() !== d[0] && !c.m._NodeWarp(0, ...d) && t < 600; t++) c.frame(NONE, 0, 1);
    for (let t = 0; c.room() !== d[0] && t < 300; t++) c.frame(NONE, 0, 1);
    return c.room() === d[0];
}

// The ends of the picture against the ends of what the original's camera shows, now or anywhere in the room.
function look(c, room) {
    const p = c.picture(), x = c.m.HEAP32[L + 0xC >> 2] >> 8, y = c.m.HEAP32[L + 0x10 >> 2] >> 8, w = c.u16(L + 0xBC), h = c.u16(L + 0xBE);
    if (p.reason !== 'ok') return;
    const left = x - p.left, top = y - p.top, right = left + p.width, bottom = top + p.height, wrong = [];
    pictures++;
    if (bottom > Math.max(y + 160, h - 40)) wrong.push(`${bottom - Math.max(y + 160, h - 40)} rows too low`);
    if (h >= 288 && top < Math.min(y, 8)) wrong.push('too high');
    if (w >= 416 && left < Math.min(x, 8)) wrong.push('too far left');
    if (w >= 416 && right > Math.max(x + 240, w - 8)) wrong.push('too far right');
    if (bottom === h - 40) low++;
    if (wrong.length && !bad.some((b) => b.startsWith(room + ':'))) bad.push(`${room}: ${wrong.join(', ')} (camera ${x},${y}, room ${w}x${h})`);
}

(async () => {
    const c = await Wide.open(1), way = new Map();
    for (const d of doors(c)) if (!way.has(d[0])) way.set(d[0], d);
    for (const r of MORE) if (!way.has(r)) way.set(r, [r, 7, 5]);
    c.start(1, 0, 1);
    for (let i = 0; i < 60; i++) c.frame(NONE, 0, 1);
    const start = c.save();
    let rooms = 0;
    for (const [room, d] of way) {
        if (room === 919 || ONLY && !ONLY.includes(room)) continue;
        c.load(start);
        if (!go(c, d)) continue;
        rooms++;
        const w = c.u16(L + 0xBC), h = c.u16(L + 0xBE), here = c.save();
        for (const [x, y] of [[24, 24], [w - 24, 24], [24, h - 48], [w >> 1, h - 48], [w - 24, h - 48]]) {
            c.load(here);
            for (let f = 0; f < 30 && c.room() === room; f++) { heal(c); put(c, x, y); c.frame(NONE, 0, f < 29); }
            if (c.room() === room) look(c, room);
        }
        c.m._free(here);
    }
    if (!ONLY || ONLY.includes(PIT.room)) { // the switch falls when the blocks are gone; it must be there, and out of sight
        const kinds = 0x02024ED0, sprites = [];
        c.load(start);
        go(c, way.get(PIT.room));
        for (let f = 0; f < 320; f++) {
            if (f === 60) for (let y = PIT.rows[0]; y < PIT.rows[1]; y++) c.m.HEAPU8[kinds + 1950 * c.m.HEAPU8[L + 0x65E] + y * (c.u16(L + 0xBC) >> 4) + PIT.column] = 0;
            heal(c); put(c, PIT.x - 4, 120); c.frame(NONE, 0, 1);
        }
        const now = c.save(), H = c.m.HEAPU8, button = [];
        for (let a = 0x03000000; a < 0x03008000; a += 4) if (H[a] === 1 && c.u16(a + 0x82) === 0x6D && c.u16(a + 0x60) === PIT.room && c.m.HEAP32[a + 0x40 >> 2] >> 12 === PIT.column) button.push(c.m.HEAP32[a + 0x44 >> 2] >> 8);
        if (button.length !== 1 || button[0] < 180) bad.push(`${PIT.room}: the switch did not fall down the gap (${button})`);
        for (const without of [0, 1]) {
            c.load(now);
            c.m._WideTestNoSprites(without);
            put(c, PIT.x - 4, 120); c.frame(NONE, 0, 0);
            const p = c.picture(), left = (c.m.HEAP32[L + 0xC >> 2] >> 8) - p.left;
            sprites.push(c.rgb((p.pixels) + 2 * ((p.height - 16) * p.stride + PIT.x - left), 16, 16, p.stride));
        }
        c.m._WideTestNoSprites(0);
        if (!sprites[0].equals(sprites[1])) bad.push(`${PIT.room}: a switch at the bottom of the gap is in sight, where Kirby dies`);
    }
    for (const b of bad.slice(0, 12)) console.log('  ' + b);
    console.log(`${bad.length ? 'FAIL' : 'ok'} below: ${rooms} rooms, ${pictures} pictures, ${low} of them down to the original's lowest row; ${bad.length} wrong`);
    process.exitCode = bad.length ? 1 : 0;
})();
