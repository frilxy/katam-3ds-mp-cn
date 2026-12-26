// The last fight with Dark Mind in room 918 gives the local view a picture of its own, also after the pause menu.
// Whether an ability holds the borders of the level still is part of the same byte, but the same for all.
//   node bounds.js [seed]        RECORD=<file> keeps the second case for four.js and for the console
'use strict';
const { Core, players, tasks, fn } = require('./core.js');
const Recorder = require('./reference/recorder.js');
const seed = +(process.argv[2] || 1), KIRBY = 0x02020EE0, SIZE = 0x1A8, ROOM = 0x60, HP = 0x100, LEVEL = 0x02023530, NEXT = 0x668, HELD = 8, PLACE = [918, 6, 8];
(async () => {
    let bad = 0;
    for (const when of ['before the room', 'before the menu']) {
        const c = [], next = players(seed);
        for (let s = 0; s < 4; s++) { const x = await Core.open(); x.start(15, s, seed); c.push(x); }
        const tape = process.env.RECORD && when === 'before the menu' ? new Recorder(c[0]) : null;
        const poke = (x, a, v) => { x.m.HEAPU8[a] = v; if (tape && x === c[0]) tape.wrote(a, 1); };
        let first = 0, menus = 0, open = false, lost = 0;
        for (let f = 1; f < 1600; f++) {
            const t = f % 400, there = c[0].u16(KIRBY + ROOM) === PLACE[0], k = f > 700 ? [t < 4 || t > 200 && t < 204 ? 8 : 0, 0, 0, 0] : next().map((v) => v & ~12);
            if (tape) tape.next();
            for (const x of c) {
                for (let i = 0; i < 4; i++) poke(x, KIRBY + i * SIZE + HP, 6);
                if (f % 60 === 1 && f > 60 && !there) for (let i = 0; i < 4; i++) x.m._NodeWarp(i, ...PLACE);
                if (f === (when === 'before the room' ? 61 : 720)) for (let i = 0; i < 4; i++) poke(x, LEVEL + i * NEXT + 8, x.u8(LEVEL + i * NEXT + 8) | HELD);
                if (tape && x === c[0]) tape.before();
                x.frame(k, 0, 1);
                if (tape && x === c[0]) tape.frame(k);
            }
            const now = tasks(c[0]).some((e) => fn(e.main) === 'PauseMenuMain');
            if (now && !open) menus++;
            open = now;
            const held = c.map((x) => [0, 1, 2, 3].map((i) => x.u8(LEVEL + i * NEXT + 8) & HELD).join());
            if (held.some((v) => v !== held[0]) || new Set(c.map((x) => x.hash().total)).size > 1) { first = first || f; lost++; }
        }
        if (tape) tape.close(process.env.RECORD, seed, 15);
        const room = c[0].u16(KIRBY + ROOM), fail = lost || room !== PLACE[0] || !menus;
        bad += fail ? 1 : 0;
        console.log(fail ? 'FAIL' : 'ok', 'held', when + ': room', room + ',', menus, 'menus, views differ in', lost, 'frames' + (first ? ' from ' + first : ''));
    }
    process.exit(bad ? 1 : 0);
})();
