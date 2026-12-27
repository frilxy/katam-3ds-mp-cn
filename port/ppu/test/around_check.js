// Checks what ppu_wide_around.c really puts around every small room, without the program that made the table.
//   node around_check.js FOLDER [before.json]   FOLDER has around.js, see around.mk. LIST=file: all findings as JSON
// Findings that someone has looked at large and found right are in around_seen.json, with the tiles there: when the
// table changes at such a place it counts as new. SEEN=write puts all present ones there; only after looking.
// For each room, over all that any camera position shows:
//   joints      (mirrored pieces: against the same groups mirrored) every group of 2 * 2 tiles that has a new tile in it, or one that the original never shows, against
//               the groups in the parts of real rooms with the same tiles that the original shows
//   cuts        straight lines on the tile grid, 16 pixels and longer, where the colours jump more than they ever
//               do between tiles that are neighbours in a real room
//   ends        see around_ends.js
//   holes       one to four empty tiles with something all around them, and smaller ones between tiles that no room has like this
//   gone        joints with blocks of the room's edge that can go, when they are gone: what is there then comes from the game
//   bands       layers of the ground that go on higher or lower outside
//   air         something small that touches nothing
//   ledges      one-way platforms that are not the continuation of one of the room's
//   dangerous   things that hurt, though the game calls them plain ground
//   forbidden   blocks that look like stars, bombs, metal blocks, ladders, spikes and the like, and doors
//   solid       places that objects go behind, though there is no ground
//   own         blocks of the room itself that are drawn differently: only plain ground, and each one in the list
//   again       how much of it is the same again at a short distance; for comparison the same number for the
//               ground in large rooms, and for what was drawn before
'use strict';
const fs = require('fs'), path = require('path');
const R = require('./around_rom.js');
const F = require('./around_fill.js'), { ends } = require('./around_ends.js');
const SEEN = path.join(__dirname, 'around_seen.json'), seen = fs.existsSync(SEEN) ? JSON.parse(fs.readFileSync(SEEN)) : {};
const fills = new Map();
const [folder, before] = process.argv.slice(2);
const old = before ? JSON.parse(fs.readFileSync(before)) : null;

const rooms = [];
for (let i = 0; i < 983; i++) { try { const r = R.room(i); if (r.w) rooms.push(r); } catch (e) { /* none */ } }
const small = rooms.filter((r) => (r.w * 8 < 416 || r.h * 8 < 288) && ![918, 919].includes(r.id) && (!process.env.ONLY || process.env.ONLY.split(',').includes(String(r.id)))); // ONLY=rooms

// A tile by what it looks like.
const names = new Map();
function name(r, e) {
    const key = r.tilesAt * 65536 + e;
    let n = names.get(key);
    if (n === undefined) {
        n = '';
        for (let i = 0; i < 64; i++) {
            const x = i & 7 ^ (e & 0x400 ? 7 : 0), y = i >> 3 ^ (e & 0x800 ? 7 : 0);
            n += (r.pixels[(e & 0x3FF) * 32 + y * 4 + (x >> 1)] >> (x & 1) * 4 & 15).toString(16);
        }
        n = /[^0]/.test(n) ? n + (e >> 12).toString(16) : 'empty';
        names.set(key, n);
    }
    return n;
}
const NEVER = new Set([28, 29, 30, 31, 32, 33, 91, 93, 94, 109, 110, 111, 112, 240, 241, 242, 244, 245, 247]);
const HURTS = [[426, 39, 5], [426, 39, 6]]; // the lightning
const families = new Map();
function family(r) {
    if (families.has(r.tilesAt)) return families.get(r.tilesAt);
    const f = { solid: new Set(), mirrored: new Set(), four: new Set(), across: new Set(), down: new Set(), kinds: new Map(), turned: new Map(), ledge: new Map(), hurts: new Set() };
    for (const s of rooms) {
        if (s.tilesAt !== r.tilesAt || s.id === 919) continue;
        const n = Array.from(s.cells.subarray(0, s.w * s.h), (e) => name(s, e));
        // 8 pixels at three sides are never on the original screen; at the bottom 32 are not on the wide one.
        for (let y = 1; y < s.h - 5; y++) for (let x = 1; x < s.w - 2; x++) {
            const a = y * s.w + x;
            f.four.add([n[a], n[a + 1], n[a + s.w], n[a + s.w + 1]].join());
            const t = [a + 1, a, a + s.w + 1, a + s.w].map((i) => name(s, s.cells[i] ^ 0x400));
            f.mirrored.add(t.join()).add('a' + t[0] + t[1]).add('a' + t[2] + t[3]).add('d' + t[0] + t[2]).add('d' + t[1] + t[3]);
            f.across.add(n[a] + n[a + 1]).add(n[a + s.w] + n[a + s.w + 1]);
            f.down.add(n[a] + n[a + s.w]).add(n[a + 1] + n[a + s.w + 1]);
        }
        for (let y = 0; y < s.bh - 2; y++) for (let x = 0; x < s.bw; x++) {
            const a = y * 2 * s.w + x * 2, k = [n[a], n[a + 1], n[a + s.w], n[a + s.w + 1]].join(), kind = s.kind[y * s.bw + x];
            if (!f.kinds.has(k)) f.kinds.set(k, [0, 0]);
            f.kinds.get(k)[NEVER.has(kind) ? 1 : 0]++;
            const t = [a + 1, a, a + s.w + 1, a + s.w].map((i) => name(s, s.cells[i] ^ 0x400)).join();
            for (const q of [k, t]) { if (!f.ledge.has(q)) f.ledge.set(q, [0, 0]); f.ledge.get(q)[kind === 14 || kind === 15 ? 1 : 0]++; }
            if (HURTS.some((h) => h[0] === s.id && h[1] === x && h[2] === y)) f.hurts.add(k).add(t);
            if ((R.attr(kind) & 0x200) && !NEVER.has(kind)) f.solid.add(k);
            if (!f.turned.has(t)) f.turned.set(t, [0, 0]);
            f.turned.get(t)[NEVER.has(kind) ? 1 : 0]++;
            if ((R.attr(kind) & 0x200) && !NEVER.has(kind)) f.solid.add(t);
        }
    }
    // Ground that one can see through everywhere, like a grating.
    let whole = 0, through = 0;
    for (const s of rooms) if (s.tilesAt === r.tilesAt) for (let y = 1; y < s.bh - 3; y++) for (let x = 1; x < s.bw - 1; x++) {
        const plain = (p, q) => s.kind[q * s.bw + p] === 13 || s.kind[q * s.bw + p] === 80;
        if (![[0, 0], [1, 0], [-1, 0], [0, 1], [0, -1]].every(([i, j]) => plain(x + i, y + j))) continue;
        whole++;
        const e = s.cells[y * 2 * s.w + x * 2];
        for (let i = 0; i < 64; i++) if (R.pixel(s, e, i & 7, i >> 3) < 0) { through++; break; }
    }
    f.airy = through > whole / 20;
    families.set(r.tilesAt, f);
    return f;
}
// Mean difference of the colours along the joint of two tiles; empty against not empty: the largest one.
function step(r, a, b, down) {
    let sum = 0;
    for (let i = 0; i < 8; i++) {
        const p = down ? R.pixel(r, a, i, 7) : R.pixel(r, a, 7, i), q = down ? R.pixel(r, b, i, 0) : R.pixel(r, b, 0, i);
        sum += p < 0 || q < 0 ? (p === q ? 0 : 93) : Math.abs((p & 31) - (q & 31)) + Math.abs((p >> 5 & 31) - (q >> 5 & 31)) + Math.abs((p >> 10) - (q >> 10));
    }
    return sum / 8 / 93;
}

(async () => {
    const m = await require(path.resolve(folder, 'around.js'))();
    m.HEAPU8.set(R.rom, 0x08000000);
    const map = m._malloc(0x10000), total = { exact: 0, mirrored: 0, pairs: 0, other: 0, cuts: 0, ends: 0, forbidden: 0, own: 0, seen: 0 }, bad = [];
    const again = [], ground = [], list = {}, now = {};
    // The largest share of blocks that are the same as the one at a certain short distance.
    const repeats = (blocks) => {
        let most = 0;
        for (let dy = 0; dy <= 6; dy++) for (let dx = dy ? -6 : 1; dx <= 6; dx++) {
            let n = 0, same = 0;
            for (const [k, v] of blocks) {
                const [x, y] = k.split(','), w = blocks.get((+x + dx) + ',' + (+y + dy));
                if (w === undefined) continue;
                n++;
                same += v === w;
            }
            if (n >= 24 && n >= blocks.size / 6) most = Math.max(most, same / n);
        }
        return most;
    };
    for (const r of small) {
        const f = family(r), side = r.w * 8 < 416 ? Math.ceil((400 - r.w * 8) / 2 / 8) : 0, top = r.h * 8 < 288 ? Math.ceil((272 - r.h * 8) / 8) : 0;
        m.HEAPU16.set(r.cells.subarray(0, r.w * r.h), map >> 1);
        if (!m._AroundRoom(r.id, map, r.w, r.h)) { bad.push(`${r.id}: not in the table`); continue; }
        const inside = (x, y) => x >= 0 && x < r.w && y >= 0, own = (x, y) => r.cells[y * r.w + x];
        const at = (x, y) => (inside(x, y) ? m._AroundOwn(x, y, own(x, y)) : m._AroundCell(x, y)) & 0xFFFF;
        const shown = (x, y) => x > 0 && x < r.w - 1 && y > 0; // by the original
        const x0 = side ? -side : 1, x1 = side ? r.w + side : r.w - 1, y0 = top ? -top : 1, y1 = r.h - 4;
        const note = [], fine = new Set(seen[r.id] || []), changed = new Set();
        for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) {
            const e = at(x, y);
            if (inside(x, y) && e !== own(x, y)) {
                if (shown(x, y)) note.push(`own ${x},${y} is another one, and the original shows it`);
                const kind = r.kind[(y >> 1) * r.bw + (x >> 1)];
                changed.add((x >> 1) + ',' + (y >> 1));
                if (!(R.attr(kind) & 0x200) || NEVER.has(kind)) note.push(`own ${x},${y} is not ground`);
            }
            if (((e & 0x3FF) + 1) * 32 > r.pixels.length) note.push(`tile ${x},${y} is not loaded`);
            if (x + 1 >= x1 || y + 1 >= y1) continue;
            const l = [[x, y], [x + 1, y], [x, y + 1], [x + 1, y + 1]];
            if (l.every(([p, q]) => shown(p, q) && at(p, q) === own(p, q))) continue;
            const n = l.map(([p, q]) => name(r, at(p, q)));
            if (f.four.has(n.join())) { total.exact++; continue; }
            if (f.mirrored.has(n.join())) { total.mirrored++; continue; }
            // Four of the room's own tiles that the game has like this, just not on the original screen.
            const ours = l.every(([p, q]) => inside(p, q) && at(p, q) === own(p, q));
            if (f.across.has(n[0] + n[1]) && f.across.has(n[2] + n[3]) && f.down.has(n[0] + n[2]) && f.down.has(n[1] + n[3])) total.pairs++;
            else { total.other++; if (!ours) (note.other ??= []).push(`${x},${y}`); }
        }
        // Where objects go behind something there must be ground, or a few pixels of the ground next to it.
        const solid = (x, y) => m._AroundSolid(x === r.bw - 1 ? x * 2 + 1 : x * 2, y * 2);
        for (let y = -6; y < r.bh - 2; y++) for (let x = -6; x < r.bw + 6; x++) {
            if (x >= 0 && x < r.bw && y >= 0 || !solid(x, y)) continue;
            const e = [[0, 0], [1, 0], [0, 1], [1, 1]].map(([i, j]) => at(x * 2 + i, y * 2 + j));
            if (f.solid.has(e.map((c) => name(r, c)).join())) continue;
            let far = 0;
            for (let i = 0; i < 256; i++) if (R.pixel(r, e[(i >> 7) * 2 + (i >> 3 & 1)], i & 7, i >> 4 & 7) >= 0 && (i & 15) > 5 && (i & 15) < 10 && i >> 4 > 5) far++;
            if (far || !(solid(x - 1, y) || solid(x + 1, y) || solid(x, y - 1))) note.push(`solid ${x},${y} is not ground`);
        }
        // What is drawn for one of the room's own outermost tiles must be a part of ground as well, and without holes
        // where the own one has none. The other half of the block is the room's own.
        if (!f.part) { f.part = new Set(); for (const e of f.solid) e.split(',').forEach((n, i) => f.part.add(i + ':' + n)); }
        const gaps = (e) => { let n = 0; for (let i = 0; i < 64; i++) n += R.pixel(r, e, i & 7, i >> 3) < 0; return n; };
        for (const c of changed) for (let i = 0; i < 4; i++) {
            const [x, y] = c.split(',').map((v, n) => v * 2 + (n ? i >> 1 : i & 1)), e = at(x, y);
            if (e === own(x, y)) continue;
            if (!f.part.has(i + ':' + name(r, e))) note.push(`own ${x},${y} is drawn as something that is not ground`);
            if (gaps(e) > gaps(own(x, y))) note.push(`own ${x},${y} is drawn with a hole`);
        }
        // Straight cuts.
        const line = (down) => {
            const [a0, a1, b0, b1] = down ? [y0, y1 - 1, x0, x1] : [x0, x1 - 1, y0, y1];
            for (let a = a0; a < a1; a++) for (let b = b0, run = 0; b <= b1; b++) {
                let cut = false;
                if (b < b1) {
                    const p = down ? [b, a] : [a, b], q = down ? [b, a + 1] : [a + 1, b], e = at(...p), g = at(...q);
                    cut = !(shown(...p) && shown(...q)) && !(down ? f.down : f.across).has(name(r, e) + name(r, g)) && !f.mirrored.has((down ? 'd' : 'a') + name(r, e) + name(r, g)) && step(r, e, g, down) > 0.22;
                }
                if (cut) { run++; continue; }
                if (run >= 2) (note.cuts ??= []).push(down ? `${b - run},${a}-${run}` : `${a},${b - run}|${run}`);
                run = 0;
            }
        };
        line(0); line(1);
        const blocks = new Map(), was = new Map();
        for (let y = Math.floor(y0 / 2); y < y1 / 2; y++) for (let x = Math.floor(x0 / 2); x < x1 / 2; x++) {
            if (inside(x * 2, y * 2)) continue;
            const c = [at(x * 2, y * 2), at(x * 2 + 1, y * 2), at(x * 2, y * 2 + 1), at(x * 2 + 1, y * 2 + 1)], k = c.map((e) => name(r, e)).join(), v = f.kinds.get(k) || f.turned.get(k);
            if (!v) note.push(`block ${x},${y} is in no room`);
            else if (v[1] > v[0]) { total.forbidden++; note.push(`block ${x},${y} looks like something to use`); }
            if (f.hurts.has(k)) note.push(`block ${x},${y} looks dangerous`);
            const ledge = (p, q) => { const v = f.ledge.get([0, 1, 2, 3].map((i) => name(r, at(p * 2 + (i & 1), q * 2 + (i >> 1)))).join()); return v && v[1] > v[0]; };
            if (ledge(x, y)) {
                let p = x;
                while (!(p >= 0 && p < r.bw) && p > x0 / 2 - 1 && p < x1 / 2 + 1 && ledge(p, y)) p += p < 0 ? 1 : -1;
                if (y < 0 || !(p >= 0 && p < r.bw && ledge(p, y))) (note.ledges ??= []).push(`${x},${y}`);
            }
            if (!/^(empty,?)+$/.test(k)) blocks.set(x + ',' + y, k);
            const o = old && old[r.id] && [[0, 0], [1, 0], [0, 1], [1, 1]].map(([i, j]) => old[r.id].cells[(x * 2 + i) + ',' + (y * 2 + j)]);
            if (o && o.every((e) => e !== undefined) && o.some((e) => name(r, e) !== 'empty')) was.set(x + ',' + y, o.map((e) => name(r, e)).join());
        }
        if (blocks.size > 40) again.push([r.id, repeats(blocks), was.size > 40 ? repeats(was) : null]);
        if (!fills.has(r.tilesAt)) fills.set(r.tilesAt, F.family(r.tilesAt));
        const bs = side ? 5 : 0, bt = top ? Math.ceil(top / 2) : 0;
        note.ends = ends(fills.get(r.tilesAt), F.rooms.find((q) => q.id === r.id), (x, y) => (y < r.h ? at(x, y) : 0), { x0: -bs, y0: -bt, x1: r.bw + bs, y1: r.bh - 2 }).map(([what, x, y]) => `${what} ${x},${y}`);
        const mark = new Set(), none = (x, y) => name(r, at(x, y)) === 'empty';
        for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) {
            if (mark.has(x + ',' + y) || !none(x, y)) continue;
            const l = [[x, y]];
            let rim = 0, outer = 0;
            mark.add(x + ',' + y);
            for (let i = 0; i < l.length; i++) {
                if (!inside(...l[i])) outer = 1;
                for (const [dx, dy] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) {
                    const p = l[i][0] + dx, q = l[i][1] + dy;
                    if (p < x0 || p >= x1 || q < y0) rim = 1;
                    else if (q < y1 && !mark.has(p + ',' + q) && none(p, q)) { mark.add(p + ',' + q); l.push([p, q]); }
                }
            }
            if (outer && !rim && l.length <= 4) (note.holes ??= []).push(`${x},${y}`);
        }
        // Smaller holes: in pixels, where no room has these tiles together.
        const W = (x1 - x0) * 8, H = (y1 - y0) * 8, open = new Uint8Array(W * H);
        for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) { const e = at(x, y); for (let i = 0; i < 64; i++) if (R.pixel(r, e, i & 7, i >> 3) < 0) open[((y - y0) * 8 + (i >> 3)) * W + (x - x0) * 8 + (i & 7)] = 1; }
        for (let a = 0; a < W * H; a++) {
            if (open[a] !== 1) continue;
            const l = [a];
            let rim = false;
            open[a] = 2;
            for (let i = 0; i < l.length; i++) {
                const x = l[i] % W, y = l[i] / W | 0;
                if (!x || !y || x === W - 1 || y === H - 1) rim = true;
                for (const [dx, dy] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) { const p = x + dx, q = y + dy, b = q * W + p; if (p >= 0 && q >= 0 && p < W && q < H && open[b] === 1) { open[b] = 2; l.push(b); } }
            }
            if (rim || l.length < 12 || l.length > 160) continue;
            // At least 4 pixels of its edge are straight along a tile, beside one that is its neighbour in no room.
            let straight = 0;
            for (const b of l) for (const [dx, dy] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) {
                const x = b % W, y = b / W | 0, c = (y + dy) * W + x + dx;
                if (open[c] || (dx ? x >> 3 === x + dx >> 3 : y >> 3 === y + dy >> 3)) continue;
                const p = [[(x >> 3) + x0, (y >> 3) + y0], [(x + dx >> 3) + x0, (y + dy >> 3) + y0]];
                if (dx + dy < 0) p.reverse();
                const k = name(r, at(...p[0])) + name(r, at(...p[1]));
                if (!p.every((q) => inside(...q)) && !(dy ? f.down : f.across).has(k) && !f.mirrored.has((dy ? 'd' : 'a') + k)) straight++;
            }
            // Or: in the middle of solid ground, where the ground of the rooms has none like it.
            if (straight < 4 && l.length <= 64 && !f.airy) {
                const tiles = [...new Set(l.map((b) => ((b % W >> 3) + x0) + ',' + (((b / W | 0) >> 3) + y0)))].map((k) => k.split(',').map(Number)), ground = (p, q) => f.solid.has([0, 1, 2, 3].map((i) => name(r, at((p & ~1) + (i & 1), (q & ~1) + (i >> 1)))).join());
                const real = ([x, y]) => [[0, 0], [-1, 0], [0, -1], [-1, -1]].every(([i, j]) => { const k = [0, 1, 2, 3].map((n) => name(r, at(x + i + (n & 1), y + j + (n >> 1)))).join(); return f.four.has(k) || f.mirrored.has(k); });
                if (tiles.some((t) => !inside(...t)) && tiles.every(([x, y]) => x > x0 && x + 1 < x1 && y > y0 && y + 1 < y1 && [[0, 0], [1, 0], [-1, 0], [0, 1], [0, -1]].every(([i, j]) => ground(x + i, y + j))) && tiles.some((t) => !real(t))) straight = 4;
            }
            if (straight >= 4) (note.slits ??= []).push(`${(l[0] % W >> 3) + x0},${((l[0] / W | 0) >> 3) + y0}`);
        }
        // Something that touches nothing.
        const met = new Set();
        for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) {
            if (met.has(x + ',' + y) || none(x, y) || inside(x, y)) continue;
            const l = [[x, y]];
            let held = false;
            met.add(x + ',' + y);
            for (let i = 0; i < l.length; i++) for (const [dx, dy] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) {
                const p = l[i][0] + dx, q = l[i][1] + dy;
                if (p < x0 || p >= x1 || q < y0 || q >= y1) { held = true; continue; }
                if (met.has(p + ',' + q) || none(p, q)) continue;
                if (inside(p, q)) { held = true; continue; }
                met.add(p + ',' + q); l.push([p, q]);
            }
            if (!held && l.length <= 60) (note.air ??= []).push(`${x},${y}`);
        }
        // Layers that go on at another height: the colours in the last column of the room, from top to bottom, against the first one outside.
        if (side) for (const [p, q] of [[0, -1], [r.w - 1, r.w]]) for (let y = 0, run = 0; y + 10 <= y1; y += 2) {
            const strip = (x) => Array.from({ length: 80 }, (v, i) => { let s = [0, 0, 0], n = 0; for (let j = 0; j < 8; j++) { const c = R.pixel(r, at(x, y + (i >> 3)), j, i & 7); if (c < 0) continue; n++; s = [s[0] + (c & 31), s[1] + (c >> 5 & 31), s[2] + (c >> 10)]; } return n === 8 ? s.map((v) => v / 8) : null; });
            const a = strip(p), b = strip(q);
            if (a.includes(null) || b.includes(null)) { run = 0; continue; }
            const fine = (l) => l.map((v, i) => v.map((c, k) => { const n = l.slice(Math.max(0, i - 4), i + 5); return c - n.reduce((t, w) => t + w[k], 0) / n.length; }));
            const [af, bf] = [fine(a), fine(b)], far = (d) => { let s = 0, n = 0; for (let i = 0; i < 80; i++) if (bf[i + d]) { s += Math.abs(af[i][0] - bf[i + d][0]) + Math.abs(af[i][1] - bf[i + d][1]) + Math.abs(af[i][2] - bf[i + d][2]); n++; } return s / n; };
            const here = far(0), best = Math.min(...[-10, -9, -8, -7, -6, 6, 7, 8, 9, 10].map(far));
            run = here > 5 && best < here * 0.84 ? run + 1 : 0;
            if (run === 3) (note.bands ??= []).push(`${Math.min(p, q)},${y}`);
        }
        // The room's blocks at the edge that can go.
        const after = new Map();
        for (const b of R.under(r)) if (side && (b.x < 1 || b.x >= r.bw - 1) || top && b.y < 1) b.tiles.forEach((e, i) => after.set((b.x * 2 + (i & 1)) + ',' + (b.y * 2 + (i >> 1)), e));
        if (after.size) {
            total.both = (total.both || 0) + 1;
            const then = (x, y) => after.get(x + ',' + y) ?? at(x, y);
            for (let y = y0; y < y1 - 1; y++) for (let x = x0; x < x1 - 1; x++) for (const [i, j] of [[1, 0], [0, 1]]) {
                if (inside(x, y) === inside(x + i, y + j) || !(after.has(x + ',' + y) || after.has((x + i) + ',' + (y + j)))) continue;
                const a = then(x, y), b = then(x + i, y + j), k = name(r, a) + name(r, b);
                if (!(j ? f.down : f.across).has(k) && !f.mirrored.has((j ? 'd' : 'a') + k) && step(r, a, b, j) > 0.22) (note.gone ??= []).push(`${x},${y}`);
            }
        }
        // Each with the tiles around it.
        const all = [], fresh = (l, what, scale) => (l || []).filter((s) => {
            const [x, y] = s.match(/(-?\d+),(-?\d+)/).slice(1).map((v) => v * scale);
            let h = 0;
            for (let j = -1; j <= 3; j++) for (let i = -1; i <= 3; i++) h = Math.imul(h ^ (x + i < x0 || x + i >= x1 || y + j < y0 || y + j >= y1 ? 0 : at(x + i, y + j)), 0x01000193) >>> 0;
            const k = `${what}${s}:${h.toString(36)}`;
            all.push(k);
            return !fine.has(k);
        });
        const other = fresh(note.other, 'joint ', 1), cuts = fresh(note.cuts, 'cut ', 1), last = fresh(note.ends, '', 2), holes = [...fresh(note.holes, 'hole ', 1), ...fresh(note.slits, 'slit ', 1)], redrawn = fresh([...changed], 'own ', 2);
        const more = [['gone', 1, 'joints when blocks are gone'], ['bands', 1, 'bands that jump'], ['air', 1, 'pieces in the air'], ['ledges', 2, 'platforms outside']].map(([k, scale, what]) => [what, fresh(note[k], k + ' ', scale)]);
        total.cuts += cuts.length; total.ends += last.length; total.own += changed.size; total.seen += all.length - other.length - cuts.length - last.length - holes.length - more.reduce((n, m) => n + m[1].length, 0) - (changed.size - redrawn.length) - redrawn.length;
        total.redrawn = (total.redrawn || 0) + redrawn.length;
        total.holes = (total.holes || 0) + holes.length;
        total.fresh = (total.fresh || 0) + other.length;
        if (all.length) now[r.id] = all;
        if (other.length) note.push(`${other.length} joints of its own: ${other.slice(0, 12).join(' ')}`);
        if (cuts.length) note.push(`${cuts.length} straight cuts: ${cuts.slice(0, 8).join(' ')}`);
        if (redrawn.length) note.push(`${redrawn.length} own blocks drawn differently that are not in the list: ${redrawn.slice(0, 8).join(' ')}`);
        for (const [what, l] of more) if (l.length) { total.more = (total.more || 0) + l.length; note.push(`${l.length} ${what}: ${l.slice(0, 12).join(' ')}`); }
        if (holes.length) note.push(`holes: ${holes.join(' ')}`);
        if (last.length) note.push(`${last.length} ends: ${last.slice(0, 8).join(', ')}`);
        if (note.other || note.cuts || changed.size) list[r.id] = { joints: note.other || [], cuts: note.cuts || [], own: [...changed] };
        if (note.length) bad.push(`${r.id}: ` + note.slice(0, 9).join('; '));
    }
    // The ground at the sides of large rooms, as wide as what is around a small one.
    for (const r of rooms) {
        if (small.includes(r) || r.bw < 20) continue;
        for (const from of [0, r.bw - 5]) {
            const blocks = new Map();
            for (let y = 0; y < r.bh - 2; y++) for (let x = from; x < from + 5; x++) {
                const a = y * 2 * r.w + x * 2, k = [0, 1, r.w, r.w + 1].map((i) => name(r, r.cells[a + i])).join();
                if (r.kind[y * r.bw + x] === 13 || r.kind[y * r.bw + x] === 80) blocks.set(x + ',' + y, k);
            }
            if (blocks.size > 40) ground.push(repeats(blocks));
        }
    }
    const mean = (l) => (100 * l.reduce((a, b) => a + b, 0) / l.length).toFixed(0) + '%', worst = (l) => (100 * Math.max(...l)).toFixed(0) + '%';
    console.log(`${small.length} rooms, groups of four tiles: ${total.exact} as in a real room, ${total.mirrored} the same mirrored, ${total.pairs} with all pairs from real rooms, ${total.other} others, ${total.fresh} of them not looked at; new straight cuts ${total.cuts}, new ends ${total.ends}, new holes ${total.holes}, other new findings ${total.more || 0}; ${total.both || 0} rooms also with the blocks at their edge gone; ${total.forbidden} forbidden blocks; ${total.own} own blocks drawn differently, ${total.redrawn} of them not in the list; ${total.seen} findings looked at and accepted`);
    console.log(`the same again nearby: new ${mean(again.map((a) => a[1]))}, worst ${worst(again.map((a) => a[1]))}` + (old ? `; before ${mean(again.filter((a) => a[2] !== null).map((a) => a[2]))}, worst ${worst(again.filter((a) => a[2] !== null).map((a) => a[2]))}` : '') + `; ground of large rooms ${mean(ground)}, worst ${worst(ground)}`);
    console.log('  highest: ' + again.sort((a, b) => b[1] - a[1]).slice(0, 12).map((a) => `${a[0]} ${(a[1] * 100).toFixed(0)}%`).join('  '));
    if (process.env.SEEN === 'write') fs.writeFileSync(SEEN, '{\n' + Object.entries(now).map(([k, v]) => `"${k}": ${JSON.stringify(v)}`).join(',\n') + '\n}\n');
    if (process.env.LIST) fs.writeFileSync(process.env.LIST, JSON.stringify(list));
    console.log(bad.length ? `FAIL in ${bad.length} rooms\n` + bad.join('\n') : 'ok');
    process.exit(bad.length ? 1 : 0);
})();
