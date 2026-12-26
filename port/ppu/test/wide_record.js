// Records wide frames for armsim: the scene for -wide, and the game's memory for -frame.
//   node wide_record.js FILE [seed] [frames] [every] [width: 400, or 268 for smaller rooms]
'use strict';
const fs = require('fs');
const { Wide, players, doors, tourist } = require('./wide.js');
const [file, seed = 1, frames = 6000, every = 100, width = 400] = [process.argv[2], ...process.argv.slice(3).map(Number)];
(async () => {
    const c = await Wide.open(1), next = players(seed), out = fs.openSync(file, 'w');
    c.start(15, seed % 4, seed);
    const tour = tourist(seed, doors(c)), size = c.m._WideTestSceneSize();
    const info = c.m._malloc(16);
    let n = 0;
    for (let f = 1; f <= frames; f++) {
        tour([c]);
        c.frame(next(), 0, 0);
        const p = c.picture();
        if (f % every || p.width !== width) continue;
        const at = c.m._WideTestScene(), m = c.m.HEAPU8;
        const list = c.m._WideTestNoteList(info), [note, notes, kept, number] = c.m.HEAPU32.subarray(info >> 2, (info >> 2) + 4);
        fs.writeSync(out, Buffer.from(new Uint32Array([at, size, f, c.room(), note, notes, kept, number]).buffer));
        for (const [a, b] of [[at, size], [0x06000000, 0x18000], [0x02000000, 0x40000], [p.pixels, 400 * 240 * 2],
            [0x03000000, 0x8000], [0x04000000, 0x400], [0x05000000, 0x400], [0x07000000, 0x400], [list, 200 * note]]) fs.writeSync(out, m, a, b);
        n++;
    }
    console.log(n, 'scenes');
})();
