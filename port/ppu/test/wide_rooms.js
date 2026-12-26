// Every room that a door leads to, with the camera in up to nine places.
//   node wide_rooms.js [folder for pictures] [part] [parts]
// Checks in each place: the original view against the classic picture (without background and
// display), the whole room layer against a second implementation, and no doubt of the wide
// view about the frame. Prints the rooms and why they are not wide.
'use strict';
const { Wide, doors } = require('./wide.js');
const [dir, part = 0, parts = 1] = [process.argv[2], ...process.argv.slice(3).map(Number)];
const KIRBY = 0x02020EE0, LEVEL = 0x02023530;

(async () => {
    const c = await Wide.open(1), keys = [0, 0, 0, 0], list = new Map(), count = { places: 0, ok: 0 }, bad = [], not = {};
    const wide = new Set(), full = new Set(), n = () => c.frame(keys, 0, 0);
    let frames = 0, max = 0;
    for (const d of doors(c)) if (!list.has(d[0])) list.set(d[0], d);
    c.start(1, 0, 1);
    for (let i = 0; i < 60; i++) n();
    const start = c.save();
    for (const [room, d] of [...list].filter((x, i) => i % parts === part)) {
        let tries = 0;
        c.load(start);
        c.m.HEAPU8[KIRBY + 0x100] = 6; // health
        while (!c.m._NodeWarp(0, ...d) && tries++ < 600) n();
        for (tries = 0; c.room() !== room && tries < 300; tries++) n();
        if (c.room() !== room) { bad.push(`${room}: not reached`); continue; }
        c.m._WideTestWorld(0);
        for (let i = 0; i < 50; i++) n();
        const w = c.u16(LEVEL + 0xBC), h = c.u16(LEVEL + 0xBE), seen = new Set();
        for (let place = 0; place < 9 && c.room() === room; place++) {
            // The game's own camera follows the Kirby, so put it somewhere and wait.
            const x = 128 + (w - 256) * [0, 1, 2, 0, 1, 2, 0, 1, 2][place] / 2, y = 88 + (h - 208) * Math.floor(place / 3) / 2;
            for (let i = 0; i < 12 && c.room() === room; i++) {
                c.m.HEAPU32[KIRBY + 0x40 >> 2] = x * 256;
                c.m.HEAPU32[KIRBY + 0x44 >> 2] = y * 256;
                c.m.HEAPU8[KIRBY + 0x100] = 6;
                c.m._WideTestWorld(i >= 6 && i % 2 ? 1 : 0);
                n();
                const p = c.picture();
                frames++;
                if (p.reason !== 'ok') { not[p.reason] = not[p.reason] || new Set(); not[p.reason].add(room); continue; }
                const r = c.m._WideTestRoom();
                if (r > 0) bad.push(`${room} place ${place}: room layer, ${r} pixels`);
                if (i >= 6 && i % 2) { const v = c.compare(); if (v.n) bad.push(`${room} place ${place}: ${v.n} pixels differ, first at ${v.x},${v.y}`); }
            }
            const p = c.picture();
            if (p.reason !== 'ok') continue;
            wide.add(room);
            if (p.width === 400) full.add(room);
            const at = [c.u32(LEVEL + 12), c.u32(LEVEL + 16)].join();
            if (seen.has(at)) continue;
            seen.add(at);
            c.m._WideTestWorld(0);
            n();
            if (dir && c.picture().reason === 'ok') c.write(`${dir}/r${String(room).padStart(3, '0')}_${place}.ppm`, c.picture().pixels, c.picture().width, c.picture().height, 400);
        }
        max = Math.max(max, seen.size);
    }
    const s = c.stats();
    console.log(`${list.size} rooms, part ${part + 1} of ${parts}: ${full.size} at 400x240, ${wide.size - full.size} at 268x160, ${frames} frames, up to ${max} places each`);
    for (const r in not) console.log(' ', r, not[r].size, r === 'room' ? '' : [...not[r]].join(' '));
    console.log('  sprites outside the original view', s.culled, 'of', s.sprites, 'with tiles from ROM', s.fromRom, 'doubts', s.why.join(' '));
    console.log(bad.length ? 'FAIL\n' + bad.slice(0, 40).join('\n') : 'ok');
    process.exit(bad.length ? 1 : 0);
})();
