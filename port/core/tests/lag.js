// No frame may be skipped: on a GBA a VRAM queue too long for one VBlank makes the main loop
// spend its next turn on nothing else. The same run with a tiny limit shows that this is seen.
//   node lag.js [seed] [frames]
'use strict';
const { Core, players, tourist, doors, offline, tasks, fn } = require('./core.js');
const [seed = 1, frames = 20000] = process.argv.slice(2).map(Number);
const QUEUE = 0x030035D4; // 0xFF: drained

// Opens the pause menu every 700 frames and turns its pages: help, area map, world map.
function menus() {
    let f = 0;
    return (k) => {
        const t = f++ % 700;
        if (t < 400) return k;
        if (t < 440) return [t % 20 < 4 ? 8 : 0, 0, 0, 0];
        if (t < 640) return [t % 40 < 4 ? [4, 0x100, 0x200, 0x10, 0x20][(f / 40 | 0) % 5] : 0, 0, 0, 0];
        return [t % 20 < 4 ? 2 : 0, 0, 0, 0];
    };
}
// From the title through the menu into one of the three sub-games, then random buttons.
function subgame(n) {
    const taps = [[200, 1], [320, 0x80], [380, 1], [440, n > 0 ? 0x80 : 0], [470, n > 1 ? 0x80 : 0], [520, 1], [600, 1]], p = players(seed);
    let f = -1;
    return () => {
        f++;
        if (f < 165) return [f % 12 < 3 ? (f % 240 < 12 ? 8 : 1) : 0, 0, 0, 0];
        if (f < 760) return [(taps.find(([a]) => f >= a && f < a + 4) || [0, 0])[1], 0, 0, 0];
        return [p()[0] & ~12, 0, 0, 0];
    };
}
const seen = new Set();

async function run(mask, count, limit, pause, sub = -1) {
    const c = await Core.open();
    if (mask) c.start(mask, seed & 3, seed);
    if (limit) c.m._NodeVBlankBudget(limit);
    const next = sub >= 0 ? subgame(sub) : mask ? players(seed) : offline(seed), menu = menus(), tour = tourist(seed, doors(c));
    let skipped = 0;
    for (let f = 1; f <= count; f++) {
        let k = next();
        if (sub < 0 && (mask || f > 2600)) { tour([c]); if (pause) k = menu(k); }
        c.frame(k);
        if (pause || sub >= 0) for (const t of tasks(c)) seen.add(fn(t.main));
        skipped += c.u8(QUEUE) !== 0xFF;
    }
    return skipped;
}
(async () => {
    const one = await run(0, frames), four = await run(15, frames), limited = await run(15, 2000, 512);
    const paused = await run(0, frames, 0, true) + await run(15, frames, 0, true);
    let games = 0;
    for (let i = 0; i < 3; i++) games += await run(0, 4000, 0, false, i);
    const missing = ['HelpMenuMain', 'AreaMapMain', 'WorldMapPauseMain'].filter((x) => !seen.has(x));
    const ok = !one && !four && !paused && !games && limited > 0 && !missing.length;
    console.log(ok ? 'ok' : 'FAIL', 'seed', seed, frames, 'frames: skipped', one, 'alone,', four, 'in a session,', paused, 'with the pause menu,', games, 'in the sub-games;', limited, 'of 2000 with a limit of 512 bytes', missing.length ? 'not reached: ' + missing.join() : '');
    if (process.argv[4]) console.log([...seen].join(' '));
    process.exit(ok ? 0 : 1);
})();
