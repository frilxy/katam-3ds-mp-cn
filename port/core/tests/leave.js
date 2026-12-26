// A player leaves while the game waits for their buttons: the pause menu they opened, the choice after
// their last life, and a call for help that nobody answers. The game must go on, equally in every view.
//   node leave.js [seed]
'use strict';
const { Core, tasks, fn } = require('./core.js');
const seed = +(process.argv[2] || 5), KIRBY = 0x02020EE0, SIZE = 0x1A8, LINE = 0x02021580;
const CHOICE = 'sub_080502E0', CALL = 'sub_08057E08';
let failed = false;

async function run(what, who, frames) {
    const c = [await Core.open(), await Core.open()], k0 = KIRBY + who * SIZE;
    c.forEach((x, i) => x.start(15, i * 2, seed));
    let seen = 0, left = 0, done = 0, differ = 0;
    for (let f = 1; f <= frames && !(done && f > done + 300); f++) {
        const keys = [0, 0, 0, 0], state = fn(c[0].u32(k0 + 0x78) >>> 0);
        if (what === 'menu') {
            if (f >= 600 && f < 640 && f % 20 < 4) keys[who] = 8;
            const open = tasks(c[0]).some((t) => fn(t.main) === 'PauseMenuMain');
            if (open && !seen) { seen = f; left = f + 15; }
            if (seen && !open && !done) done = f;
        } else {
            for (const x of c) if (f >= 300 && !seen) { x.m.HEAPU8[k0 + 0x102] = 0; if (f === 300) x.m.HEAPU8[k0 + 0x100] = 0; }
            if (state === CHOICE && !seen) seen = f;
            if (what === 'call' && seen && f >= seen + 40 && f < seen + 44) keys[who] = 1;
            if (what === 'choice' && seen && !left) left = seen + 30;
            if (what === 'call' && state === CALL && !left) left = f + 100;
            if (left && f > left && c[0].u8(k0 + 0x100) && c[0].u8(LINE) === 0xFF && !done) done = f;
        }
        for (const x of c) x.frame(keys, left && f >= left ? 1 << who : 0, 1);
        differ += c[0].hash().total !== c[1].hash().total;
    }
    const ok = left && done && !differ;
    failed = failed || !ok;
    console.log(ok ? 'ok' : 'FAIL', what, 'slot', who, 'leaves in frame', left || 'never', 'goes on in', done || 'never', '| frames that differ', differ);
}
(async () => {
    for (const who of [0, 1, 3]) await run('menu', who, 2000);
    await run('choice', 1, 4000);
    await run('call', 2, 4000);
    process.exit(failed ? 1 : 0);
})();
