// Who has paused: four consoles with the real game play the same inputs, each player pauses once, goes
// through the pages and leaves again; then rollbacks after a wrong guess about START.
//   port/locked.sh make -C port/ppu -f ../../ctr/test/pause.mk
//   node ctr/test/pause_test.js          PAUSE_BUILD: another build folder
'use strict';
const path = require('path');
process.env.WIDE_BUILD = process.env.PAUSE_BUILD || 'build/ppu/pause';
const { Wide, tasks } = require(path.resolve(__dirname, '../../port/ppu/test/wide.js'));
const NAMES = ['Bobby', 'WWWWWWWWWWWW', 'gjpqy', 'Kirby_Fan.77', 'i', 'MMMMMMMMMMMM', 'j', 'A', '____________', 'Ann Q.-0gjpq'];
const PAGE = ['area', 'world', 'help'], START = 8, SELECT = 4, R = 256;
let failed = 0;
const said = new Set();
function check(ok, what) { if (!ok && !said.has(what)) { said.add(what); failed++; if (failed < 30) console.log('FAIL', what); } }

async function open(slot, wide) {
    const c = await Wide.open(wide);
    c.start(15, slot, 1);
    c.slot = slot, c.wide = wide;
    c.m._PauseTestInit(0x1000000);
    c.text = NAMES.map((n) => { const p = c.m._malloc(16); for (let i = 0; i <= n.length; i++) c.m.HEAPU8[p + i] = n.charCodeAt(i) || 0; return p; });
    return c;
}
function progress(c) { // all maps found: A ZOOM, arrows, names of the ways out
    for (let i = 0; i < 32; i++) c.m.HEAPU32[(0x02028C10 >> 2) + i] = 1;
    [0xFF, 0x3FFF, 0x7FF, 0x3FF].forEach((v, i) => { c.m.HEAPU32[(0x02038970 >> 2) + i] = v; });
    for (let i = 0; i < 0x23E; i += 2) c.m.HEAPU16[0x02028CA0 + i >> 1] = 0xFFFF;
}
const step = (c, keys, cpu = 0) => c.frame(keys, cpu, 0);
function ask(c) {
    const p = c.m._PauseTestAsk();
    return p ? { who: c.u8(p), page: PAGE[c.u8(p + 1)], white: c.u8(p + 3), ink: c.u16(p + 4), edge: c.u16(p + 6) } : null;
}
function pixels(c) { const p = c.picture(), out = new Uint16Array(p.width * p.height); for (let y = 0; y < p.height; y++) out.set(c.m.HEAPU16.subarray((p.pixels >> 1) + y * p.stride, (p.pixels >> 1) + y * p.stride + p.width), y * p.width); return { w: p.width, h: p.height, px: out }; }

// Draws the name into the picture and looks at the difference: where it is, and what lies there.
function draw(c, name) {
    const before = pixels(c), hash = c.hash().total;
    c.m._PauseTestDraw(c.m._WideTestPicture(), c.text[name]);
    const after = pixels(c), box = { l: 999, t: 999, r: -1, b: -1, n: 0 }, on = [];
    check(c.hash().total === hash, 'drawing changes the state');
    for (let i = 0; i < after.px.length; i++) if (after.px[i] !== before.px[i]) {
        const x = i % after.w, y = i / after.w | 0;
        box.l = Math.min(box.l, x), box.r = Math.max(box.r, x), box.t = Math.min(box.t, y), box.b = Math.max(box.b, y), box.n++;
        on.push([x, y]);
    }
    return { box, on, before, after };
}
// What must stay free of it, in the pixels of the picture.
function fits(c, name, page, d) {
    const { box, on, after } = d, what = `${NAMES[name]} on the ${page} page, ${c.wide ? 'wide' : 'classic'}`;
    check(box.n > 0, 'nothing drawn: ' + what);
    check(box.l >= 8 && box.r < after.w - 8 && box.b < after.h, `too near the side: ${what} ${JSON.stringify(box)}`);
    const dx = c.wide ? 80 : 0;
    if (page === 'help') {
        const dy = c.wide ? 40 : 0;
        check(box.l - dx >= 46 && box.r - dx <= 142, `touches the dots of the bar: ${what} ${JSON.stringify(box)}`);
        check(box.t - dy >= 122 && box.b - dy <= 130, `touches the edge of the bar: ${what} ${JSON.stringify(box)}`);
        check(Math.abs((box.l + box.r) / 2 - dx - 93.5) <= 1.5, `off centre: ${what} ${JSON.stringify(box)}`);
        return;
    }
    const down = c.wide ? 72 : 0; // of the buttons
    const taken = [[10, 146, 95, 158]].concat(page === 'area' ? [[105, 146, 155, 158], [112, 133, 128, 147], [224, 72, 239, 88]] : []);
    for (const [l, t, r, b] of taken) check(!on.some(([x, y]) => x >= l + dx - 3 && x < r + dx + 3 && y >= t + down - 1 && y < b + down + 1), `over a button or arrow: ${what} ${JSON.stringify(box)}`);
    check(box.b <= 159 + down, `below the line: ${what} ${JSON.stringify(box)}`);
    if (page === 'world') // the lowest doors of the island, with their glow
        for (const [x, y] of [[52, 132], [84, 124], [132, 140], [172, 124], [212, 140]]) {
            const u = x + (c.wide ? 88 : 0), v = y + (c.wide ? 72 : 0);
            check(!on.some(([a, b]) => Math.abs(a - u) <= 5 && Math.abs(b - v) <= 5), `over the door at ${x},${y}: ${what}`);
        }
}

// A dark pixel of the page's own letters has the colour that the name gets, in every frame of every fade.
function sameInk(c, a) {
    const p = c.picture(), [x, y] = a.page === 'help' ? [48, 66] : [49, 148];
    const at = c.m.HEAPU16[(p.pixels >> 1) + (y + (c.wide ? a.page === 'help' ? 40 : 72 : 0)) * p.stride + x + (c.wide ? 80 : 0)];
    return (at & 0x7FFF) === a.ink;
}

async function everybody(wide) {
    const all = await Promise.all([0, 1, 2, 3].map((s) => open(s, wide)));
    const none = [0, 0, 0, 0], seen = {}, ink = { same: 0, other: 0 };
    let name = 0, frames = 0;
    const run = (keys, n, expect) => {
        for (let i = 0; i < n; i++) {
            for (const c of all) step(c, keys);
            frames++;
            const h = all.map((c) => c.hash().total);
            check(h.every((v) => v === h[0]), 'the consoles are apart');
            for (const c of all) {
                const a = ask(c);
                if (expect !== undefined) check(expect === null || expect === c.slot ? a === null : a && a.who === expect, `slot ${c.slot}: ${a && a.who} instead of ${expect}, frame ${frames}`);
                if (!a) continue;
                sameInk(c, a) ? ink.same++ : ink.other++;
                if (a.white || i % 40) continue;
                seen[a.page] = (seen[a.page] || 0) + 1;
                const d = draw(c, name);
                fits(c, name, a.page, d);
                name = (name + 1) % NAMES.length;
            }
        }
    };
    const press = (slot, k) => none.map((v, s) => s === slot ? k : 0);
    run(none, 400, null);
    all.forEach(progress);
    for (let p = 0; p < 4; p++) {
        run(press(p, START), 2, null);
        run(none, 32, null);            // the fade: nothing yet
        run(none, 90, undefined);
        run(none, 60, p);
        const other = (p + 1) % 4;
        for (let k = 0; k < 3; k++) {   // somebody else turns the pages
            run(press(other, SELECT), 2, p);
            run(none, 90, undefined);
            run(none, 300, p);
        }
        run(press(p, SELECT), 2, p);
        run(none, 60, p);
        run(press(other, R), 2, p);
        run(none, 90, p);
        run(press(other, 2), 4, p);     // B of somebody else does nothing
        run(none, 60, p);
        run(press(p, START), 2, undefined);
        run(none, 60, undefined);
        run(none, 120, null);
    }
    check(seen.area > 20 && seen.world > 20 && seen.help > 20, 'not all pages seen: ' + JSON.stringify(seen));
    check(ink.other === 0, `colour of the letters: ${ink.other} of ${ink.same + ink.other} pictures differ`);
    console.log(wide ? 'wide:   ' : 'classic:', frames, 'frames on 4 consoles, names looked at', JSON.stringify(seen), 'colours compared', ink.same + ink.other);
}

// `truth` and `guess`: frame -> buttons. The guess runs `depth` frames, then the state goes back and the truth is played.
async function rollback(label, truth, guess, depth, who) {
    const [a, b] = await Promise.all([open(0, 1), open(0, 1)]);
    for (let f = 0; f < 400; f++) step(a, [0, 0, 0, 0]), step(b, [0, 0, 0, 0]);
    const at = b.save();
    let named = 0;
    for (let f = 0; f < depth; f++) { step(b, guess(f)); named += ask(b) !== null; }
    check(!named, label + ': a name from a guess');
    b.load(at);
    for (let f = 0; f < 160; f++) {
        step(a, truth(f)), step(b, truth(f));
        const x = ask(a), y = ask(b);
        check(JSON.stringify(x) === JSON.stringify(y), `${label}: other answer after a rollback, frame ${f}`);
        if (f === 150) {
            check(who === null ? !y : y && y.who === who, `${label}: ${y && y.who} instead of ${who}`);
            if (y) draw(a, 0), draw(b, 0);
            check(Buffer.compare(Buffer.from(pixels(a).px.buffer), Buffer.from(pixels(b).px.buffer)) === 0, label + ': other picture after a rollback');
        }
    }
    console.log('rollback:', label);
}

// The player who paused drops out: the CPU takes over, which closes the page, and no name stays behind.
async function dropsOut() {
    const c = await open(0, 1);
    const run = (k, n, cpu) => { for (let i = 0; i < n; i++) step(c, k, cpu); };
    run([0, 0, 0, 0], 400), run([0, 0, START, 0], 2), run([0, 0, 0, 0], 100);
    check(ask(c) && ask(c).who === 2, 'before dropping out');
    run([0, 0, 0, 0], 120, 4);
    check(ask(c) === null, 'a name stays after its player dropped out');
}

// The world map also opens by itself, when a new way is found. Who paused last has nothing to do with that.
async function notAPause() {
    const c = await open(0, 1);
    for (let f = 0; f < 540; f++) step(c, [0, f >= 400 && f < 402 ? START : 0, 0, 0]);
    const at = tasks(c).find((t) => t.t === c.u32(0x0203AD4C)).p + 8;
    check(ask(c) && c.u16(at) === 0, 'the screen of a pause');
    c.m.HEAPU16[at >> 1] = 10;
    check(ask(c) === null, 'a name on a map that nobody opened');
}

(async () => {
    const press = (slot, from) => (f) => [0, 1, 2, 3].map((s) => s === slot && f >= from && f < from + 2 ? START : 0);
    await everybody(1);
    await everybody(0);
    await rollback('player 2 paused, not player 3', press(1, 2), press(2, 0), 12, 1);
    await rollback('nobody paused', () => [0, 0, 0, 0], press(3, 0), 12, null);
    await rollback('player 4 was first', (f) => press(3, 1)(f).map((v, s) => v | press(1, 3)(f)[s]), press(1, 3), 12, 3);
    await dropsOut();
    await notAPause();
    console.log(failed ? 'FAIL' : 'ok', 'pause names:', failed, 'faults');
    process.exitCode = failed ? 1 : 0;
})();
