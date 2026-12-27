// The wide picture of every frame of a recorded session (test/tour.js), as check sums for the test program's
// step `pictures`.
//   node pictures.js TOUR SLOT OUT [frames]     needs make -C port/ppu -f Makefile -f test/wide.mk wide-node
// ROOMS=1: names the rooms.
// SHOT=frame: writes that picture to OUT.raw, 16 bits a pixel.
'use strict';
process.env.WIDE_BUILD = process.env.WIDE_BUILD || 'build/ppu/wide';
const fs = require('fs'), { Wide } = require('../../ppu/test/wide.js');
const [, , file, slotArg, out, most] = process.argv, tour = fs.readFileSync(file), magic = tour.toString('latin1', 0, 4);
const writes = magic === 'TOU3' ? 28 : 12, size = 76 + writes * 8, frames = Math.min(tour.readUInt32LE(4), most ? Number(most) : Infinity);
if (!/^TOU[23]$/.test(magic)) throw new Error(file + ' is not a tour');

function sum(c) {
    const p = c.picture(), m = c.m.HEAPU16;
    let h = (2166136261 ^ (p.width << 16 | p.height)) >>> 0;
    for (let y = 0; y < p.height; y++)
        for (let i = (p.pixels >> 1) + y * p.stride, end = i + p.width; i < end; i++) h = Math.imul(h ^ m[i] & 0x7FFF, 16777619);
    return h >>> 0;
}
(async () => {
    const c = await Wide.open(1), result = Buffer.alloc(frames * 4), mask = tour.readUInt32LE(12);
    let wide = 0;
    const rooms = new Set();
    if (mask) c.start(mask, Number(slotArg), tour.readUInt32LE(8));
    for (let f = 0; f < frames; f++) {
        const o = 16 + f * size, keys = [0, 2, 4, 6].map((i) => tour.readUInt16LE(o + i));
        for (let i = 0; i < 4; i++) if (tour.readUInt16LE(o + 12 + i * 4) !== 0xFFFF) c.m._NodeWarp(i, tour.readUInt16LE(o + 12 + i * 4), tour[o + 14 + i * 4], tour[o + 15 + i * 4]);
        for (let i = 0; i < writes && tour.readUInt32LE(o + 76 + i * 8); i++) c.m.HEAPU32[tour.readUInt32LE(o + 76 + i * 8) >> 2] = tour.readUInt32LE(o + 80 + i * 8);
        c.frame(keys, tour[o + 8], 0);
        const parts = c.hash().regions;
        if (parts.some((v, i) => i !== 9 && v >>> 0 !== tour.readUInt32LE(o + 28 + i * 4))) throw new Error('frame ' + f + ': not the recorded game');
        result.writeUInt32LE(sum(c), f * 4);
        wide += c.picture().reason === 'ok';
        rooms.add(c.room());
        if (f === Number(process.env.SHOT || -1)) { const p = c.picture(); fs.writeFileSync(out + '.raw', Buffer.from(c.m.HEAPU8.buffer, p.pixels, p.stride * p.height * 2)); }
    }
    fs.writeFileSync(out, result);
    console.log(`${file.replace(/.*\//, '')} slot ${slotArg}: ${frames} frames, ${wide} wide, ${rooms.size} rooms`);
    if (process.env.ROOMS) console.log('rooms', [...rooms].join(' '));
    process.exit(0);
})();
