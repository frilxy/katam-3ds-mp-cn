// Sound under rollback: every frame goes back 8 frames and replays them without sound. The result has
// to be the same samples. Then the same with frames that were predicted wrongly and heard.
//   node songs_rollback.js FILE FRAMES
'use strict';
const fs = require('fs'), { ROOT } = require('./songs.js'), { Core } = require(ROOT + '/port/core/tests/core.js');
const [, , file, framesArg] = process.argv, frames = +framesArg, DEPTH = 8, BYTES = 2192;
const keys = fs.readFileSync(file, 'utf8').trim().split('\n').map((l) => l.split(' ')).map(([f, k]) => [+f, parseInt(k, 16)]);
const at = []; { let i = 0, k = 0; for (let f = 0; f < frames; f++) { while (i < keys.length && keys[i][0] <= f) k = keys[i++][1]; at.push(k); } }

async function run(back, wrongEvery) {
    const c = await Core.open(), out = Buffer.alloc(frames * BYTES), ring = [], m = c.m;
    const save = (s) => { s.p = c.save(s.p); s.starts = m.HEAPU32.slice(m._SndStarts() >> 2, (m._SndStarts() >> 2) + 4); };
    const load = (s) => { c.load(s.p); m.HEAPU32.set(s.starts, m._SndStarts() >> 2); };
    const heard = (f) => { const p = m._SndTake(); if (f < frames) out.set(m.HEAPU8.subarray(p, p + BYTES), f * BYTES); };
    for (let i = 0; i < DEPTH; i++) ring.push({});
    for (let f = 0; f < frames; f++) {
        if (back && f >= DEPTH) {
            load(ring[f % DEPTH]); // before frame f - 8
            m._SndMix(0);
            for (let g = f - DEPTH; g < f; g++) { save(ring[g % DEPTH]); c.frame([at[g]], 0, 1); }
            m._SndMix(1);
        }
        save(ring[f % DEPTH]);
        const wrong = wrongEvery && f % wrongEvery < DEPTH && f > 600;
        c.frame([wrong ? at[f] ^ 0x13 : at[f]], 0, 1);
        heard(f);
    }
    return { out, hash: c.hash().total };
}
(async () => {
    const plain = await run(false, 0), same = await run(true, 0), wrong = await run(true, 60);
    const differ = (x) => { let n = 0; for (let f = 0; f < frames; f++) if (plain.out.compare(x.out, f * BYTES, (f + 1) * BYTES, f * BYTES, (f + 1) * BYTES)) n++; return n; };
    const loud = (b, f) => { let t = 0; for (let i = 0; i < BYTES; i += 2) t += b.readInt16LE(f * BYTES + i) ** 2; return Math.sqrt(t / (BYTES / 2)); };
    let off = 0, checked = 0, worst = 0;
    for (let f = 660; f < frames; f++) if (f % 60 >= 40) { const a = loud(plain.out, f), b = loud(wrong.out, f), d = Math.abs(a - b); checked++; if (d > 150 && d > a * 0.25) off++; worst = Math.max(worst, d); }
    console.log(`rollback of ${DEPTH} in each of ${frames} frames: ${differ(same)} blocks differ, state ${plain.hash === same.hash ? 'equal' : 'DIFFERS'}`);
    console.log(`with wrong predictions: state ${plain.hash === wrong.hash ? 'equal' : 'DIFFERS'}; loudness 32 to 52 frames later: ${off} of ${checked} blocks off by more than a quarter, worst ${worst.toFixed(0)}`);
    process.exit(0);
})();
