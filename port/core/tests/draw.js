// A run that draws and one that does not must have the same state, down to the last byte of
// the snapshot: I/O registers, affine points, armed DMA channels and all memory.
//   node draw.js [seed] [frames]
'use strict';
const { doors, tourist, Core, players } = require('./core.js');
const [seed = 1, frames = 4000] = process.argv.slice(2).map(Number);

(async () => {
    const c = [await Core.open(), await Core.open()];
    for (const x of c) x.start(15, 1, seed);
    const next = players(seed), tour = tourist(seed, doors(c[0])), size = c[0].m._KatamStateSize();
    const p = c.map((x) => x.save()), bytes = (i) => Buffer.from(c[i].m.HEAPU8.buffer, p[i], size);
    for (let f = 1; f <= frames; f++) {
        const k = next();
        tour(c);
        c[0].frame(k, 0, 0);
        c[1].frame(k, 0, 1);
        c.forEach((x, i) => x.save(p[i]));
        if (bytes(0).equals(bytes(1))) continue;
        let o = 0;
        while (bytes(0)[o] === bytes(1)[o]) o++;
        console.log('FAIL seed', seed, 'frame', f, 'first difference at snapshot offset 0x' + o.toString(16));
        process.exit(1);
    }
    console.log('ok seed', seed, frames, 'frames drawn and undrawn,', size, 'bytes equal after each');
})();
