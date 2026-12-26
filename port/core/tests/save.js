// Save round trip: plays from power-on, takes the save memory after the last write, starts a second
// console with it, chooses the file there and compares the progress. A blank save must not pass.
//   node save.js [seed] [frames]
'use strict';
const { Core, offline, tourist, doors } = require('./core.js');
const [seed = 1, frames = 9000] = process.argv.slice(2).map(Number), READY = 2600;
const PROGRESS = [['visited doors', 0x02028CA0, 0x240], ['treasures', 0x02038960, 0x2C]]; // gVisitedDoors, gTreasures
const progress = (c) => PROGRESS.map(([, a, n]) => Buffer.from(c.m.HEAPU8.slice(a, a + n)).toString('hex'));

(async () => {
    const c = await Core.open(), next = offline(seed), tour = tourist(seed, doors(c));
    let sram = null, last = Buffer.from(c.bytes('sram')), saved = null, writes = 0, at = 0;
    for (let f = 1; f <= frames; f++) {
        const k = next();
        if (f > READY) tour([c]);
        c.frame(k, 0, 3);
        if (last.equals(c.bytes('sram'))) continue;
        last = sram = Buffer.from(c.bytes('sram'));
        saved = progress(c);
        writes++;
        at = f;
    }
    const again = async (s) => {
        const d = await Core.open(s), press = offline(seed);
        for (let f = 1; f < READY; f++) d.frame(press(), 0, 3);
        return progress(d);
    };
    const got = sram && await again(sram), blank = await again();
    const bad = !sram ? ['nothing was saved'] : PROGRESS.filter((p, i) => got[i] !== saved[i]).map((p) => p[0] + ' differ');
    if (sram && blank.join() === saved.join()) bad.push('no progress to compare');
    console.log(bad.length ? 'FAIL' : 'ok ', 'save seed', seed, frames, 'frames,', writes, 'writes, the last in frame', at, bad.join(', '));
    process.exit(bad.length ? 1 : 0);
})();
