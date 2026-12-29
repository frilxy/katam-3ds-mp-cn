// What stands or flies over the ground around a small room is drawn like over the room's own tiles: whole, and in front of
// the ground or behind it by its priority.
//   node wide_front.js rooms [ROOM,...]       a flight across every room that is smaller than the picture (or these rooms, from all their doors)
//   node wide_front.js abilities [part parts] every ability at both ends of the rooms with walls in around_walls.js
//   node wide_front.js tour FILE              a recorded session (port/ctr/test/tour.js), seen by each of two players
// Every picture is checked twice: the sprites of the scene must be the ones that there are without any ground around the
// room, and over the ground their pixels must show as the GBA would show them (WideTestFront in wide_node.c).
'use strict';
const fs = require('fs');
const { Wide, doors } = require('./wide.js');
const K = 0x02020EE0, L = 0x02023530, NONE = [0, 0, 0, 0], B = 2, A = 1, RIGHT = 0x10, LEFT = 0x20, UP = 0x40, DOWN = 0x80;
const NAMES = ['none', 'Fire', 'Ice', 'Burning', 'Wheel', 'Parasol', 'Cutter', 'Beam', 'Stone', 'Bomb', 'Throw', 'Sleep', 'Cook', 'Laser', 'UFO', 'Spark',
    'Tornado', 'Hammer', 'Sword', 'Cupid', 'Fighter', 'Magic', 'Smash', 'Mini', 'Crash', 'Missile', 'Master'];
const [mode = 'rooms', ...args] = process.argv.slice(2);
const total = { frames: 0, over: 0, front: 0, behind: 0, wrong: 0, notWhole: 0 }, bad = [], rooms = new Set();

const SPRITE = 20; // sizeof(PpuWideSprite)

class Watch {
    constructor(c) {
        this.c = c;
        this.info = c.m._malloc(16);
        this.size = c.m._WideTestSceneSize() - 0x6000; // the arena is at the end
        this.at = this.size - 4 - 256 * SPRITE - 4;        // sprites, sprite[256], arena_used
    }
    sprites() {
        const p = c8(this.c, this.c.m._WideTestScene() + this.at, this.size - this.at);
        const n = p.readUInt32LE(0);
        if (n > 256) throw Error(`${n} sprites: PpuWideSprite is not ${SPRITE} bytes long`);
        return Buffer.from(p.subarray(0, 4 + SPRITE * n));
    }
    look(what) {
        const { c, info } = this, m = c.m;
        if (!m._WideTestIsRoom() || !m._WideTestPieces()) return 0;
        total.frames++;
        const wrong = m._WideTestFront(info), [front, behind, where, over] = m.HEAP32.subarray(info >> 2, (info >> 2) + 4);
        if (wrong > 0 && total.wrong++ < 10) bad.push(`${what}: ${wrong} pixels, first at ${where & 0xffff} ${where >> 16}`);
        m._WideTestNoCover(1); // enemies inside the ground: wide_cover.js
        m._WideTestRedraw();
        const now = this.sprites();
        m._WideTestNoPieces(1);
        m._WideTestRedraw();
        const alone = this.sprites();
        m._WideTestNoPieces(0);
        m._WideTestNoCover(0);
        if (!now.equals(alone) && total.notWhole++ < 10) bad.push(`${what}: the sprites are others than without the ground`);
        if (!over) return 0;
        total.over++;
        total.front += front;
        total.behind += behind;
        if (front) rooms.add(c.room());
        return front;
    }
}
const c8 = (c, at, n) => Buffer.from(c.m.HEAPU8.buffer, at, n);
const go = (c, d) => {
    for (let t = 0; c.room() !== d[0] && !c.m._NodeWarp(0, ...d) && t < 600; t++) c.frame(NONE, 0, 0);
    for (let t = 0; c.room() !== d[0] && t < 300; t++) c.frame(NONE, 0, 0);
    return c.room() === d[0];
};
// Not after the end: he would come to it again in every frame, until there are no tasks left.
const heal = (c) => { if (c.m.HEAPU8[K + 0x100] << 24 > 0) c.m.HEAPU8[K + 0x100] = 6; };
const put = (c, x, y) => { c.m.HEAP32[K + 0x40 >> 2] = x * 256; c.m.HEAP32[K + 0x44 >> 2] = y * 256; };

async function flight(only) {
    const c = await Wide.open(1), w8 = new Watch(c), way = new Map();
    for (const d of doors(c)) way.set(d[0], [...(way.get(d[0]) || []), d]);
    for (const r of only || []) if (!way.has(r)) way.set(r, [[r, 8, 5]]);
    c.start(1, 0, 1);
    for (let i = 0; i < 60; i++) c.frame(NONE, 0, 0);
    const start = c.save();
    for (const room of only || way.keys()) for (const d of way.get(room).slice(0, only ? 4 : 1)) {
        c.load(start);
        if (!go(c, d)) continue;
        const w = c.u16(L + 0xBC), h = c.u16(L + 0xBE);
        for (let f = 0; f < 900; f++) {
            if (f >= 60 && f < 700) { // across the room and down
                heal(c);
                put(c, 24 + (w - 48) * (0.5 - 0.5 * Math.cos(f / 70)), 24 + (h - 64) * (f - 60) / 640);
            }
            c.frame(f % 50 < 4 ? [A, 0, 0, 0] : f % 50 === 20 ? [B, 0, 0, 0] : NONE, 0, 0);
            if (c.room() !== room || f === 2 && !c.m._WideTestPieces()) break;
            w8.look(`room ${room} frame ${f}`);
        }
    }
}

async function abilities(part, parts) {
    const c = await Wide.open(1), w8 = new Watch(c), way = new Map(), list = Object.keys(require('./around_walls.js').walls).map(Number);
    for (const d of doors(c)) if (!way.has(d[0])) way.set(d[0], d);
    c.start(1, 0, 1);
    for (let i = 0; i < 60; i++) c.frame(NONE, 0, 0);
    const start = c.save(), used = [];
    // The objects that live in the room of this player.
    const objects = () => { const o = []; for (let n = c.u32(L + 0x1F0), i = 0; n && i < 100; n = c.u32(n), i++) { const p = c.u32(n + 8) - 0x56; if (c.u8(p) === 1) o.push(p); } return o; };
    const statue = (p) => c.u8(p + 0x82) >= 0x92 && c.u8(p + 0x82) <= 0x95;
    let from = null;
    for (const d of way.values()) { // the first room with a statue
        c.load(start);
        if (!go(c, d)) continue;
        for (let i = 0; i < 40; i++) c.frame(NONE, 0, 0);
        if (c.room() === d[0] && objects().some(statue)) { from = c.save(); break; }
    }
    const open = (x, y) => !(c.u32(0x082D88B8 + 4 * c.u8(0x02024ED0 + 1950 * c.u8(L + 0x65E) + (y * (c.u16(L + 0xBC) >> 4) + x))) & 0x200);
    const plans = [(f) => f % 60 < 45 ? B : 0, (f) => f % 12 < 3 ? B : 0, (f, out) => out | (f % 40 < 20 ? B : 0), (f) => (f % 40 < 8 ? A : 0) | (f % 40 > 14 && f % 40 < 34 ? B : 0),
        (f) => (f % 50 < 30 ? UP : 0) | (f % 50 > 6 && f % 50 < 12 ? B : 0), (f) => (f % 50 < 30 ? DOWN : 0) | (f % 50 > 6 && f % 50 < 12 ? B : 0)];
    for (let ability = 1; ability <= 26; ability++) {
        if (ability % parts !== part) continue;
        c.load(from);
        const s = objects().find(statue);
        for (let f = 0; f < 600 && c.u8(K + 0x103) !== ability; f++) {
            heal(c);
            if (f % 4 === 0 && f < 200) { put(c, c.u32(s + 0x40) / 256, c.u32(s + 0x44) / 256); c.m.HEAPU8[s + 0x84] = ability; }
            c.frame(NONE, 0, 0);
        }
        if (c.u8(K + 0x103) !== ability) { bad.push(`${NAMES[ability]}: not given`); continue; }
        for (let i = 0; i < 120; i++) c.frame(NONE, 0, 0);
        const has = c.save(), front = { pictures: 0, rooms: new Set() }, before = total.notWhole;
        for (const room of list) {
            c.load(has);
            if (!way.has(room) || !go(c, way.get(room))) continue;
            for (let i = 0; i < 50; i++) c.frame(NONE, 0, 0);
            if (c.room() !== room) continue;
            const there = c.save(), w = c.u16(L + 0xBC) >> 4, h = c.u16(L + 0xBE) >> 4;
            for (const right of [0, 1]) {
                const x = right ? w - 1 : 0, rows = [];
                for (let y = 1; y < h - 3; y++) if (open(x, y) && !open(x, y + 1)) rows.push(y); // a floor
                if (!rows.length) for (let y = 2; y < h - 3; y++) if (open(x, y)) { rows.push(y); break; }
                if (rows.length) plans.forEach((plan, n) => {
                    const y = rows[n % rows.length], out = right ? RIGHT : LEFT;
                    c.load(there);
                    put(c, x * 16 + 8, y * 16 + 8);
                    for (let f = 0; f < 110; f++) {
                        heal(c);
                        c.frame([f < 6 ? out : plan(f - 6, out), 0, 0, 0], 0, 0);
                        if (c.room() !== room) break;
                        if (f & 1 && w8.look(`${NAMES[ability]} in room ${room}, ${right ? 'right' : 'left'} end, row ${y}, plan ${n} frame ${f}`)) { front.pictures++; front.rooms.add(room); }
                    }
                });
            }
            c.m._free(there);
        }
        c.m._free(has);
        used.push(`${NAMES[ability]} ${front.pictures} in ${front.rooms.size}${total.notWhole > before ? `, ${total.notWhole - before} not whole` : ''}`);
        if (!front.pictures) bad.push(`${NAMES[ability]}: never over the ground`);
    }
    console.log('pictures with something in front of the ground, in how many rooms:', used.join(', '));
}

async function tour(name) {
    const file = fs.readFileSync(name), SIZE = 172;
    if (file.toString('latin1', 0, 4) !== 'TOU2') throw new Error('not a recorded session');
    for (const me of [0, 1]) {
        const c = await Wide.open(1), w8 = new Watch(c);
        c.start(file.readUInt32LE(12), me, file.readUInt32LE(8));
        for (let f = 0; f < file.readUInt32LE(4); f++) {
            const at = 16 + f * SIZE, k = [0, 1, 2, 3].map((i) => file.readUInt16LE(at + i * 2));
            for (let i = 0; i < 4; i++)
                if (file.readUInt16LE(at + 12 + i * 4) !== 0xffff) c.m._NodeWarp(i, file.readUInt16LE(at + 12 + i * 4), file[at + 14 + i * 4], file[at + 15 + i * 4]);
            for (let i = 0; i < 12 && file.readUInt32LE(at + 76 + i * 8); i++) c.m.HEAPU32[file.readUInt32LE(at + 76 + i * 8) >> 2] = file.readUInt32LE(at + 80 + i * 8);
            c.frame(k, file[at + 8], 0);
            w8.look(`player ${me} room ${c.room()} frame ${f}`);
        }
    }
}

(async () => {
    if (mode === 'rooms') await flight(args[0] && args[0].split(',').map(Number));
    else if (mode === 'abilities') await abilities(+args[0] || 0, +args[1] || 1);
    else if (mode === 'tour') await tour(args[0]);
    else throw new Error('rooms, abilities or tour');
    if (!total.front) bad.push('nothing was ever in front of the ground');
    if (bad.length) console.log(bad.join('\n'));
    console.log(bad.length ? 'FAIL' : 'ok', `front: ${mode}, ${total.frames} pictures, ${total.over} with sprites over the ground in ${rooms.size} rooms, ${total.front} pixels in front, `
        + `${total.behind} behind by priority, ${total.wrong} wrong, ${total.notWhole} not whole`);
    process.exit(bad.length ? 1 : 0);
})();
