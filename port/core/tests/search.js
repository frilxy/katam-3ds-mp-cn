// The original's search without an end (sub_08010034, see the port's tools/gba_reads.py).
// It ends in a session only. That must change nothing in a run that never needs it, and single
// play must still have the original's code.
//   node search.js [seed] [frames]
'use strict';
const { execFile } = require('child_process');
const watchdog = require('./watchdog.js');
const { Core, players, tourist, doors, cpuPlan, REGION } = require('./core.js');
const [seed = 8, frames = 20000] = process.argv.slice(2, 4).map(Number), child = process.argv[4];
const ONLINE = Object.values(REGION).reduce((n, r) => n + r[1], 0) + 4; // gKatam.online in a snapshot

async function run(cores, until, each) {
    const next = players(seed), tour = tourist(seed, doors(cores[0])), cpu = cpuPlan(seed);
    for (let f = 1; f <= until; f++) {
        const k = next(), away = cpu();
        tour(cores);
        for (const x of cores) x.frame(k, away);
        if (each(f, k, away) === false) return f;
    }
    return 0;
}
const stops = (c) => c.m._NodeSearchesStopped();
const ok = (good, ...text) => { console.log(good ? 'ok' : 'FAIL', 'seed', seed, ...text); if (!good) process.exit(1); };

(async () => {
    const open = async (slot) => { const x = await Core.open(); x.start(15, slot, seed); return x; };
    if (child) { // the state before the first stopped search, continued in single play
        const c = await open(0), [at, how] = child.split(',');
        let p;
        await run([c], +at - 1, () => {});
        p = c.save();
        c.m.HEAPU8[p + ONLINE] = how === 'single' ? 0 : 1;
        const d = await Core.open(), q = d.m._malloc(c.m._KatamStateSize());
        d.m.HEAPU8.set(c.m.HEAPU8.subarray(p, p + c.m._KatamStateSize()), q);
        d.load(q);
        for (let i = 0; i < 1200; i++) d.frame([0, 0, 0, 0], 15);
        console.log('no hang');
        process.exit(0);
    }
    const c = [await open(0), await open(1), await open(2), await open(3), await open(0)];
    c[4].m._NodeOriginalSearch(1);
    let first = 0, bad = 0;
    const times = [];
    let before = 0;
    await run(c.slice(0, 4), frames, (f) => {
        const n = stops(c[0]);
        if (n !== before) { before = n; first = first || f; times.push(f + ' in room ' + [0, 1, 2, 3].map((i) => c[0].u16(0x02020EE0 + i * 0x1A8 + 0x60)).join('/')); }
        const h = c.slice(0, 4).map((x) => x.hash().total);
        if (h.some((x) => x !== h[0])) { bad = f; return false; }
    });
    ok(!bad, 'four views', bad ? 'differ at frame ' + bad : 'equal for ' + frames + ' frames; searches stopped: ' + before, times.length ? '- frame ' + times.slice(0, 8).join(', ') : '');
    const e = await open(0), until = first ? first - 1 : frames;
    bad = await run([e, c[4]], until, () => e.hash().total === c[4].hash().total);
    ok(!bad, bad ? 'differs from the original at frame ' + bad : 'equal to the original for ' + until + ' frames');
    if (!first) process.exit(0);
    for (const how of ['single', 'session']) {
        const alive = setInterval(() => watchdog(0), 500); // waiting here is not being stuck
        const r = await new Promise((done) => execFile(process.execPath, [__filename, seed, frames, first + ',' + how],
            (error, stdout, stderr) => done({ stdout, stderr })));
        clearInterval(alive);
        const stuck = /stuck in the game.*(sub_08010034|sub_08013B98)/.test(r.stdout);
        ok(how === 'single' ? stuck : r.stdout.trim() === 'no hang', 'from frame', first - 1, 'on as', how + ':', stuck ? 'the original search without an end' : (r.stdout + r.stderr).trim());
    }
    process.exit(0);
})();
