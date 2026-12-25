// Plays the game headless and saves what the map test needs into a scratch directory:
//   sNN.bin       work RAM (EWRAM, then IWRAM) at some moment of play
//   sNN_A.bin     the game's own pause map of area A at that moment:
//                 room tilemap (16 KB), palettes (1 KB), object list (1 KB), picture (240x160 RGB)
//   sNN_world.bin the same for the world map
// node test/map_states.js <directory>
'use strict';
const fs = require('fs'), path = require('path');
const { Core, doors } = require('../../port/core/tests/core.js');
const dir = process.argv[2];
const VISITED = 0x02028ca0, TREASURES = 0x02038960, WORLD = 0x02028c10, KIRBY = 0x02020ee0, LEVEL = 0x02023530;
const KEY = { A: 1, SELECT: 4, START: 8, R: 0x100 };

let x = 99;
const rnd = (n) => { x ^= x << 13; x >>>= 0; x ^= x >>> 17; x ^= x << 5; x >>>= 0; return x % n; };
const area = (c, room) => { const p = c.u32(0x08d6cd0c + 4 * room) >>> 0; return p >>> 24 === 8 ? c.u8(p + 0x46) + 1 : 0; };

// what: rooms (one [room, x, y] per slot), seen (0-100 % of rooms), maps, shards (bits), dress (random abilities)
async function state(n, what) {
    const name = path.join(dir, 's' + String(n).padStart(2, '0'));
    const c = await Core.open();
    const run = (k, count) => { for (let i = 0; i < count; i++) c.frame([k, 0, 0, 0], 14, 0); };
    c.start(1, 0, n + 1);
    run(0, 60);
    const h16 = c.m.HEAPU16, h8 = c.m.HEAPU8, h32 = c.m.HEAPU32;
    if (what.rooms) {
        const left = new Set([0, 1, 2, 3]);
        for (let i = 0; i < 600 && left.size; i++) {
            for (const s of left) if (c.m._NodeWarp(s, ...what.rooms[s])) left.delete(s);
            run(0, 1);
        }
        run(0, 120);
    }
    for (let i = 0; i < 0x120; i++) if (rnd(100) < (what.seen || 0)) h16[(VISITED >> 1) + i] |= 0x8000 | (rnd(3) ? 0x7fff : rnd(256));
    if (what.maps !== undefined) h16[(TREASURES + 0x1c) >> 1] = what.maps;
    if (what.shards) h16[(TREASURES + 0x10) >> 1] = what.shards;
    if (what.seen) for (let i = 1; i < 16; i++) h32[(WORLD >> 2) + i] = rnd(2);
    if (what.dress) for (let s = 0; s < 4; s++) h8[KIRBY + 0x1a8 * s + 0x103] = rnd(27), h8[KIRBY + 0x1a8 * s + 0xdf] = rnd(14);
    if (what.dress) run(0x10, 6), run(0x20, 30); // walking loads the colours of the hats
    fs.writeFileSync(name + '.bin', Buffer.concat([c.bytes('ewram'), c.bytes('iwram')]));
    const save = (tag) => {
        if (tag !== 'world') fixBigRooms(c, tag), run(0, 1);
        const p = c.m._NodeFramebuffer(), rgb = Buffer.alloc(240 * 160 * 3), v = c.bytes('vram');
        for (let i = 0; i < 240 * 160; i++) for (let j = 0; j < 3; j++) rgb[i * 3 + j] = h8[p + i * 4 + j];
        fs.writeFileSync(`${name}_${tag}.bin`, Buffer.concat([v.subarray(0xc000, 0x10000), c.bytes('pltt'), c.bytes('oam'), rgb]));
    };
    const where = () => [0, 1, 2, 3].map((s) => c.u16(LEVEL + 0x668 * s + 0x5f8));
    let at = where(), first = area(c, at[0]);
    if (what.pause === false || first < 1 || first > 9) return console.log(name, at.map((r) => r.toString(16)).join(' '));
    // A colour of the rooms tells whether the map is there. The game does not pause during a door or a fall.
    const open = () => [0, 1, 2, 3, 4, 5, 6, 7].some((i) => c.u16(0x083610f2 + 12 * i + 2) === c.u16(0x05000004));
    for (let i = 0; i < 8 && !open(); i++) {
        if (i) run(0, 97);
        fs.writeFileSync(name + '.bin', Buffer.concat([c.bytes('ewram'), c.bytes('iwram')]));
        run(KEY.START, 3); run(0, 90);
        run(KEY.SELECT, 3); run(0, 60);
    }
    if (!open()) throw new Error(name + ': the pause map did not open');
    at = where(), first = area(c, at[0]);
    const shown = [];
    const visible = (a) => (what.maps >> a & 1) || rooms(c, a).some((r) => h16[(VISITED >> 1) + c.u16(0x089331ac + 0x28 * r + 0x24)] >> 15);
    for (let a = first; ;) {
        save(a);
        shown.push(a);
        do a = a % 9 + 1; while (a !== first && !visible(a));
        if (a === first) break;
        run(KEY.R, 2); run(0, 60 + rnd(9));
    }
    run(KEY.SELECT, 3); run(0, 60);
    save('world');
    console.log(name, 'rooms', at.map((r) => r.toString(16)).join(' '), 'maps', shown.join(''));
}
// Unpacks a run-length block of the ROM.
function unpack(c, p) {
    const out = [], size = c.u32(p) >>> 8;
    for (p += 4; out.length < size;) {
        const f = c.u8(p++);
        if (f & 0x80) { for (let i = 0; i < (f & 0x7f) + 3; i++) out.push(c.u8(p)); p++; }
        else for (let i = 0; i <= f; i++) out.push(c.u8(p++));
    }
    return out;
}
// The pause map writes 32 px rooms with 16-bit writes to odd addresses. A GBA rounds such an address
// down; this build does not, so the room lands one tile too far right and spoils the two tiles after
// it. Puts all of them back: a small room next to it (tiles 1-12, in pairs) still has its right half.
function fixBigRooms(c, a) {
    const h8 = c.m.HEAPU8, mapped = c.u16(TREASURES + 0x1c) >> a & 1;
    const paths = unpack(c, 0x0835eef8 + c.u32(0x0835eecc + 4 * (mapped ? a : 0)));
    const first = c.u16(0x083611d0 + 2 * a), n = c.u8(0x083611e6 + a);
    for (let i = first; i < first + n; i++) {
        const p = 0x08361220 + 8 * i, col = c.u8(p + 4), row = c.u8(p + 5);
        if (!c.u8(p + 3)) continue;
        for (let y = row; y < row + 4; y++) {
            const at = 0x0600c000 + 128 * y + col, half = h8[at + 6];
            if (h8[at + 1] === paths[128 * y + col + 1]) continue; // not drawn
            h8.copyWithin(at, at + 1, at + 5);
            h8[at + 4] = paths[128 * y + col + 4];
            h8[at + 5] = half >= 1 && half <= 12 ? half - 1 : paths[128 * y + col + 5];
        }
    }
}
function rooms(c, a) {
    const first = c.u16(0x083611d0 + 2 * a), n = c.u8(0x083611e6 + a), out = [];
    for (let i = first; i < first + n; i++) out.push(c.u16(0x08361220 + 8 * i));
    return out;
}

(async () => {
    const c = await Core.open(), boss = new Set();
    for (let a = 0; a < 10; a++) boss.add(c.u16(0x08d61ae4 + 6 * a + 2)); // the pause map does not open there
    const list = doors(c).filter((d) => !boss.has(d[0])), by = (a) => list.filter((d) => area(c, d[0]) === a);
    const pick = (l) => l[rnd(l.length)];
    let n = 0;
    await state(n++, {}); // a new game
    for (let a = 1; a <= 9; a++) {
        const near = by(a);
        await state(n++, { rooms: [pick(near), pick(near), pick(list.filter((d) => area(c, d[0]) >= 1 && area(c, d[0]) <= 9)), pick(near)],
            seen: 40 + rnd(60), maps: a % 3 ? 0x3ff : (1 << a) | rnd(0x400), shards: rnd(256), dress: true });
    }
    await state(n++, { rooms: [pick(by(1)), pick(by(4)), pick(by(4)), pick(by(9))], seen: 25, maps: 0 }); // no maps at all
    await state(n++, { rooms: [0, 1, 2, 3].map(() => pick(by(10))), seen: 60, maps: 0x1ff });
    await state(n++, { rooms: [0, 1, 2, 3].map(() => pick(by(11))), seen: 90, maps: 0x3ff, pause: false }); // Dimension Mirror
})();
