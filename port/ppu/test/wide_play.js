// Plays buttons in a room and writes every picture of the wide view to standard output, 400x240 RGB24, 60 a second.
//   node wide_play.js ROOM DOOR BUTTONS | ffmpeg -f rawvideo -pix_fmt rgb24 -s 400x240 -r 60 -i - OUT.mp4
// DOOR counts the doors that lead to the room. BUTTONS: "60 90r 40rf 30l": frames and what is held; r l u d a b, and
// f for flying up (A again and again). Begins as soon as the room is to be seen.
'use strict';
const { Wide, doors } = require('./wide.js');
const [room, door] = process.argv.slice(2, 4).map(Number), KEY = { a: 1, b: 2, r: 0x10, l: 0x20, u: 0x40, d: 0x80 };
const plan = (process.argv[4] || '60').split(' ').map((p) => [parseInt(p, 10), p.replace(/\d+/, '')]);

(async () => {
    const c = await Wide.open(1), none = [0, 0, 0, 0], d = doors(c).filter((e) => e[0] === room)[door];
    c.start(1, 0, 1);
    for (let i = 0; i < 60; i++) c.frame(none, 0, 0);
    for (let i = 0; !c.m._NodeWarp(0, ...d) && i < 600; i++) c.frame(none, 0, 0);
    const show = () => { const p = c.picture(); return p.width === 400 && p.height === 240 ? c.rgb(p.pixels, 400, 240, p.stride) : null; };
    for (let i = 0; i < 600; i++) { c.frame(none, 0, 0); const s = show(); if (c.room() === room && s && s.some((v) => v)) break; }
    for (const [n, held] of plan) for (let i = 0; i < n; i++) {
        let k = 0;
        for (const h of held) k |= h === 'f' ? (i % 16 < 6 ? 1 : 0) : KEY[h];
        c.frame([k, 0, 0, 0], 0, 0);
        const s = show();
        if (c.room() !== room) process.stderr.write(`left the room for ${c.room()}\n`);
        if (!process.stdout.write(s || Buffer.alloc(400 * 240 * 3))) await new Promise((go) => process.stdout.once('drain', go));
    }
    process.stdout.end(() => process.exit(0));
})();
