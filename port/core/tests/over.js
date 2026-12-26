// How a session ends: the ending after the last form of Dark Mind, with and without 100 percent, and a game over.
// Two views, one of which guesses wrong and rolls back, must report the end in the same frame, not
// before, and leave a save that loads. When all players run out of lives in the last fight, play goes on.
//   node over.js [seed]
'use strict';
const { Core, tasks, fn, offline, players } = require('./core.js');
const seed = +(process.argv[2] || 3), KIRBY = 0x02020EE0, SIZE = 0x1A8, MODE = 0x0203AD10, STATE = 0x0203AD2C;
const LISTS = 0x08d637ac, PROPS = 0x089331ac, LAST_FORM = 0x51, DEPTH = 12, READY = 2600, inRom = (a) => a >= 0x08000000 && a < 0x09000000;
const kirby = (i, o) => KIRBY + i * SIZE + o, index = (name) => { let i = 1; while (i < 8000 && fn(i) !== name) i++; return i; };
const FULL = index('sub_0814ED78');

function lastFight(c) { // no door leads there
    for (let q = 0; q < 983; q++) {
        const at = c.u16(PROPS + q * 0x28 + 0x20), a = at < 287 ? c.u32(LISTS + at * 4) >>> 0 : 0;
        if (!inRom(a)) continue;
        for (let o = c.u32(a) >>> 0, n = 0; inRom(o) && n < 200 && c.u8(o + 1); n++, o += c.u8(o + 1))
            if (c.u8(o + 12) === LAST_FORM) return [q, c.u16(o + 6) >> 4, c.u16(o + 8) >> 4];
    }
}
// Changes the game's memory; depends on its state and the frame only, so a replay does the same.
function steer(x, what, f, room, now) {
    const h = x.m.HEAPU8, w = x.m.HEAPU16, all = (o, v) => { for (let i = 0; i < 4; i++) h[kirby(i, o)] = v; };
    if (what === 'boss endurance') { // its game over; a session never plays that mode
        if (f >= 300 && f < 500) { w[MODE >> 1] |= 4; all(0x102, 0); if (f === 300) all(0x100, 0); }
        return;
    }
    if (f > 60 && f < 1700 && f % 200 === 1 && x.u16(kirby(0, 0x60)) !== room[0]) for (let i = 0; i < 4; i++) x.m._NodeWarp(i, ...room);
    if (f < 1800) all(0x100, 6);
    if (what === 'all lost') { if (f >= 1800 && f < 1802) { all(0x102, 0); all(0x100, 0); } return; }
    if (f === 1801) for (const t of tasks(x)) if (fn(t.main) === 'ObjectMain' && x.u8(t.p + 0x82) === LAST_FORM) { w[t.p + 0x80 >> 1] = 0; now.beaten = f; }
    if (/^full/.test(what)) // on to the screen for 100 percent instead of the title
        for (const t of tasks(x)) if (fn(t.main) === 'sub_0814EF9C' && fn(x.u32(t.p + 4)) === 'sub_0814F20C' && !x.full) { x.full = true; x.m.HEAPU32[t.p + 4 >> 2] = FULL; }
}
async function loads(sram) { // the file menu must find a game in it
    const progress = async (s) => { const d = await Core.open(s), k = offline(seed); for (let f = 1; f < READY; f++) d.frame(k(), 0, 3); return [d.u32(STATE), Buffer.from(d.m.HEAPU8.slice(0x02028CA0, 0x02028EE0)).toString('hex')].join(); };
    return await progress(sram) !== await progress();
}
async function run(what, mask, leaves, frames) {
    const c = [await Core.open(), await Core.open()], room = lastFight(c[0]), over = [0, 0], wrong = players(seed + 1000), now = {};
    const slots = [0, 1, 2, 3].filter((i) => mask >> i & 1), gone = slots[1], presser = slots[slots.length - 1] === gone ? slots[0] : slots[slots.length - 1];
    c.forEach((x, i) => x.start(mask, i ? slots[slots.length - 1] : 0, seed));
    const at = c[1].save();
    let differ = 0, waits = 0, sram = null, rolled = 0;
    const input = (f) => {
        const k = [0, 0, 0, 0], left = leaves && (waits ? f > waits + 100 : what !== 'full ending' && f > 1000);
        if (waits && f > waits + 100 && f < waits + 300 && f % 20 < 4) k[gone] = left ? 1 : 0; // buttons of one who left do nothing
        if (waits && f >= waits + 600 && f % 40 < 4) k[presser] = 1;
        if (what === 'skipped ending' && now.beaten && f % 60 < 4) k[presser] = 1;
        return [k, 15 & ~mask | (left ? 1 << gone : 0)];
    };
    for (let f = 1; f <= frames && !(over[0] && f > over[0] + 300); f++) {
        for (const x of c) steer(x, what, f, room, now);
        const [k, cpu] = input(f);
        if (f % 5 === 0) {
            c[1].save(at);
            for (let i = 0; i < DEPTH; i++) c[1].frame(wrong().map((v) => f % 2 ? v | 9 : v), 15 & ~mask, 3);
            c[1].load(at);
            rolled++;
        }
        for (const x of c) x.frame(k, cpu, 1);
        c.forEach((x, i) => { if (!over[i] && x.m._KatamSessionOver()) over[i] = f; });
        if (what === 'full ending' && !waits) for (const t of tasks(c[0])) if (fn(t.main) === 'sub_0814EF9C' && fn(c[0].u32(t.p + 4)) === 'sub_0814F190') waits = f;
        if (over[0] === f) sram = Buffer.from(c[0].bytes('sram'));
        if (!over[0] || over[0] === f) differ += c[0].hash().total !== c[1].hash().total || !Buffer.from(c[0].bytes('sram')).equals(c[1].bytes('sram'));
    }
    const lives = slots.map((i) => (c[0].u8(kirby(i, 0x100)) << 24 >> 24) + '/' + c[0].u8(kirby(i, 0x102))).join(' ');
    const goesOn = what === 'all lost', bad = [];
    if (goesOn ? over[0] : !over[0] || over[0] !== over[1]) bad.push('over in frame ' + over.join('/'));
    if (goesOn && slots.some((i) => c[0].u8(kirby(i, 0x100)) << 24 <= 0)) bad.push('somebody stays dead');
    if (differ) bad.push(differ + ' frames differ');
    if (what === 'full ending' && !(waits && over[0] > waits + 600)) bad.push('did not wait for a player');
    if (!goesOn && what !== 'boss endurance') {
        if (!sram.equals(c[0].bytes('sram'))) bad.push('the save changes afterwards');
        if (!await loads(sram)) bad.push('the save does not load');
    }
    console.log(bad.length ? 'FAIL' : 'ok', what + ',', slots.length, 'players' + (leaves ? ', one leaves,' : ','),
        goesOn ? 'goes on, health/lives ' + lives : 'over in frame ' + over[0] + (waits ? ', waited from ' + waits : ''), '|', rolled, 'rollbacks', bad.join(', '));
    return !bad.length;
}
(async () => {
    let ok = true;
    for (const [what, frames] of [['all lost', 5000], ['boss endurance', 3000], ['ending', 20000], ['skipped ending', 20000], ['full ending', 20000]])
        for (const mask of [3, 15]) for (const leaves of [false, true]) ok = await run(what, mask, leaves, frames) && ok;
    process.exit(ok ? 0 : 1);
})();
