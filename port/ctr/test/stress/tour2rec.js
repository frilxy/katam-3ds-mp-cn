// A session of ../tour.js or of port/core/tests/reference (RECORD=file) as a recording for model.c.
//   node tour2rec.js FILE.bin OUT.rec [FROM TO]     only the steps and buttons up to TO; the model starts to time at FROM anyway
'use strict';
const fs = require('fs');
const { Core } = require('../../../core/tests/core.js'), { Recorder } = require('./record.js');
(async () => {
    const [file, out, , to] = process.argv.slice(2), b = fs.readFileSync(file), kind = b.toString('latin1', 0, 4), room = { TOU2: 12, TOU3: 28 }[kind];
    if (!room) throw new Error(file + ' is not such a session');
    const [frames, seed, mask] = [4, 8, 12].map((o) => b.readUInt32LE(o)), size = 76 + room * 8, c = await Core.open(), r = new Recorder(c, mask, seed);
    let wrong = 0;
    for (let f = 0; f < Math.min(frames, Number(to || frames)); f++) {
        const at = b.subarray(16 + f * size, 16 + (f + 1) * size);
        for (let i = 0; i < 4; i++) if (at.readUInt16LE(12 + i * 4) !== 0xFFFF) r.warp(i, [at.readUInt16LE(12 + i * 4), at[14 + i * 4], at[15 + i * 4]]);
        for (let i = 0; i < room; i++) { const a = at.readUInt32LE(76 + i * 8); if (a) r.poke(a, at.readUInt32LE(80 + i * 8), 4); }
        r.frame([0, 1, 2, 3].map((i) => at.readUInt16LE(i * 2)), at[8]);
        if (!wrong && c.hash().regions.some((v, i) => v >>> 0 !== at.readUInt32LE(28 + i * 4))) wrong = f + 1;
    }
    r.save(out);
    console.log(out, r.rows.length, 'frames', wrong ? 'NOT the same game from frame ' + (wrong - 1) : 'same game');
    process.exit(wrong ? 1 : 0);
})();
