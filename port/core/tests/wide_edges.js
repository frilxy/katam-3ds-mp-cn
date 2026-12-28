// Things that belong together stay together in the wide picture, on the screens without a room. The wide view moves the
// sprites there one by one, so that they come and go at the edges of the larger picture. Where the game moves two pictures as
// one, a thing and its shine for example, both have to be moved alike.
//   node wide_edges.js [part ...]     parts as in port/ppu/test/screens.js; without one: all, two at a time
// Needs the build of port/ppu/test/screens.mk.
'use strict';
const path = require('path'), { spawn } = require('child_process');
const { PARTS, isRoom } = require('../../ppu/test/screens.js');
const NEAR = 24, STEPS = 3, REST = 8; // pixels apart in the original; steps that both take alike; frames that one of them may not be drawn, as a shine blinks

// Each is a thing of its own, and the picture spreads them on purpose. Two of the same kind always are: stars of a trail,
// Kirbys, letters. [screen or 0, kind, kind], looked at in pictures.
const APART = [
    ['1e20a8f6', '', ''], ['2ef56f33', '', ''], // the parade of the intro: everybody walks for himself
    ['eb1e7e00', '1', '33'], // two Kirbys in the menu
    ['8ea2312c', '2c3', '2d3'], // the pieces of the mirror on their ways
];
const apart = (id, a, b) => a === b || APART.some((r) => r[0] === id && (!r[1] || r[1] === a && r[2] === b || r[1] === b && r[2] === a));

async function run(name) {
    const part = PARTS[name], c = await part.open(), m = c.m, info = m._malloc(32), bad = new Map(), s16 = (a) => m.HEAPU16[a >> 1] << 16 >> 16;
    let pairs = 0, frames = 0, together = new Map(), id = 0;
    for (let f = 0; f < part.frames; f++) {
        if (part.before) part.before(c, f);
        c.frame([part.keys(f), 0, 0, 0], part.cpu || 0, f >= part.from ? 0 : 1);
        if (f < part.from) continue;
        if (isRoom(c)) { together = new Map(); continue; }
        const list = m._ScreensTrace(info), n = m.HEAP32[info >> 2], now = new Map(), layout = m._ScreensLayout() >>> 0;
        if (layout !== id) { id = layout; together = new Map(); }
        for (let i = 0; i < n; i++) {
            const e = m.HEAP32.subarray(list + i * 20 >> 2, (list + i * 20 >> 2) + 5), a = e[0];
            if (!e[3]) continue;
            const at = e[3] === 2 ? a : c.u32(a - 4) >>> 0;
            now.set(at, { at, what: `${c.u16(a + 12).toString(16)}.${m.HEAPU8[a + 26]}`, x: s16(a + 16), y: s16(a + 18), dx: e[1], dy: e[2] });
        }
        frames++;
        const all = [...now.values()];
        for (let i = 0; i < all.length; i++) for (let j = i + 1; j < all.length; j++) {
            const a = all[i], b = all[j], key = a.at * 4294967296 + b.at, ox = b.x - a.x, oy = b.y - a.y, was = together.get(key);
            if (Math.abs(ox) > NEAR || Math.abs(oy) > NEAR) { together.delete(key); continue; }
            const alike = was && f - was.f <= REST && was.ox === ox && was.oy === oy, still = alike && was.x === a.x && was.y === a.y;
            const t = { f, ox, oy, x: a.x, y: a.y, n: alike ? was.n + !still : 0 };
            together.set(key, t);
            if (t.n < STEPS || still) continue;
            pairs++;
            const off = Math.max(Math.abs(a.dx - b.dx), Math.abs(a.dy - b.dy));
            // Not when both are still far outside of the picture.
            if (off < 2 || apart(id.toString(16), a.what.split('.')[0], b.what.split('.')[0]) || [a, b].every((s) => s.x + s.dx < -32 || s.x + s.dx > 432 || s.y + s.dy < -32 || s.y + s.dy > 272)) continue;
            const what = `${id.toString(16)}: ${[a.what, b.what].sort().join(' and ')}`, w = bad.get(what) || { off: 0, n: 0 };
            w.n++;
            if (off > w.off) { w.off = off; w.text = `${off} pixels apart from each other in frame ${f}, ${a.what} at ${a.x},${a.y} is drawn at ${a.x + a.dx},${a.y + a.dy}, ${b.what} at ${b.x},${b.y} at ${b.x + b.dx},${b.y + b.dy}`; }
            bad.set(what, w);
        }
    }
    for (const [what, w] of bad) console.log(`  ${what}, ${w.n} frames: ${w.text}`);
    console.log(bad.size ? 'FAIL' : 'ok', `${name}: ${frames} frames on screens, ${pairs} times two pictures that move as one`);
    return bad.size;
}

(async () => {
    const args = process.argv.slice(2);
    if (args.length) { let bad = 0; for (const a of args) bad += await run(a); process.exitCode = bad ? 1 : 0; return; }
    const todo = Object.keys(PARTS); let failed = 0;
    const next = () => { const a = todo.shift(); return a && new Promise((done) => spawn(process.execPath, [__filename, a], { stdio: 'inherit' }).on('exit', (e) => { failed += e ? 1 : 0; done(next()); })); };
    await Promise.all([next(), next()]);
    console.log(failed ? `FAIL: ${failed} parts` : 'ok: all screens');
    process.exitCode = failed ? 1 : 0;
})();
