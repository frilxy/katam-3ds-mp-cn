// Repeats a recorded session with the wide view on: the state must be the recorded one, and the
// picture may be wide only while the task of the display lives.
//   node port/ctr/test/tour.js FILE 50000 6 bosses, then node wide_tour.js FILE [frames]
// Afterwards the pointer to that task is set to wrong places. With SCAN=1 nothing may be read
// outside the memory of the GBA.
'use strict';
const fs = require('fs');
const { Wide } = require('./wide.js');
const HUD = 0x03000010, SIZE = 172;

(async () => {
    const file = fs.readFileSync(process.argv[2]), c = await Wide.open(1);
    if (file.toString('latin1', 0, 4) !== 'TOU2') throw new Error('not a recorded session');
    const frames = Math.min(file.readUInt32LE(4), Number(process.argv[3]) || Infinity);
    const seen = { live: 0, none: 0, stale: 0, wide: 0 }, bad = [];
    let differs = 0;
    c.start(file.readUInt32LE(12), 0, file.readUInt32LE(8));

    // Another pointer or task in the same frame. Returns why the picture is what it is.
    const redraw = () => { c.m._WideTestSet(0); c.m._WideTestSet(1); c.m._WideTestRedraw(); return c.picture().reason; };
    const wrongPlaces = (f) => {
        const m = c.m, task = c.u32(HUD), words = [2, 3, 4].map((i) => c.u32(task + i * 4)), offset = c.u16(task + 6);
        if (redraw() !== 'ok') return false;
        const other = c.u32(0x03002560); // the first task
        for (const p of [1, 4, 0x01fffffc, 0x02000100, 0x02fffff0, 0x03000000, task + 2, other, 0x03007ff0, 0x03007ffc, 0x03008000, 0x04000000,
            0x06017ffc, 0x08ffffff, 0x0a000000, 0x7ffffffc, 0xfffffff0, 0xfffffffc]) {
            m.HEAPU32[HUD >> 2] = p;
            if (p !== task && redraw() !== 'screen') bad.push(`frame ${f}: wide with the display's task at ${p.toString(16)}`);
        }
        m.HEAPU32[HUD >> 2] = task;
        for (const [name, at, v] of [['no offset', 6, 0], ['offset at the end', 6, 0x7fe0], ['offset outside', 6, 0xfff0], ['in EWRAM', 18, c.u16(task + 18) | 0x10]]) {
            const old = c.u16(task + at);
            m.HEAPU16[task + at >> 1] = v;
            if (redraw() !== 'screen') bad.push(`frame ${f}: wide with a task with ${name}`);
            m.HEAPU16[task + at >> 1] = old;
        }
        if (c.u16(task + 6) !== offset || words.some((v, i) => c.u32(task + (i + 2) * 4) !== v)) throw new Error('not restored');
        if (redraw() !== 'ok') bad.push(`frame ${f}: not wide again`);
        return true;
    };

    let tried = 0;
    for (let f = 0; f < frames; f++) {
        const at = 16 + f * SIZE, k = [0, 1, 2, 3].map((i) => file.readUInt16LE(at + i * 2));
        for (let i = 0; i < 4; i++)
            if (file.readUInt16LE(at + 12 + i * 4) !== 0xffff) c.m._NodeWarp(i, file.readUInt16LE(at + 12 + i * 4), file[at + 14 + i * 4], file[at + 15 + i * 4]);
        for (let i = 0; i < 12 && file.readUInt32LE(at + 76 + i * 8); i++) c.m.HEAPU32[file.readUInt32LE(at + 76 + i * 8) >> 2] = file.readUInt32LE(at + 80 + i * 8);
        c.frame(k, file[at + 8], 0);
        const hud = ['none', 'live', 'stale'][c.m._WideTestHud()], wide = c.picture().reason === 'ok';
        seen[hud]++;
        seen.wide += wide;
        if (wide && hud !== 'live') bad.push(`frame ${f}: wide, display ${hud}`);
        // Region 9 holds effects, which the recording excludes, too.
        if (c.hash().regions.some((v, i) => i !== 9 && v >>> 0 !== file.readUInt32LE(at + 28 + i * 4)) && !differs++) console.log('  state differs first at frame', f);
        if (wide && tried < 20 && f % 97 === 0) tried += wrongPlaces(f);
    }
    bad.slice(0, 10).forEach((b) => console.log('  ' + b));
    const ok = !bad.length && !differs && seen.stale && tried;
    console.log(ok ? 'ok' : 'FAIL', `tour: ${frames} frames, ${seen.wide} wide, display alive in ${seen.live}, without a pointer ${seen.none}, ` +
        `stale ${seen.stale}, wrong places tried in ${tried}, wide although it should not be ${bad.length}, state differs in ${differs}`);
    process.exitCode = ok ? 0 : 1;
})();
