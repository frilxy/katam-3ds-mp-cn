// Objects that leave a room go behind the ground around it: every picture against two others, one where nothing goes
// behind it and one without the objects that can. Where the ground has a colour it must be like the second, else like the first.
//   node wide_behind.js [ROOM,...]
// Inside the room, apart from its outermost 8 pixels, nothing may be different.
'use strict';
const { Wide, doors } = require('./wide.js');
const K = 0x02020EE0, L = 0x02023530, SCROLL = L + 0x130, NONE = [0, 0, 0, 0], W = 400, H = 240;

(async () => {
    const c = await Wide.open(1), way = new Map(), only = process.argv[2] && process.argv[2].split(',').map(Number);
    const s16 = (a) => c.u16(a) << 16 >> 16, total = { frames: 0, cut: 0, pixels: 0, compared: 0, wrong: 0, inside: 0 }, rooms = [];
    for (const d of doors(c)) way.set(d[0], [...(way.get(d[0]) || []), d]);
    for (const r of only || []) if (!way.has(r)) way.set(r, [[r, 8, 5]]);
    c.start(1, 0, 1);
    for (let i = 0; i < 60; i++) c.frame(NONE, 0, 0);
    const start = c.save(), kept = [new Uint16Array(W * H), new Uint16Array(W * H)];
    const draw = (how) => {
        c.m._WideTestWalls(how);
        c.m._WideTestRedraw();
        const p = c.picture();
        return p.reason === 'ok' ? c.m.HEAPU16.subarray(p.pixels >> 1, (p.pixels >> 1) + W * H) : null;
    };
    for (const room of only || way.keys()) {
        let cut = 0, pixels = 0;
        for (const d of way.get(room).slice(0, only ? 4 : 1)) {
            c.load(start);
            for (let t = 0; c.room() !== room && !c.m._NodeWarp(0, ...d) && t < 600; t++) c.frame(NONE, 0, 0);
            for (let t = 0; c.room() !== room && t < 200; t++) c.frame(NONE, 0, 0);
            const w = c.u16(L + 0xBC), h = c.u16(L + 0xBE);
            if (c.room() !== room || (!only && w >= W)) continue;
            for (let f = 0; f < 900; f++) {
                if (f >= 60 && f < 700) { // across the room and down
                    c.m.HEAPU8[K + 0x100] = 6;
                    c.m.HEAP32[K + 0x40 >> 2] = (24 + (w - 48) * (0.5 - 0.5 * Math.cos(f / 70))) * 256;
                    c.m.HEAP32[K + 0x44 >> 2] = (24 + (h - 64) * (f - 60) / 640) * 256;
                }
                c.frame(f % 50 < 4 ? [1, 0, 0, 0] : f % 50 === 20 ? [2, 0, 0, 0] : NONE, 0, 0);
                if (c.room() !== room) break;
                total.frames++;
                const a = draw(0);
                if (a) kept[0].set(a);
                const b = a && draw(2);
                if (b) kept[1].set(b);
                const now = draw(1);
                if (!b || !now) continue;
                const p = c.picture(), x0 = s16(SCROLL) - p.left, y0 = s16(SCROLL + 2) - p.top;
                let some = 0;
                for (let i = 0; i < W * H; i++) {
                    if (kept[0][i] === kept[1][i]) {
                        if (now[i] !== kept[0][i]) total.wrong++;
                        continue;
                    }
                    const x = i % W, y = i / W | 0, wall = c.m._WideTestWall(x, y);
                    total.compared++;
                    if (now[i] !== kept[wall][i] && total.wrong++ < 10) console.log(`room ${room} frame ${f} at ${x} ${y}: wrong`);
                    if (now[i] === kept[0][i]) continue;
                    some++;
                    if (x + x0 >= 8 && x + x0 < w - 8 && y + y0 >= 8 && total.inside++ < 10) console.log(`room ${room} frame ${f}: cut inside the room at ${x + x0} ${y + y0}`);
                }
                pixels += some;
                cut += some > 0;
            }
        }
        total.cut += cut;
        total.pixels += pixels;
        if (cut) rooms.push(room);
    }
    console.log(JSON.stringify(total), rooms.length, 'rooms with something behind a wall:', rooms.join(' '));
    console.log(total.wrong || total.inside || !total.cut ? 'FAIL' : 'ok behind');
    process.exit(total.wrong || total.inside || !total.cut ? 1 : 0);
})();
