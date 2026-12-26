// Straight joins around the original screen: long upright or level lines where the picture steps from one
// colour to another, while beside the line it does not. It looks at every line outside the original screen and
// at its border, so also at the edge of each piece that stands there.
//   node port/ppu/test/screens_joins.js [part ...]     the worst places of all parts of screens.js, by score
//   SHEET=file ...                                     and what they look like
// The score is the sum of all steps along the line. Three pixels at each side that also stand like that in the
// original's own picture do not count: that is a line of the artwork (a bar, a card, a window). `inside` says how
// high such lines are there.
'use strict';
const W = 400, H = 240, X0 = 80, Y0 = 40;
const LEAST = 6, LONG = 12; // a step that can be seen, of 255; how long a line has to be

const at6 = (rgb, w, x, y, dx, dy) => { let h = 0; for (let i = 0; i < 6; i++) { const p = ((y + dy * i) * w + x + dx * i) * 3; h = Math.imul(h ^ (rgb[p] << 16 | rgb[p + 1] << 8 | rgb[p + 2]), 0x01000193) ^ h >>> 15; } return h; };
// All rows and columns of six pixels of the original's picture, 240 * 160, and in how many lines on end each stands
// like that at most: clouds of plain colours have no long straight edges.
function strips(rgb, to = [new Map(), new Map()]) {
    for (const up of [0, 1]) for (let at = 0; at <= (up ? 154 : 234); at++) for (let i = 0, last = 0, n = 0; i < (up ? 240 : 160); i++) {
        const h = up ? at6(rgb, 240, i, at, 0, 1) : at6(rgb, 240, at, i, 1, 0);
        n = h === last ? n + 1 : 1; last = h;
        if (n > (to[up].get(h) || 0)) to[up].set(h, n);
    }
    return to;
}
// rgb: W * H * 3; mx, my: how far the original's picture is from the middle; known: of strips()
function joins(rgb, known, mx = 0, my = 0) {
    const sum = [0, 1, 2].map((k) => { const s = new Int32Array((W + 1) * (H + 1)); for (let y = 0; y < H; y++) for (let x = 0, r = 0; x < W; x++) { r += rgb[(y * W + x) * 3 + k]; s[(y + 1) * (W + 1) + x + 1] = s[y * (W + 1) + x + 1] + r; } return s; });
    const mean = (k, x, y, w, h) => { const s = sum[k], a = y * (W + 1) + x, b = (y + h) * (W + 1) + x; return (s[b + w] - s[b] - s[a + w] + s[a]) / (w * h); };
    const out = [];
    let inside = 0;
    const x0 = X0 + mx, y0 = Y0 + my, x1 = x0 + 240, y1 = y0 + 160;
    for (const up of [true, false]) {
        const far = up ? W : H, along = up ? H : W;
        for (let at = 6; at <= far - 6; at++) {
            let run = null;
            const end = () => { if (run && run.to - run.from >= LONG) { if (run.own) inside = Math.max(inside, run.score); else out.push(run); } run = null; };
            for (let i = 0, gap = 0, last = 0, same = 0; i < along; i++) {
                const own = up ? at > x0 + 2 && at < x1 - 2 && i >= y0 && i < y1 : at > y0 + 2 && at < y1 - 2 && i >= x0 && i < x1;
                if (run && run.own !== own) end();
                let step = 0, beside = 0;
                for (let k = 0; k < 3; k++) { // three pixels at each side of the line, and three more
                    const m = (d) => up ? mean(k, at + d, i, 3, 1) : mean(k, i, at + d, 1, 3), a = m(-6), b = m(-3), c = m(0), d = m(3);
                    step = Math.max(step, Math.abs(b - c)); beside = Math.max(beside, Math.abs(a - b), Math.abs(c - d));
                }
                let e = Math.min(step - beside, 60);
                if (!own && e >= LEAST) {
                    const h = up ? at6(rgb, W, at - 3, i, 1, 0) : at6(rgb, W, i, at - 3, 0, 1);
                    same = h === last ? same + 1 : 1; last = h;
                    const n = known[up ? 0 : 1].get(h) || 0;
                    if (n && same <= n + 1) e = 0;
                    else if (n && same === n + 2) { e *= same; if (!run) run = { up, at, from: i - same + 1, to: i, score: 0, own }; else run.from = Math.min(run.from, i - same + 1); }
                } else same = 0;
                if (e >= LEAST) { if (!run) run = { up, at, from: i, to: i + 1, score: 0, own }; run.to = i + 1; run.score += e; gap = 0; } else if (run && ++gap > 2) end();
            }
            end();
        }
    }
    // The same line, one or two pixels further, is no other one.
    out.sort((a, b) => b.score - a.score);
    const keep = [];
    for (const r of out) if (!keep.some((k) => k.up === r.up && Math.abs(k.at - r.at) < 4 && r.from < k.to && r.to > k.from)) keep.push(r);
    return { list: keep, inside };
}
module.exports = { joins, strips };

if (require.main === module) (async () => {
    const fs = require('fs'), { spawn } = require('child_process'), { PARTS, SAID, isRoom, sheet } = require('./screens.js');
    const note = (name) => require('path').join(__dirname, '../../../build/ppu/joins-' + name + '.json'); // from one process to the other
    if (process.argv[2] === '--one') {
        const name = process.argv[3], part = PARTS[name], c = await part.open(), best = new Map(), seen = new Map(), known = new Map();
        for (let f = 0; f < part.frames; f++) {
            if (part.before) part.before(c, f);
            const look = f >= part.from && f % 12 === 0;
            c.frame([part.keys(f), 0, 0, 0], part.cpu || 0, look ? 0 : 1);
            if (!look || isRoom(c)) continue;
            const id = (c.m._ScreensLayout() >>> 0).toString(16), n = (seen.get(id) || 0) + 1; seen.set(id, n);
            if (n > 10 && n % 8) continue;
            const q = c.picture(); if (q.width !== W) continue;
            const rgb = c.rgb(q.pixels, W, H, q.stride), [mx, my] = (SAID[id] && SAID[id].at) || [0, 0], of = known.get(id) || strips(Buffer.alloc(240 * 160 * 3));
            known.set(id, strips(c.rgb(c.m._WideTestClassic(), 240, 160), of));
            const r = joins(rgb, of, mx, my);
            for (const j of r.list.slice(0, 12)) {
                const k = `${id} ${j.up ? 'x' : 'y'} ${j.at >> 2}`, o = best.get(k);
                if (!o || o.score < j.score) best.set(k, { ...j, id, f, name, inside: r.inside, rgb: Buffer.from(rgb).toString('base64') });
            }
        }
        const l = [...best.values()].sort((a, b) => b.score - a.score).slice(0, 12);
        fs.writeFileSync(note(name), JSON.stringify(l));
        process.exit(0);
    }
    const ask = process.argv.slice(2), todo = ask.length ? ask : Object.keys(PARTS), all = [], count = todo.length;
    const next = () => { const a = todo.shift(); return a && new Promise((done) => { const p = spawn(process.execPath, [__filename, '--one', a], { stdio: 'inherit' }); p.on('close', () => { if (fs.existsSync(note(a))) { all.push(...JSON.parse(fs.readFileSync(note(a)))); fs.unlinkSync(note(a)); } done(next()); }); }); };
    await Promise.all([next(), next()]);
    all.sort((a, b) => b.score - a.score);
    const list = [], some = +process.env.MOST || 20; // each place of a layout once
    for (const j of all) if (list.length < some && !list.some((k) => k.id === j.id && k.up === j.up && Math.abs(k.at - j.at) < 6)) list.push(j);
    console.log(`the worst ${list.length} places of ${count} parts\nscore inside  layout    line       from   to  part, frame`);
    for (const j of list) console.log(String(j.score | 0).padStart(5), String(j.inside | 0).padStart(6), '', j.id.padEnd(9), (j.up ? 'x' : 'y'), String(j.at).padStart(4), String(j.from).padStart(8), String(j.to).padStart(4), '', j.name, j.f);
    if (process.env.SHEET) sheet(process.env.SHEET, list.map((j) => { // with a mark at both ends of the line
        const p = Buffer.from(j.rgb, 'base64'), dot = (x, y) => { if (x >= 0 && y >= 0 && x < W && y < H) p.set([255, 0, 0], (y * W + x) * 3); };
        for (const [i, s] of [[j.from, -1], [j.to, 1]]) for (let k = 1; k < 6; k++) for (let a = -1; a < 1; a++) j.up ? dot(j.at + a, i + s * k) : dot(i + s * k, j.at + a);
        return p;
    }), 4);
})();
