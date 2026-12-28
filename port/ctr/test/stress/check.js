// Every stored recording (scenes/*.rec, list in scenes.json) against its budget, JOBS at a time. See README.md.
//   node check.js [name...]      UPDATE=1 writes what was measured into scenes.json as the new budget
// Fails if a tick got clearly slower, if a pool ran out more often, if late buttons lead to another game, or, for a scene with
// "states", if the library plays the whole recording differently from the node core that recorded it.
'use strict';
const fs = require('fs'), path = require('path'), { spawn } = require('child_process');
const dir = __dirname, list = path.join(dir, 'scenes.json'), all = JSON.parse(fs.readFileSync(list, 'utf8'));
const { MODEL, ELF, TMPDIR = '.', UPDATE, SLACK = 1.1 } = process.env, jobs = Math.max(1, Number(process.env.JOBS) || 3), root = path.join(dir, '../../../..');
const TICK = 1000 / 59.73; // ms between two pictures
const want = process.argv.slice(2), scenes = all.filter((s) => !want.length || want.includes(s.name));
if (!scenes.length) { console.log('FAIL no such scene'); process.exit(1); }

const model = (s, env) => new Promise((done) => {
    const p = spawn(MODEL, [ELF, path.join(dir, 'scenes', s.name + '.rec')], { cwd: root, env: { ...process.env, CHECK: 0, FROM: s.from, TO: s.to, SLOT: s.slot || 0, ...env } });
    let text = ''; const end = setTimeout(() => p.kill('SIGKILL'), 180000);
    p.stdout.on('data', (d) => { text += d; }); p.stderr.on('data', (d) => { text += d; });
    p.on('close', (code) => { clearTimeout(end); done({ code, text }); });
});
const read = ({ code, text }) => {
    const m = text.match(/frame [\d.]+, worst ([\d.]+) .*worst: ([\d.]+) ([\d.]+) ([\d.]+) in/), p = text.match(/left out (\d+), tasks refused (\d+), no memory (\d+), no sprite memory (\d+), list full (\d+)/);
    return code || !m || !p ? null : { frame: +m[1], tick4: +m[2], tick12: +m[4], full: p.slice(1).map(Number) };
};
async function run(s) {
    const wrong = [], states = path.join(TMPDIR, s.name + '.states');
    if (fs.statSync(path.join(dir, 'scenes', s.name + '.rec')).size > 65536) wrong.push('the recording is too large for the repository');
    const a = await model(s, { EVERY: 1, STATES: states }), fresh = read(a);
    if (!fresh) return { s, wrong: ['no result: ' + a.text.trim().split('\n').pop()] };
    const b = await model(s, { EVERY: 1, CPU: 'old' }), old = read(b);
    if (!old) return { s, wrong: ['no result for the Old 3DS: ' + b.text.trim().split('\n').pop()] };
    const late = [];
    for (const [slot, n] of s.late || [[1, 8]]) {
        const l = await model(s, { LATE: n, SLOT: slot, STATES: states }), m = l.text.match(/(\d+) states equal, (\d+) wrong guesses/);
        if (l.code || !m) wrong.push('late buttons: ' + l.text.trim().split('\n').pop()); else late.push(+m[2]);
    }
    fs.unlinkSync(states);
    if (s.states) {
        const w = await model(s, { COUNT: 1, CHECK: 1, FROM: 1e6, TO: 1e6, VIEW: 'wide' }), m = w.text.match(/ ok, (\d+) hashes/);
        if (w.code || !m || !+m[1]) wrong.push('the whole recording: ' + w.text.trim().split('\n').pop() + '. If the game was changed, record it again, see README.md');
    }
    const now = { frame: fresh.frame, tick12: fresh.tick12, oldFrame: old.frame, old4: old.tick4, full: fresh.full };
    if (!UPDATE) {
        for (const k of ['frame', 'tick12', 'oldFrame', 'old4']) if (now[k] > s.budget[k] * SLACK) wrong.push(`${k} ${now[k].toFixed(2)} ms, budget ${s.budget[k].toFixed(2)}`);
        const names = ['effects left out', 'tasks refused', 'no memory', 'no sprite memory', 'list of a room full'];
        now.full.forEach((v, i) => { if (v > s.budget.full[i]) wrong.push(`${names[i]}: ${v} times, budget ${s.budget.full[i]}`); });
    }
    return { s, now, late, wrong };
}
(async () => {
    const start = Date.now(), queue = scenes.slice(); let failed = 0;
    console.log('scene'.padEnd(14), 'New: frame  12 replays  room left | Old: frame  4 replays, no picture | wrong guesses');
    await Promise.all([...Array(jobs)].map(async () => {
        for (let s; (s = queue.shift());) {
            const o = await run(s), n = o.now;
            if (n) console.log(s.name.padEnd(14), n.frame.toFixed(2).padStart(10), n.tick12.toFixed(2).padStart(11), (TICK - n.tick12).toFixed(2).padStart(10), n.oldFrame.toFixed(2).padStart(12), n.old4.toFixed(2).padStart(11), o.late.join(' ').padStart(26));
            for (const w of o.wrong) console.log('  FAIL', s.name + ':', w);
            if (o.wrong.length) failed++; else if (UPDATE) s.budget = n;
        }
    }));
    if (UPDATE && !failed) fs.writeFileSync(list, '[\n' + all.map((s) => '  ' + JSON.stringify(s)).join(',\n') + '\n]\n');
    console.log(`${scenes.length} scenes, ${failed} failed, ${Math.round((Date.now() - start) / 1000)} s`);
    process.exit(failed ? 1 : 0);
})();
