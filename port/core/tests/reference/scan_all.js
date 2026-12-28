// Plays many scenes on both machines and checks every load and store of ours (SCAN=1, see scan.js). Fails on
// any difference and on any access to memory that the console does not have; address 0 and up counts as that.
//   KATAM_CORE=<build> node scan_all.js [scene.seed.frames[.players[.slot]] ...]      JOBS=3 processes at a time
'use strict';
const { spawn } = require('child_process');
const path = require('path');
const LIST = `gone.1.9000 gone.2.14000 gone.3.14000 fights2.7.59000 fights2.11.45000 stages.5.48000 stages.9.48000 stages.42.60000
    endurance.1.60000 endurance.3.30000 abilities.1.38000 abilities.3.38000 enemies.2.62000 enemies.3.62000 enemies.4.62000
    partners.1.40000 partners.11.40000 gaps.1.42000 gaps.2.42000 chests.1.45000 ending.5.40000 collection.4.20000
    ground.1.12000 aim.9.18000 opening.1.30000 stars.1.20000 full.1.40000 demo.1.20000
    together.1.24000.4 together.5.24000.2.1 together.6.24000.3.2 together.7.24000.4.3 lost.1.32000.4 lost.2.32000.3.1
    stars.1.32000.4 stars.2.32000.2.1 stars.3.32000.3 gaps.1.42000.4 chests.1.30000.4 bosses.1.60000.4.1 stages.42.60000.4
    dark.1.30000.4 dark.2.30000.2.1 ending.5.40000.4 fights2.7.59000.4 things.1.40000.4 enemies.2.62000.4 abilities.1.38000.4
    rare.1.19000.4 mirrors.1.12000.4 stages.10.14000.3`;
const jobs = process.argv.length > 2 ? process.argv.slice(2) : LIST.split(/\s+/);
const places = new Map(); // where the original itself goes outside memory
let next = 0, bad = 0, left = jobs.length;
function start() {
    if (next >= jobs.length) return;
    const job = jobs[next++], out = [];
    const p = spawn(process.execPath, [path.join(__dirname, 'scenes.js'), ...job.split('.').slice(0, 3)], { env: { ...process.env, SCAN: '1', PLAYERS: job.split('.')[3] || '', SLOT: job.split('.')[4] || '' } });
    for (const s of [p.stdout, p.stderr]) s.on('data', (d) => out.push(d));
    p.on('close', (code) => {
        if (code) bad++;
        console.log(code ? 'FAIL' : 'ok  ', job);
        for (const l of Buffer.concat(out).toString().split('\n')) {
            if (code && /^(frame|picture|memory: |the session parts|.*Error)/.test(l)) console.log('    ' + l.slice(0, 240));
            const m = /^original outside memory: (\w+ \S+) at (\S+) x\d+ (.*)/.exec(l);
            if (m && !places.has(m[1])) places.set(m[1], m[2] + ', ' + job + ' ' + m[3]);
        }
        left--;
        if (left) start(); else { for (const e of [...places].sort()) console.log('the original:', e.join(' at ')); console.log(bad ? bad + ' of ' + jobs.length + ' failed' : 'all ' + jobs.length + ' ok'); process.exit(bad ? 1 : 0); }
    });
}
for (let i = 0; i < (+process.env.JOBS || 3); i++) start();
