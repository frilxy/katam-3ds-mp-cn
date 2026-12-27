// The cursor of the original's own menu, read from the running original program: which picture it shows in
// which frame, and a check sum of each. ui_test.c holds what this prints.
//   node ctr/test/menu_star.js [folder]     the folder gets every frame: the cursor, and the whole picture
// Needs build/reference/gba.js (make -C port/core/tests/reference) and build/core.
'use strict';
const fs = require('fs'), path = require('path');
const { Core } = require('../../port/core/tests/core.js');
const { Ref, ourFrame } = require('../../port/core/tests/reference/reference.js');
const OUT = process.argv[2], START = 8, DOWN = 0x80, MOVES = [130, 171, 215, 256, 300, 347, 391, 437];

(async () => {
    const r = await Ref.open(null), c = await Core.open(null), bad = [];
    // The cursor is the only 32x32 object of the first palette at this place.
    const find = (x) => {
        for (let i = 0; i < 128; i++) {
            const a = [0, 2, 4].map((o) => x.u16(0x7000000 + 8 * i + o));
            if ((a[0] & 0xC300) === 0 && a[1] >> 14 === 2 && (a[2] & 0x3FF) === 0x3A) return { x: a[1] << 23 >> 23, y: a[0] & 255, a };
        }
        return null;
    };
    // 0 where nothing is drawn, else the colour with the top bit set.
    const pixels = (x, o) => Uint16Array.from({ length: 1024 }, (_, i) => {
        const tile = (o.a[2] & 0x3FF) + (i >> 8) * 4 + (i >> 3 & 3), y = i >> 5 & 7, v = x.u8(0x6010000 + tile * 32 + y * 4 + (i >> 1 & 3)) >> (i & 1) * 4 & 15;
        return v ? 0x8000 | x.u16(0x5000200 + 32 * (o.a[2] >> 12) + 2 * v) : 0;
    });
    const sum = (p) => p.reduce((h, v) => Math.imul(Math.imul(h ^ (v & 255), 16777619) ^ v >> 8, 16777619) >>> 0, 2166136261);
    const names = new Map(), order = [], moved = [];
    let there = 0, y = -1;
    for (let f = 0; f < 4000 && order.length < 480; f++) {
        const n = order.length, k = [n ? (MOVES.includes(n) ? DOWN : 0) : f > 300 && f % 60 < 4 ? START : 0];
        const vblanks = r.frame(k).vblanks;
        ourFrame(c, k, 0, 0);
        const o = find(r);
        if (!o) { if (n) bad.push('gone in frame ' + n); continue; }
        if (vblanks !== 1) bad.push(vblanks + ' screen frames in frame ' + n);
        if (o.a[0] >> 10 & 3 || o.a[1] & 0x3E00) bad.push('blended, turned or mirrored in frame ' + n);
        const p = pixels(r, o), h = sum(p), ours = find(c);
        if (!ours || ours.y !== o.y || sum(pixels(c, ours)) !== h) bad.push('the port differs in frame ' + n);
        if (!names.has(h)) names.set(h, names.size);
        if (y >= 0 && y !== o.y) moved.push(n);
        y = o.y;
        order.push(h);
        if (OUT) {
            const at = c.m._NodeFramebuffer();
            fs.writeFileSync(path.join(OUT, `${n}.star`), Buffer.from(p.buffer));
            fs.writeFileSync(path.join(OUT, `${n}.rgba`), Buffer.from(c.m.HEAPU8.subarray(at, at + 240 * 160 * 4)));
            fs.writeFileSync(path.join(OUT, `${n}.at`), o.x + ' ' + o.y);
        }
    }
    for (const [h, i] of names) console.log(`picture ${i}: 0x${h.toString(16)}`);
    console.log('moved in frames', moved.join());
    console.log(order.map((h, i) => (moved.includes(i) ? '|' : '') + names.get(h)).join(''));
    for (const b of bad) console.log(b);
    process.exit(bad.length || order.length < 480 ? 1 : 0);
})();
