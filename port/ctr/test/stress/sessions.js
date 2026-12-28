// Makes the recordings in sessions/ for restores.c with the present game, so that whoever is steered onto a boss still gets there.
//   node sessions.js [name...]         default: all that are listed here
// tour9 to tour12, tour22, tour24 and tour26 to tour28 are not listed: older sessions of random play, of the last fights (24, from
// port/core/tests/reference) and of the rooms 427, 918 and others, whose buttons were kept. Their hashes are of the game of 28 Dec 2026.
//   node sessions.js again NAME...     plays the buttons of a recording again and writes the hashes of the present game into it
'use strict';
const fs = require('fs'), path = require('path'), zlib = require('zlib'), { execFileSync } = require('child_process');
require('./wide_core.js');
const { Core, players, doors, tasks, fn, ROOT } = require('../../../core/tests/core.js'), { Recorder } = require('./record.js');
const dir = path.join(__dirname, 'sessions'), scratch = process.env.TMPDIR || path.join(ROOT, 'tmp/core'), K = (i) => 0x02020EE0 + i * 0x1A8;
const TOURS = { // frames seed plan [players] [cpu], see ../tour.js
    tour1: '24000 60 doors', tour2: '24000 120 doors', tour3: '24000 180 doors', tour4: '12000 5 abilities', tour5: '50000 6 bosses',
    tour6: '16000 7 stars', tour7: '12000 8 maps', tour8: '25000 8 last', tour13: '12000 21 random 2 cpu', tour14: '12000 22 random 3 cpu',
    tour15: '12000 23 random 4 cpu', hang: '20000 2 random', last: '20000 2 last', soak: '15000 2 last',
};
const TURNS = { turn1: 1, turn2: 2, turn3: 3 }; // seed

// The second form of Dark Mind, left with little health and never beaten: only then does he turn the picture upside down.
async function turn(file, seed) {
    const c = await Core.open(), r = new Recorder(c, 15, seed), next = players(seed), who = [0, 1, 2, 3], room = 918, none = [0, 0, 0, 0];
    const to = doors(c).find((d) => d[0] === room) || [room, 8, 8], away = () => who.filter((i) => c.u16(K(i) + 0x60) !== room);
    let times = 0, was = 0, frames = 0;
    for (let f = 0; f < 200; f++) r.frame(none);
    for (let t = 0; away().length; t++) { if (t === 900) throw new Error('nobody gets into room ' + room); if (t % 60 === 0) for (const i of away()) r.warp(i, to); r.frame(none); }
    for (let f = 0; f < 11000; f++) {
        for (const i of who) if (c.u8(K(i) + 0x100) !== 6) r.poke(K(i) + 0x100, 6, 1);
        for (const t of tasks(c)) if (['ObjectMain', 'sub_0810B1F4'].includes(fn(t.main)) && c.u8(t.p + 0x82) === 0x50 && c.u16(t.p + 0x80) !== 4) r.poke(t.p + 0x80, 4, 2);
        r.frame(next().map((v) => v & ~0x4C)); // no menu, no door
        const now = c.u32(0x0203AD20) & 8;
        times += now && !was; frames += !!now; was = now;
    }
    if (!times) throw new Error('the picture was never upside down');
    r.save(file);
    console.log(`${path.basename(file)}: ${r.rows.length} frames, upside down ${times} times, ${frames} frames`);
}
async function again(file) {
    const b = zlib.gunzipSync(fs.readFileSync(file)), [frames, seed, mask, size] = [4, 8, 12, 16].map((o) => b.readUInt32LE(o));
    const r = new Recorder(await Core.open(), mask, seed);
    if (size) throw new Error(file + ' has a save');
    for (let f = 0, p = 20; f < frames; f++) {
        const keys = [0, 2, 4, 6].map((o) => b.readUInt16LE(p + o)), cpu = b[p + 8], n = b[p + 9];
        p += 10;
        for (let i = 0; i < n; i++) {
            const kind = b[p];
            if (kind === 0) { r.warp(b[p + 1], [b.readUInt16LE(p + 2), b[p + 4], b[p + 5]]); p += 6; }
            else if (kind === 8) p += 9;
            else if (kind === 3) { r.gain(b[p + 1], b[p + 2]); p += 8; }
            else { r.poke(b.readUInt32LE(p + 1), b.readUIntLE(p + 5, kind), kind); p += 5 + kind; }
        }
        r.frame(keys, cpu);
    }
    r.save(file);
    console.log(`${path.basename(file)}: ${frames} frames`);
}
(async () => {
    const args = process.argv.slice(2), old = args[0] === 'again' && args.shift();
    const names = args.length || old ? args : [...Object.keys(TOURS), ...Object.keys(TURNS)];
    for (const n of names) {
        const file = path.join(dir, n + '.rec');
        if (old) { await again(file); continue; }
        if (TURNS[n]) { await turn(file, TURNS[n]); continue; }
        if (!TOURS[n]) throw new Error('no session ' + n);
        const bin = path.join(scratch, `${n}-${process.pid}.bin`), node = (...a) => execFileSync(process.execPath, ['-r', path.join(__dirname, 'wide_core.js'), ...a], { stdio: ['ignore', 'pipe', 'inherit'] }).toString();
        try { node(path.join(__dirname, '../tour.js'), bin, ...TOURS[n].split(' ')); process.stdout.write(node(path.join(__dirname, 'tour2rec.js'), bin, file).replace(/^.*\//, '')); } finally { fs.rmSync(bin, { force: true }); }
    }
    process.exit(0);
})().catch((e) => { console.log('FAIL', e.message); process.exit(1); });
