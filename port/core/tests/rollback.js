// Rollback: one core guesses wrong for a few frames before every frame, restores and goes on.
// After each frame its snapshot must equal that of a core that never rolled back. At the end the
// static memory outside the snapshot is compared too, which finds state that nobody saves.
//   node rollback.js [seed] [frames] [player mask, 0 = offline] [depth] [negative control]
// A build with LEAN=1 restores from the smaller snapshots of katam_lean.c.
// Negative controls, which must fail: a region that is not restored (ewram iwram io pltt vram oam
// sram port), or one spoilt byte halfway (byte:random byte:enemy byte:task byte:port).
'use strict';
const { doors, tourist, Core, players, cpuPlan, offline, staticDiff, REGION } = require('./core.js');
const { tasks, fn } = require('./core.js');
const [seed = 1, frames = 4000, mask = 15, depth = 8] = process.argv.slice(2, 6).map(Number), skip = process.argv[6];

(async () => {
    const a = await Core.open(), b = await Core.open();
    if (mask) for (const x of [a, b]) x.start(mask, seed & 3, seed);
    const next = mask ? players(seed) : offline(seed), wrong = players(seed + 1000), cpu = cpuPlan(mask ? seed : 0);
    const tour = mask ? tourist(seed, doors(a)) : () => {}, size = a.m._KatamStateSize();
    const lean = b.m._NodeLeanSave, at = lean ? b.m._calloc(1, size + b.m._NodeLeanHead()) : b.save(), pa = a.save(), pb = b.save(), rooms = new Set();
    let known = 0, offset = 0;
    const spoil = /^byte:/.test(skip || '') && skip.slice(5);
    if (skip && !spoil) {
        for (const name in REGION) { if (name === skip) known = REGION[name][1]; if (!known) offset += REGION[name][1]; }
        if (skip === 'port') known = size - offset;
        if (!known) throw Error('no region ' + skip);
    }
    for (let f = 1; f <= frames; f++) {
        const k = next(), c = cpu();
        tour([a, b]);
        if (lean) lean(at); else b.save(at);
        for (let i = 0; i < depth; i++) b.frame(wrong(), c, 3);
        if (skip && !spoil) { // negative control: this part keeps the wrong guess
            b.save(pb);
            b.m.HEAPU8.copyWithin(at + offset, pb + offset, pb + offset + known);
        }
        if (spoil && f === frames >> 1) {
            if (lean) b.m._NodeLeanLoad(at); else b.load(at);
            const enemy = tasks(b).find((t) => fn(t.main) === 'ObjectMain'), task = tasks(b)[3];
            const place = { random: 0x030068D9, enemy: enemy && enemy.p + 0x41, task: task && task.t + 0x10 }[spoil];
            let o = 0;
            if (spoil === 'port') for (const n in REGION) o += REGION[n][1]; // the first byte after GBA memory: gKatam
            else if (!place) { console.log('nothing to spoil at frame', f); process.exit(2); }
            else for (const n in REGION) { if (place >= REGION[n][0] && place < REGION[n][0] + REGION[n][1]) { o += place - REGION[n][0]; break; } o += REGION[n][1]; }
            b.m.HEAPU8[at + o] ^= 1;
            console.log('spoilt', spoil, 'at snapshot offset 0x' + o.toString(16), 'in frame', f);
        }
        if (lean) b.m._NodeLeanLoad(at); else b.load(at);
        a.frame(k, c, 1);
        b.frame(k, c, 1);
        a.save(pa); b.save(pb);
        for (let i = 0; i < 4; i++) rooms.add(a.u16(0x02020EE0 + i * 0x1A8 + 0x60));
        const x = Buffer.from(a.m.HEAPU8.buffer, pa, size), y = Buffer.from(b.m.HEAPU8.buffer, pb, size);
        if (x.equals(y)) continue;
        let o = 0;
        while (x[o] === y[o]) o++;
        console.log('FAIL seed', seed, 'frame', f, 'first difference at snapshot offset 0x' + o.toString(16),
            '- state hash', a.hash().total === b.hash().total ? 'equal' : 'differs too');
        process.exit(1);
    }
    const left = staticDiff(a, b);
    for (const l of left) console.log('  outside the snapshot:', l);
    console.log('ok seed', seed, frames, 'frames, mask', mask, 'depth', depth, rooms.size, 'rooms,', left.length, 'statics differ');
})();
