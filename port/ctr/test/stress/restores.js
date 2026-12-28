// All memory after rollbacks, on the console's own build (restores.c): every recording in sessions/ on each of the four consoles, in parts
// of less than ten minutes, JOBS at a time.
//   node restores.js [console 0-3...]      default: all four, 28 parts, about 50 minutes with JOBS=4
//   node restores.js control               what has to fail, and what must not matter
'use strict';
const fs = require('fs'), path = require('path'), zlib = require('zlib'), { spawn } = require('child_process');
const { RESTORES, ELF } = process.env, dir = path.join(__dirname, 'sessions'), root = path.join(__dirname, '../../../..'), jobs = Math.max(1, Number(process.env.JOBS) || 3), GROUPS = 7;
const all = fs.readdirSync(dir).filter((f) => f.endsWith('.rec')).sort().map((f) => { const b = zlib.gunzipSync(fs.readFileSync(path.join(dir, f))); return { f, frames: b.readUInt32LE(4), mask: b.readUInt32LE(12) }; });
const go = (args, env = {}) => new Promise((done) => {
    const p = spawn(RESTORES, [ELF, ...args.map((a) => path.join(dir, a))], { cwd: root, env: { ...process.env, ...env } }), from = Date.now();
    let text = ''; for (const s of [p.stdout, p.stderr]) s.on('data', (d) => { text += d; });
    p.on('close', (code) => done({ code, text: text.trim().split('\n').pop(), s: Math.round((Date.now() - from) / 1000) }));
});
async function pool(list, work) { const q = list.slice(); await Promise.all([...Array(jobs)].map(async () => { for (let x; (x = q.shift()) !== undefined;) await work(x); })); }

async function run(consoles) {
    const groups = [...Array(GROUPS)].map(() => ({ frames: 0, list: [] })), parts = [], sum = {}; let failed = 0;
    for (const r of all.slice().sort((a, b) => b.frames - a.frames)) { const g = groups.reduce((a, b) => b.frames < a.frames ? b : a); g.list.push(r); g.frames += r.frames; }
    for (const s of consoles) groups.forEach((g, n) => parts.push({ name: `${s}${n}`, turns: g.list.some((r) => r.f.startsWith('turn')), args: g.list.map((r, j) => {
        const people = [0, 1, 2, 3].filter((i) => r.mask >> i & 1), slot = people[s % people.length], others = people.filter((i) => i !== slot);
        return `${r.f}:${slot}${(j + s) % 2 ? '' : ':' + others[(j + n + s) % others.length]}${(j + n + s) % 4 === 3 ? '/c' : ''}`; // in every other one somebody leaves
    }) }));
    await pool(parts, async (p) => {
        const r = await go(p.args, p.turns ? { TURNS: 1 } : {});
        if (r.code) failed++;
        console.log(`part ${p.name}, ${r.s} s: ${r.text}${r.code ? '\n  ' + p.args.join(' ') : ''}`);
        for (const [, n, what] of r.text.matchAll(/(\d+) (frames, |states|restores|frames played|with wrong|drawn|frames upside|with a menu)/g)) sum[what] = (sum[what] || 0) + Number(n);
        sum.turns = (sum.turns || 0) + Number((r.text.match(/ListTurn\(\) (\d+)/) || [0, 0])[1]);
    });
    console.log(`${failed ? 'FAIL' : 'ok'} ${parts.length} parts, ${failed} failed | ${sum['frames, ']} frames, ${sum.restores} restores, ${sum['frames played']} frames played again, ${sum['with wrong']} with wrong buttons, ${sum.drawn} drawn, ${sum['frames upside']} upside down, ListTurn() ${sum.turns} times, ${sum.states} states as recorded`);
    return failed;
}
async function control() {
    const short = { FRAMES: 300 }, list = [ // recording, options, must it fail
        ['tour1.rec:0', { ...short }, 0], ['tour1.rec:0', { ...short, SPOIL: '0x02020F20' }, 1], ['tour1.rec:0', { ...short, SPOIL: '0x0600C000' }, 1],
        ['tour1.rec:0', { ...short, SPOIL: '0x030031BF' }, 1], ['tour1.rec:0', { ...short, SPOIL: '0x030035C0' }, 1], ['tour1.rec:0', { ...short, SPOIL: '0x030035EF' }, 1], ['tour1.rec:0', { ...short, SPOIL: '0x03003678' }, 1],
        ['tour1.rec:0', { ...short, SPOIL: '0x030031C0' }, 0], ['tour1.rec:0', { ...short, SPOIL: '0x030035BF' }, 0], ['tour1.rec:0', { ...short, SPOIL: '0x030035F0' }, 0], ['tour1.rec:0', { ...short, SPOIL: '0x0300366F' }, 0],
        ['turn1.rec:0', { FRAMES: 1600, TURNS: 1 }, 0], ['turn1.rec:0', { FRAMES: 1600, NOTURN: 1 }, 1],
    ];
    let bad = 0;
    await pool(list, async ([what, env, must]) => {
        const r = await go([what], env), right = r.code === must && (!must || /^FAIL .*differs at/.test(r.text)); // 2: the program itself is broken
        if (!right) bad++;
        console.log(right ? 'ok  ' : 'FAIL', must ? 'has to fail:' : 'has to pass:', what, JSON.stringify(env), '|', r.text.slice(0, 150));
    });
    console.log(bad ? `FAIL ${bad} controls` : `ok ${list.length} controls`);
    return bad;
}
(async () => {
    const args = process.argv.slice(2), bad = args[0] === 'control' ? await control() : await run(args.length ? args.map(Number) : [0, 1, 2, 3]);
    process.exit(bad ? 1 : 0);
})();
