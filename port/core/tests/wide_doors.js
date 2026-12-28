// Mirror doors beside a part of a room where a fight locks the camera and the players.
//   node wide_doors.js [room ...]     default: every room where the wide picture reaches such a door
//   SHOT=folder: also writes pictures: during the fight, and each frame of the sparkle
// For each: the Kirbys get into the lock, stay there for a while, and then the game is told that the fight is over. It fails if
//   shown     a door is drawn that is outside the lock and outside the original view for more than one frame
//   missing   any other door is not drawn, or the shine of one
//   sparkle   a door comes or goes in the picture without the original's sparkle: seven frames, 16 pixels above it
//   lock      the lock never starts or never ends
// ROLL=1: every third frame is played after a rollback. SEEN=1 is the test of this test: it expects the
// doors to be drawn all the time. Needs the build of port/ppu/test/screens.mk (WIDE_BUILD).
'use strict';
const path = require('path');
const { Wide } = require('../../ppu/test/wide.js');
const { tasks, fn } = require('./core.js');
const { Follow } = require('./wide_follow.js');
const LISTS = 0x08d637ac, PROPS = 0x089331ac, LEVEL = 0x02023530, KIRBY = 0x02020EE0, SIZE = 0x1A8, SLOTS = 0x02023388;
const DOOR = 0x6F, LOCK = 0x77, SPARKLE = 7, NO_VIDEO = 1, SIDE = 160, ABOVE = 80;
const EMPTY = 102; // has a lock but no fight, and so the original takes the lock away at once
const inRom = (a) => a >= 0x08000000 && a < 0x09000000, s32 = (c, a) => c.u32(a) | 0;

function objects(c, room) {
    const at = c.u16(PROPS + room * 0x28 + 0x20), a = at < 287 ? c.u32(LISTS + at * 4) >>> 0 : 0, all = [];
    for (let o = inRom(a) ? c.u32(a) >>> 0 : 0, k = 0; inRom(o) && k < 200 && c.u8(o + 1); k++, o += c.u8(o + 1))
        all.push({ slot: c.u8(o + 4), x: c.u16(o + 6), y: c.u16(o + 8), type: c.u8(o + 12), kind: c.u8(o + 14), u12: c.u16(o + 18), u14: c.u16(o + 20), flags: c.u16(o + 34) });
    return all;
}
function locks(c) {
    const out = [];
    for (let room = 0; room < 983; room++) {
        const all = objects(c, room);
        for (const l of all.filter((o) => o.type === LOCK)) {
            const p = l.flags & 4 ? 8 : 0, x0 = (l.u14 >> 8) * 16 + p, y0 = (l.u14 & 255) * 16 + p, box = [x0, y0, x0 + (l.u12 >> 8) * 16, y0 + (l.u12 & 255) * 16];
            if (l.kind & 1) throw Error('a lock that moves, in room ' + room);
            if (room === EMPTY) continue;
            const near = all.filter((d) => d.type === DOOR && !within(d.x, d.y + 8, box) && d.x + 16 > box[0] - SIDE && d.x - 16 < box[2] + SIDE && d.y + 16 > box[1] - ABOVE && d.y - 32 < box[3] + ABOVE);
            if (near.length) out.push({ room, slot: l.slot, box, near });
        }
    }
    return out;
}
const within = (x, y, b) => x + 16 > b[0] && x - 16 < b[2] && y + 8 > b[1] && y - 40 < b[3];

function warp(c, room, x, y) {
    for (let t = 0; t < 1500 && c.room() !== room; t++) {
        if (t % 200 === 0) c.m._NodeWarp(0, room, x >> 4, y >> 4);
        c.frame([0, 0, 0, 0], 14, NO_VIDEO);
    }
    for (let i = 0; i < 60; i++) c.frame([0, 0, 0, 0], 14, NO_VIDEO);
}

async function one(l, shot, beside) {
    let c, F;
    const none = [0, 0, 0, 0], bad = { shown: 0, missing: 0, sparkle: 0 }, text = [], doors = new Map(), bounds = () => [0xA0, 0xA4, 0xA8, 0xAC].map((o) => s32(c, LEVEL + o) >> 8);
    const locked = () => bounds().join() === l.box.join();
    let f = 0, held = 0, came = 0, went = 0;
    const say = (what, t) => { if (!bad[what]++) text.push(`${what}: ${t}, frame ${f}`); };
    const step = () => {
        for (let i = 0; i < 4; i++) c.m.HEAPU8[KIRBY + i * SIZE + 0x100] = 6;
        if (process.env.ROLL && f % 3 === 0) { // some frames ahead with a wrong guess, and back
            const s = c.kept = c.save(c.kept);
            for (let i = 0; i < 6; i++) c.frame([0x10, 0, 0, 0], 14, NO_VIDEO);
            c.load(s);
        }
        c.frame(none, 14, 0); f++;
        const list = c.m._WideTestDrawn(F.info) >> 2, n = c.m.HEAP32[F.info >> 2], drawn = new Map(), sparks = [], P = c.picture(), view = [1, 2].map((k) => c.m.HEAP32[(F.info >> 2) + k]);
        for (let i = 0; i < n; i++) { const at = c.m.HEAPU32[list + i * 3], xy = [c.m.HEAP32[list + i * 3 + 1], c.m.HEAP32[list + i * 3 + 2]]; if (at) drawn.set(at, xy); else sparks.push(xy); }
        for (const t of tasks(c).filter((t) => fn(t.main) === 'ObjectMain' && c.u8(t.p + 0x82) === DOOR && c.u16(t.p + 0x60) === c.room() && !(c.u32(t.p + 8) & 0x400))) {
            const x = s32(c, t.p + 0x40) >> 8, y = s32(c, t.p + 0x44) >> 8, cam = [view[0] + P.left, view[1] + P.top], old = doors.get(t.p);
            const seen = within(x, y, [cam[0], cam[1], cam[0] + 240, cam[1] + 160]), out = !process.env.SEEN && !within(x, y, bounds()) && !(seen && !(old && !old.drawn));
            if (!within(x, y, [view[0], view[1], view[0] + 400, view[1] + 240])) { doors.delete(t.p); continue; } // not in the picture
            const is = drawn.has(t.p + 0x10), shine = c.u32(t.p + 0xB4) >>> 0;
            if (is && out && old && old.out) say('shown', `the door at ${x},${y}`);
            if (!is && !out) say('missing', `the door at ${x},${y}`);
            if (shine && !(c.u16(shine + 6) & 0x400) && drawn.has(shine + 0xC) !== is) say('missing', `the door at ${x},${y} without its shine`);
            const now = { drawn: is, out, since: old ? old.since : -99, age: old ? old.age + 1 : 0 };
            if (old && old.drawn !== is) { now.since = f; now.age = SPARKLE; if (is) came++; else went++; }
            const due = f - now.since < SPARKLE, has = drawn.get(t.p + 0x10) || [x - view[0], y - view[1]], got = sparks.filter((s) => Math.abs(s[0] - has[0]) <= 4 && Math.abs(s[1] - has[1] + 16) <= 4).length;
            if (got !== +due && now.age >= SPARKLE) say('sparkle', `the door at ${x},${y}: ${got} in frame ${f - now.since} after it ${is ? 'came' : 'went'}`);
            if (shot && now.since >= 0 && f - now.since < SPARKLE + 2) c.write(path.join(shot, `r${l.room}-${is ? 'comes' : 'goes'}-${f - now.since}.ppm`), P.pixels, P.width, P.height, P.stride);
            doors.set(t.p, now);
        }
        if (shot && held === 150) c.write(path.join(shot, `r${l.room}-fight.ppm`), P.pixels, P.width, P.height, P.stride);
    };
    // Where he has to stand differs, so some places are tried.
    for (const [px, py] of [[0.5, 0.5], [0.5, 0.95], [0.3, 0.95], [0.7, 0.95], [0.3, 0.6], [0.7, 0.6], [0.5, 0.8], [0.2, 0.3], [0.8, 0.3], [0.5, 0.2]]) {
        c = await Wide.open(1);
        F = new Follow(c, new Map());
        c.start(1, 0, 3);
        for (let i = 0; i < 120; i++) c.frame(none, 14, NO_VIDEO);
        const at = [l.box[0] + (l.box[2] - l.box[0]) * px, l.box[1] + (l.box[3] - l.box[1]) * py];
        if (beside) { // from the door into the lock, as a player who comes in there
            warp(c, l.room, l.near[0].x, l.near[0].y);
            doors.clear();
            for (let i = 0; i < 60; i++) step();
            for (let i = 0; i < 400 && !locked(); i++) { // the camera follows
                for (const k of [0, 1]) {
                    const a = KIRBY + 0x40 + 4 * k >> 2, d = (at[k] << 8) - (c.m.HEAPU32[a] | 0);
                    c.m.HEAPU32[a] += i < 300 ? Math.sign(d) * Math.min(Math.abs(d), 0x200) : d; // a wall may be in the way
                }
                step();
            }
        } else warp(c, l.room, ...at);
        if (!beside) doors.clear();
        for (let i = 0; i < 200 && !locked(); i++) step();
        if (locked()) break;
    }
    if (!locked()) return { bad: { lock: 1 }, text: [`lock: does not start, limits ${bounds()}`], came, went };
    for (; held < 400 && locked(); held++) step();
    const slot = SLOTS + c.u8(LEVEL + 0x65E) * 64 + l.slot * 4;
    c.m.HEAPU32[slot >> 2] = 1;
    for (let i = 0; i < 200; i++) step();
    if (locked()) { bad.lock = 1; text.push('lock: does not end'); }
    return { bad, text, came, went, held };
}

(async () => {
    const want = process.argv.slice(2).map(Number), all = locks(await Wide.open(1)), use = want.length ? all.filter((l) => want.includes(l.room)) : all;
    let wrong = 0, came = 0, went = 0;
    for (const l of use) for (const beside of [false, true]) {
        const r = await one(l, process.env.SHOT, beside), n = Object.values(r.bad).reduce((a, b) => a + b, 0);
        wrong += n; came += r.came;
        went += r.went;
        console.log(`${n ? 'BAD ' : 'ok  '} room ${l.room} ${beside ? 'from the door into ' : ''}${l.box.join()}: ${l.near.map((d) => d.x + ',' + d.y).join(' ')}; locked ${r.held} frames, doors went ${r.went}, came ${r.came}${r.text.length ? '; ' + r.text.join('; ') : ''}`);
    }
    if (!came || !want.length && !went) wrong++;
    console.log(wrong ? 'FAIL' : 'ok', `${use.length} locks with a door beside them, doors went ${went} times and came back ${came} times, ${wrong} faults`);
    process.exitCode = wrong ? 1 : 0;
})();
