// The goal game in the wide picture, from boarding the goal star to the room after it. While the Kirbys fly, the game shows
// the same part of the room again and again, and only as much of it as the original view needs.
//   node wide_goal.js [players ...]     default: 1 2 3 4, one of the three rooms and another player's view each time
// It fails if a row of the room's tiles changes while it passes through the picture, if one is empty, if the flight jerks, if a
// console that rolls back all the time has another picture or state than one that does not, or if drawing changes the game.
// Needs the build of port/ppu/test/wide.mk or screens.mk (WIDE_BUILD).
'use strict';
const { Wide, players, differs } = require('../../ppu/test/wide.js');
const { tasks, fn } = require('./core.js');
const { placed } = require('./wide_follow.js');
const KIRBY = 0x02020EE0, SIZE = 0x1A8, LEVEL = 0x02023530, LEVEL_SIZE = 0x668, GOAL_STAR = 0x85, NO_VIDEO = 1;
const ROWS = 31, COLS = 51, LINE = 52, ROUND = 320, DEPTH = 8, RIDING = 90, LOOP = 0x28000;
const kirby = (i, o) => KIRBY + i * SIZE + o;

// Everybody onto the goal star, by writing the places of the Kirbys; the same in each of the consoles.
function board(all, n, room) {
    const none = [0, 0, 0, 0], cpu = 15 & ~((1 << n) - 1), c = all[0];
    const each = (f) => all.forEach(f), frame = () => each((x) => x.frame(none, cpu, NO_VIDEO));
    for (let i = 0; i < 120; i++) frame();
    const d = placed(c, GOAL_STAR).find((d) => d[0] === room);
    for (let i = 0; i < n; i++) each((x) => x.m._NodeWarp(i, ...d));
    for (let f = 0; f < 900; f++) {
        const star = tasks(c).find((t) => fn(t.main) === 'ObjectMain' && c.u8(t.p + 0x82) === GOAL_STAR);
        if (star && f > 100 && f % 4 === 0) for (let i = 0; i < n; i++) if (c.u16(kirby(i, 0xD4)) < RIDING && c.u16(kirby(i, 0x60)) === room)
            for (const o of [0x40, 0x44]) { const v = c.u32(star.p + o); each((x) => { x.m.HEAPU32[kirby(i, o) >> 2] = v; }); }
        frame();
        if ([...Array(n).keys()].every((i) => c.u16(kirby(i, 0xD4)) >= RIDING)) return true;
    }
    return false;
}
const image = (c) => { const p = c.picture(); return { p, bytes: Buffer.from(c.m.HEAPU8.buffer, p.pixels, p.stride * p.height * 2) }; };

async function ride(n, me, room) {
    // One that draws, one that also rolls back, one without the wide view.
    const all = [await Wide.open(1), await Wide.open(1), await Wide.open(1)], [c, back, blind] = all, mask = (1 << n) - 1, cpu = 15 & ~mask;
    all.forEach((x) => x.start(mask, me, 3 + n));
    blind.m._WideTestSet(0);
    if (!board(all, n, room)) return ['nobody got onto the star'];
    const level = LEVEL + me * LEVEL_SIZE, bg = level + 0x100, wrong = players(n + 50), size = c.m._KatamStateSize();
    const ring = Array.from({ length: DEPTH }, () => back.save()), a = c.save(), b = back.save(), d = blind.save(), keys = [];
    const seen = new Map(), bad = new Map(), note = (what, text) => { const e = bad.get(what); if (e) e.n++; else bad.set(what, { n: 1, text }); };
    let top = null, looping = false, doubles = 0, way = 0, flying = 0, landed = 0, wide = 0;
    for (let f = 0; f < 2400 && landed < 60; f++) {
        keys[f] = [0, 1, 2, 3].map((i) => i < n && f > 60 && (f + i * 7) % 90 < 5 ? 1 : i < n && f % 200 > 150 ? [0x10, 0x20][Math.floor(f / 200) & 1] : 0);
        // The second one goes on with guesses, finds out that they were wrong, and plays the last frames again.
        back.save(ring[f % DEPTH]);
        const far = Math.min(f, DEPTH - 1);
        back.frame(wrong(), cpu, 0);
        back.load(ring[(f - far) % DEPTH]);
        for (let g = f - far; g < f; g++) { back.save(ring[g % DEPTH]); back.frame(keys[g], cpu, NO_VIDEO); }
        back.save(ring[f % DEPTH]);
        for (const x of all) x.frame(keys[f], cpu, 0);
        c.save(a); back.save(b); blind.save(d);
        const state = (x, p) => Buffer.from(x.m.HEAPU8.buffer, p, size);
        if (differs(state(c, a), state(back, b)) >= 0) note('state', `the state after a rollback differs in frame ${f}`);
        if (!state(c, a).equals(state(blind, d))) note('drawing', `the wide view changes the game in frame ${f}`);
        const x = image(c), y = image(back);
        if (x.p.width !== 400) { note('small', `no wide picture in frame ${f}: ${x.p.reason}`); continue; }
        wide++;
        if (x.p.left !== y.p.left || x.p.top !== y.p.top || !x.bytes.equals(y.bytes)) note('rollback', `the picture after a rollback differs in frame ${f}`);
        if (c.room() !== room) { landed++; continue; }
        // The rows of the room as the picture has them, counted along the whole flight.
        if (c.u32(level + 0x1EC) !== 3) { top = null; continue; }
        const now = c.u16(bg + 0x32) - x.p.top, cells = c.m._WideTestRoomCells(), h8 = c.m.HEAPU8, end = cells + ROWS * LINE * 2;
        looping = c.u32(level + 0x10) === LOOP;
        if (top !== null) {
            const by = ((top - now) % ROUND + ROUND) % ROUND;
            // The game itself takes a double step once, where the last round begins (warp_star.c, sub_0800D0EC).
            if (by === 20 && now + x.p.top === LOOP >> 8) doubles++;
            else if (by !== 10 && by !== 0) note('jerk', `it moves by ${by} pixels in frame ${f}`);
            way += by;
        }
        top = now;
        flying++;
        for (let row = 0; row < ROWS; row++) {
            const py = row * 8 - h8[end + 2 * ROWS + 1];
            if (py <= -8 || py >= 240) continue;
            const text = Buffer.from(h8.buffer, cells + row * LINE * 2, COLS * 2).toString('hex'), at = (py - way) / 8;
            // Above the finish is the open sky.
            if (looping && (h8[end + row] || h8[end + ROWS + row] !== COLS || /^(0000)+$/.test(text.slice(9 * 4, 41 * 4)))) note('empty', `nothing in the row at line ${py} in frame ${f}`);
            const before = seen.get(at);
            if (before === undefined) seen.set(at, text);
            // The blocks of the finish break when the stars go through them; until then nothing may change.
            else if (before !== text && looping) note('change', `the row at line ${py} changes in sight in frame ${f}`);
        }
    }
    if (doubles > 1) note('doubles', `${doubles} double steps`);
    if (flying < 300) note('flight', `only ${flying} frames of flight`);
    if (landed < 60) note('end', 'nobody left the room');
    console.log(bad.size ? 'FAIL' : 'ok  ', `${n} players, view of ${me + 1}, room ${room}: ${wide} pictures, ${flying} in flight, ${seen.size} rows of tiles`);
    return [...bad.values()].map((e) => `${e.text}${e.n > 1 ? `, ${e.n} times` : ''}`);
}
(async () => {
    const which = process.argv.length > 2 ? process.argv.slice(2).map(Number) : [1, 2, 3, 4];
    let bad = 0;
    for (const n of which) for (const text of await ride(n, n - 1, 980 + n % 3)) { bad++; console.log('      ' + text); }
    console.log(bad ? 'FAIL' : 'ok', `goal game: ${bad} faults`);
    process.exit(bad ? 1 : 0);
})();
