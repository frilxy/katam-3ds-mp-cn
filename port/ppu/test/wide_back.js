// The wide picture of a console that goes back 1 to 12 frames in every frame, against one that never does.
//   node wide_back.js [seed] [frames] [players] [recording]
// Before it goes back it plays on with wrong guesses, some of them drawn, among them presses that open or close
// the menu. States are kept in every third frame, replayed frames are not drawn: as in online play. The play has
// doors, deaths, the menu and its map in it; a recording (port/ctr/test/tour.js) can add anything else.
// What only the drawing remembers is in no state, so this finds what it remembers from a guess.
//   FORGET=1  after going back, the sprites kept for a fade to the menu are gone: must fail
//   PAUSE=0   without the menu
'use strict';
const fs = require('fs');
const { Wide, doors } = require('./wide.js');
const [seed = 1, count = 3000, players = 1] = process.argv.slice(2, 5).map(Number), file = process.argv[5];
const KIRBY = 0x02020EE0, HEALTH = 0x100, NO_VIDEO = 1, REPLAY = 2, DEPTH = 12, EVERY = 3;
const A = 1, B = 2, SELECT = 4, START = 8, RIGHT = 0x10, LEFT = 0x20, UP = 0x40, DOWN = 0x80;

let state = seed * 7919 + 1;
const rnd = (n) => { state = Math.imul(state, 1103515245) + 12345 >>> 0; return (state >>> 16) % n; };

// The buttons of a frame and what is changed from outside before it.
function recorded(data) {
    return (f) => {
        const at = 16 + f * 172, e = { keys: [0, 1, 2, 3].map((i) => data.readUInt16LE(at + i * 2)), cpu: data[at + 8], warp: [], set: [] };
        for (let i = 0; i < 4; i++) {
            const w = at + 12 + i * 4, room = data.readUInt16LE(w);
            if (room !== 0xffff) e.warp.push([i, room, data[w + 2], data[w + 3]]);
        }
        for (let i = 0; i < 12; i++) {
            const to = data.readUInt32LE(at + 76 + i * 8);
            if (!to) break;
            if (to >= 0x02020000 && to >>> 24 !== 3) e.set.push([to, data.readUInt32LE(at + 80 + i * 8)]);
        }
        return e;
    };
}
function invented(list) {
    const held = [0, 0, 0, 0], ways = [0, RIGHT, LEFT, UP, DOWN, RIGHT | A, LEFT | A, A, B, RIGHT | B];
    const mostly = () => rnd(3) ? 0 : rnd(players); // the one in the picture
    return (f) => {
        const e = { keys: held, cpu: 0, warp: [], set: [], dies: -1 };
        for (let i = 0; i < 4; i++) if (rnd(12) === 0) held[i] = i < players ? ways[rnd(ways.length)] : 0;
        e.keys = held.slice();
        if (f % 300 === 200) e.warp.push([mostly(), ...list[rnd(list.length)]]);
        if (f % 600 === 270) e.dies = mostly();
        return e;
    };
}
function menu(e, f, all) { // open and closed again, sometimes with the map
    const round = Math.floor(f / 300), at = f % 300, close = 90 + round % 40, who = all > 1 ? round % 4 : 0;
    if (!round || round % 2 === 0 && !file) return;
    if (at < 2 || at >= close && at < close + 2) e.keys[who] |= START;
    if (round % 3 === 1 && at >= 60 && at < 62) e.keys[who] |= SELECT;
}
function play(c, e, keys, flags) {
    for (const w of e.warp) c.m._NodeWarp(...w);
    for (const [at, v] of e.set) c.m.HEAPU32[at >> 2] = v;
    if (e.dies >= 0) c.m.HEAPU8[KIRBY + e.dies * 0x1A8 + HEALTH] = 0;
    c.frame(keys, e.cpu, flags);
}

(async () => {
    const back = await Wide.open(1), straight = await Wide.open(1), both = [back, straight];
    const data = file && fs.readFileSync(file), mask = data ? data.readUInt32LE(12) : (1 << players) - 1;
    const frames = data ? Math.min(count, data.readUInt32LE(4)) : count;
    for (const c of both) { c.start(mask, 0, data ? data.readUInt32LE(8) : seed); c.info = c.m._malloc(16); }
    const next = data ? recorded(data) : invented(doors(straight)), size = back.m._KatamStateSize(), events = [];
    const ring = Array.from({ length: DEPTH / EVERY + 2 }, () => ({ at: back.save(), f: -1 })), last = both.map((c) => c.save());
    const keep = (f) => { const s = ring[f / EVERY % ring.length]; if (s.f !== f) { back.save(s.at); s.f = f; } };
    const kept = (c) => { c.m._WideTestNoteList(c.info); return c.u32(c.info + 8); };
    const flash = (c) => c.m._WideTestIsRoom() && !(c.u16(0x04000000) & 0x800); // the room itself does not show
    const bytes = (c, at, n) => Buffer.from(c.m.HEAPU8.buffer, at, n), bad = [], rooms = new Set();
    const n = { replayed: 0, frozen: 0, ended: 0, flash: 0, bad: 0 };
    let was = 0;
    for (let f = 0; f < frames; f++) {
        const e = events[f] = next(f), to = f - 1 - rnd(DEPTH);
        // One that still comes out of a door cannot be hurt, and the game does not expect it to die there.
        if (e.dies >= 0 && straight.u8(KIRBY + e.dies * 0x1A8 + 0x62) & 0x10) e.dies = -1;
        if (process.env.PAUSE !== '0') menu(e, f, mask);
        const from = ring.filter((s) => s.f >= 0 && s.f <= to).sort((x, y) => y.f - x.f)[0];
        if (from) {
            const guess = e.keys.map((k) => rnd(3) ? k : k ^ [A, B, START, RIGHT, SELECT][rnd(5)]), press = rnd(4), who = mask > 1 ? rnd(4) : 0;
            for (let i = 0, ahead = rnd(DEPTH + 1); i < ahead; i++) {
                const keys = guess.slice();
                if (press < 2 && (i === 1 || i === 2)) keys[who] |= press ? START : B;
                play(back, { warp: [], set: [], cpu: e.cpu }, keys, i % 3 ? NO_VIDEO : 0);
            }
            if (was && !kept(back)) n.ended++;
            back.load(from.at);
            if (process.env.FORGET) back.m._WideTestForget();
            for (let g = from.f; g < f; g++) {
                if (g % EVERY === 0) keep(g);
                play(back, events[g], events[g].keys, NO_VIDEO | REPLAY);
                n.replayed++;
            }
        }
        if (f % EVERY === 0) keep(f);
        for (const c of both) play(c, e, e.keys, 0);
        was = kept(straight);
        n.frozen += was > 0;
        rooms.add(straight.room());
        const [p, q] = both.map((c) => c.picture()), wrong = [];
        if (p.reason !== q.reason || p.width !== q.width || p.left !== q.left || p.top !== q.top) wrong.push([p, q].map((v) => `${v.reason} ${v.width} at ${v.left},${v.top}`).join(' for '));
        else if (!bytes(back, p.pixels, p.stride * p.height * 2).equals(bytes(straight, q.pixels, q.stride * q.height * 2))) {
            const x = back.m.HEAPU16.subarray(p.pixels >> 1), y = straight.m.HEAPU16.subarray(q.pixels >> 1);
            let pixels = 0;
            for (let i = 0; i < p.stride * p.height; i++) pixels += x[i] !== y[i];
            wrong.push(`${pixels} pixels`);
        }
        if (flash(straight)) { // white all over: the ground that objects go behind is hard to see, so look at it directly
            n.flash++;
            let pixels = 0;
            for (let y = 0; y < 240; y++) for (let x = 0; x < 400; x++) pixels += !!back.m._WideTestWall(x, y) !== !!straight.m._WideTestWall(x, y);
            if (pixels) wrong.push(`ground in a flash, ${pixels} pixels`);
        }
        if (f % 7 === 0) {
            both.forEach((c, i) => c.save(last[i]));
            if (!bytes(back, last[0], size).equals(bytes(straight, last[1], size))) wrong.push('state');
        }
        if (wrong.length && ++n.bad <= 10) bad.push(`  frame ${f}, room ${straight.room()}: ${wrong.join(', ')}`);
    }
    console.log(`${n.bad ? 'FAIL' : 'ok'} back: ${file ? file.split('/').pop() : 'seed ' + seed}, ${frames} frames, ${rooms.size} rooms, ${n.replayed} replayed, `
        + `${n.frozen} frozen for a menu, ${n.ended} times over in a guess only, ${n.flash} in a flash, ${n.bad} wrong`);
    if (bad.length) console.log(bad.join('\n'));
    process.exit(n.bad ? 1 : 0);
})();
