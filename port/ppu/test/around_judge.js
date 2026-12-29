// Real or ours? Compares what lies around a small room with places in real rooms that look the same from inside: the same kind of
// line is drawn through large rooms, and everything beyond it is the game's own work. A program learns to tell the two
// apart (boosted trees); what it cannot tell apart has the mix of plain ground, details, clusters and repeats that the game has.
// It knows nothing of joints: those are for around_check.js.
//   judge = train(ours): ours is a list of {room, cells} as fill() gives them; judge.room(room, cells) is how surely it is ours, 0 to 1
'use strict';
const R = require('./around_rom.js'), F = require('./around_fill.js');
const LONG = 13, IN = 3, OUT = 5, STEP = 6; // blocks along the line, inside it and beyond
const solid = (c) => c === 1 || c === 3 || c === 7;

const families = new Map(), family = (t) => { if (!families.has(t)) families.set(t, stats(F.family(t))); return families.get(t); };
function stats(f) {
    if (f.js) return f;
    const L = f.looks, js = f.js = { n: new Float64Array(L), all: 0, own: f.rooms.map(() => new Map()), right: new Map(), below: new Map(), nine: new Map() };
    const add = (m, k, i) => { let e = m.get(k); if (!e) m.set(k, e = new Set()); e.add(f.rooms[i].mapAt); };
    f.rooms.forEach((r, i) => {
        const st = r.bw + 2, h = r.bh - F.FILLER, at = (x, y) => f.look[f.base[i] + y * st + x];
        for (let y = 0; y < h; y++) for (let x = 0; x < r.bw; x++) {
            const a = at(x, y); js.n[a]++; js.all++; js.own[i].set(a, (js.own[i].get(a) || 0) + 1);
            if (x + 1 < r.bw) add(js.right, a * L + at(x + 1, y), i);
            if (y + 1 < h) add(js.below, a * L + at(x, y + 1), i);
            if (x + 2 < r.bw && y + 2 < h) { let k = 0; for (let j = 0; j < 9; j++) k = (k * 65537 + at(x + j % 3, y + (j / 3 | 0))) % 9007199254740881 % 137438953447; add(js.nine, k, i); }
        }
    });
    // Plain: the commonest looks of ground, together half of it, and the empty one.
    const l = [...js.n.keys()].filter((a) => a && solid(f.lookClass[a])).sort((a, b) => js.n[b] - js.n[a]), sum = l.reduce((a, b) => a + js.n[b], 0);
    js.plain = new Uint8Array(L); js.plain[f.empty] = 1;
    for (let i = 0, s = 0; i < l.length && s < sum / 2; s += js.n[l[i++]]) js.plain[l[i]] = 1;
    return f;
}
// get(along, depth): the look there, 0 for nothing; depth 0 is the first block beyond the line. own: the room's index in f.rooms.
function features(f, get, own, side) {
    const { js } = f, L = f.looks, me = own >= 0 ? f.rooms[own].mapAt : -1, g = new Int32Array(LONG * (IN + OUT)), at = (a, d) => g[(d + IN) * LONG + a];
    let empty = 0;
    for (let d = -IN; d < OUT; d++) for (let a = 0; a < LONG; a++) { const l = g[(d + IN) * LONG + a] = get(a, d); if (!l) return null; if (l === f.empty) empty++; }
    if (empty > LONG * (IN + OUT) * 0.93) return null;
    const minus = own >= 0 ? js.own[own] : new Map(), rare = (l) => -Math.log2((Math.max(0, (js.n[l] || 0) - (minus.get(l) || 0)) + 0.5) / js.all);
    const others = (m, k) => { const e = m.get(k); return !!e && (e.size > 1 || !e.has(me)); };
    const v = [], mean = (l) => (l.length ? l.reduce((a, b) => a + b, 0) / l.length : 0), S = new Uint8Array(g.length), D = new Uint8Array(g.length);
    g.forEach((l, i) => { S[i] = l < L && solid(f.lookClass[l]) ? 1 : 0; D[i] = l < L && js.plain[l] ? 0 : 1; });
    const row = (m, d) => { let s = 0; for (let a = 0; a < LONG; a++) s += m[(d + IN) * LONG + a]; return s / LONG; };
    const band = (fn, d0, d1) => { const l = []; for (let d = d0; d <= d1; d++) l.push(fn(d)); return mean(l); };
    const rareRow = (d) => { let s = 0; for (let a = 0; a < LONG; a++) s += rare(at(a, d)); return s / LONG; };
    for (const m of [S, D]) { const i = band((d) => row(m, d), -IN, -1), n = band((d) => row(m, d), 0, 1), o = band((d) => row(m, d), 2, OUT - 1); v.push(i, n, o, n - i, o - n); }
    { const i = band(rareRow, -IN, -1), n = band(rareRow, 0, 1), o = band(rareRow, 2, OUT - 1); v.push(i, n, o, n - i, o - n); }
    // details per ground block, and changes across the line, against changes a little further in and out
    const inGround = (d0, d1) => { let s = 0, n = 0; for (let d = d0; d <= d1; d++) for (let a = 0; a < LONG; a++) { const i = (d + IN) * LONG + a; if (S[i]) { n++; s += D[i]; } } return n ? s / n : 0.5; };
    v.push(inGround(-IN, -1), inGround(0, 1), inGround(2, OUT - 1));
    const change = (m, d) => { let s = 0; for (let a = 0; a < LONG; a++) s += m[(d + IN) * LONG + a] !== m[(d + IN - 1) * LONG + a]; return s; };
    for (const m of [S, D]) v.push(change(m, 0), change(m, 1), change(m, 0) + change(m, 1) - change(m, -1) - change(m, 3), change(m, 2) + change(m, 3) + change(m, 4));
    // pairs and groups of nine that another room has
    let pn = 0, ps = 0, qn = 0, qs = 0, nn = 0, ns = 0;
    const right = side ? (a, d) => [at(a, d), at(a + 1, d), js.below] : (a, d) => [at(a, d), at(a + 1, d), js.right];
    for (let d = 0; d < OUT; d++) for (let a = 0; a + 1 < LONG; a++) { const [p, q, m] = right(a, d); if (p === f.empty && q === f.empty) continue; pn++; ps += others(m, p * L + q); }
    const out = side === 0 ? [js.below, (a, d) => at(a, d) * L + at(a, d - 1)] : side > 0 ? [js.right, (a, d) => at(a, d - 1) * L + at(a, d)] : [js.right, (a, d) => at(a, d) * L + at(a, d - 1)];
    for (let d = 0; d < OUT; d++) for (let a = 0; a < LONG; a++) { if (at(a, d) === f.empty && at(a, d - 1) === f.empty) continue; qn++; qs += others(out[0], out[1](a, d)); }
    for (let d = -1; d + 2 < OUT; d++) for (let a = 0; a + 2 < LONG; a++) {
        let k = 0, e = 0;
        for (let j = 0; j < 9; j++) { const u = j % 3, w = (j / 3) | 0, l = side === 0 ? at(a + u, d + 2 - w) : side > 0 ? at(a + w, d + u) : at(a + w, d + 2 - u); e += l === f.empty; k = (k * 65537 + l) % 9007199254740881 % 137438953447; }
        if (e === 9) continue;
        nn++; ns += others(js.nine, k);
    }
    v.push(pn ? ps / pn : 1, qn ? qs / qn : 1, nn ? ns / nn : 1);
    // clusters of details: how many, how large, single ones; how far those go on that the line cuts
    const seen = new Uint8Array(g.length), parts = [], cut = [];
    for (let i = 0; i < g.length; i++) {
        if (!D[i] || seen[i]) continue;
        const l = [i]; seen[i] = 1; let inside = 0, outside = 0, deep = -9, line = 0;
        for (let k = 0; k < l.length; k++) {
            const a = l[k] % LONG, d = (l[k] / LONG | 0) - IN;
            if (d < 0) inside++; else outside++;
            if (d === -1) line++;
            deep = Math.max(deep, d);
            for (let q = 0; q < 9; q++) { const a1 = a + q % 3 - 1, d1 = d + (q / 3 | 0) - 1, j = (d1 + IN) * LONG + a1; if (a1 < 0 || a1 >= LONG || d1 < -IN || d1 >= OUT || !D[j] || seen[j]) continue; seen[j] = 1; l.push(j); }
        }
        if (outside) parts.push(outside);
        if (line) cut.push(deep);
    }
    const inMean = (l, t) => (l.length ? l.filter(t).length / l.length : 0);
    v.push(parts.length, mean(parts), inMean(parts, (n) => n === 1), Math.max(0, ...parts), cut.length, mean(cut), inMean(cut, (d) => d < 1), inMean(cut, (d) => d < 2));
    // The columns of the line one by one: how far a detail right inside it goes on.
    const reach = [];
    for (let a = 0; a < LONG; a++) if (D[(IN - 1) * LONG + a]) { let d = 0; while (d < OUT && D[(d + IN) * LONG + a]) d++; reach.push(d); }
    v.push(mean(reach), inMean(reach, (n) => n === 0));
    // again and again: the same details, the same whole rows, runs of the same block
    const many = new Map(); let again = 0, details = 0, runA = 0, runD = 0, ground = 0;
    for (let d = 0; d < OUT; d++) for (let a = 0; a < LONG; a++) {
        const i = (d + IN) * LONG + a, l = g[i];
        if (l === f.empty) continue;
        ground++; many.set(l, (many.get(l) || 0) + 1);
        if (a && at(a - 1, d) === l) runA++;
        if (at(a, d - 1) === l) runD++;
        if (!D[i]) continue;
        details++;
        for (let j = i + 1; j < g.length; j++) if (g[j] === l && Math.abs(j % LONG - a) < 7) { again++; break; }
    }
    v.push(ground ? many.size / ground : 0, details ? again / details : 0, ground ? runA / ground : 0, ground ? runD / ground : 0, ground / (LONG * OUT));
    return v;
}
const NAMES = ['solid in', 'solid near', 'solid far', 'solid step', 'solid step far', 'detail in', 'detail near', 'detail far', 'detail step', 'detail step far', 'rare in', 'rare near', 'rare far', 'rare step', 'rare step far',
    'detail/ground in', 'detail/ground near', 'detail/ground far', 'solid change 0', 'solid change 1', 'solid change more', 'solid change far', 'detail change 0', 'detail change 1', 'detail change more', 'detail change far',
    'pairs known', 'pairs out known', 'nine known', 'clusters', 'cluster size', 'single details', 'largest cluster', 'cut clusters', 'cut reach', 'cut ends at once', 'cut ends soon', 'column reach', 'column ends', 'different', 'details again', 'run along', 'run out', 'filled'];

// The edges of a room with its surroundings: [{side, at, v}].
function edgesOf(f, room, look, { side, top }) {
    const own = f.rooms.indexOf(room), out = [], h = room.bh - F.FILLER, steps = (n) => { const l = []; for (let a = 0; a + LONG <= n; a += STEP) l.push(a); if (!l.length || l[l.length - 1] + LONG < n) l.push(Math.max(0, n - LONG)); return [...new Set(l)]; };
    const add = (s, a, get) => { const v = features(f, get, own, s); if (v) out.push({ side: s, at: a, tiles: room.tilesAt, room: room.id, v }); };
    if (side >= OUT) for (const y of steps(h)) { add(1, y, (a, d) => look(room.bw + d, y + a)); add(-1, y, (a, d) => look(-1 - d, y + a)); }
    if (top >= OUT) for (const x of steps(room.bw)) add(0, x, (a, d) => look(x + a, -1 - d));
    return out;
}
function lookOf(f, room, cells) {
    const own = f.rooms.indexOf(room), put = new Map(), by = new Map(f.rooms.map((r, i) => [r.id, i]));
    for (const c of cells) {
        const i = by.get(c.room), r = f.rooms[i], s = f.base[i] + c.sy * (r.bw + 2) + c.sx;
        put.set(c.x + ',' + c.y, c.flip ? turned(f, r, c) : f.look[s]);
    }
    return (x, y) => put.get(x + ',' + y) ?? (x >= 0 && x < room.bw && y >= 0 && y < room.bh ? f.look[f.base[own] + y * (room.bw + 2) + x] : 0);
}
const turned = (f, r, c) => { const a = c.sy * 2 * r.w + c.sx * 2, t = [a + 1, a, a + r.w + 1, a + r.w].map((i) => r.cells[i] ^ 0x400), l = f.blockId(t); return l < f.looks ? l : f.look[f.base[f.rooms.indexOf(r)] + c.sy * (r.bw + 2) + c.sx]; };

function real() { // lines through large rooms
    const out = [];
    for (const t of new Set(F.rooms.map((r) => r.tilesAt))) {
        const f = family(t);
        if (!f.rooms.some(F.isSmall)) continue;
        f.rooms.forEach((r, i) => {
            const h = r.bh - F.FILLER, at = (x, y) => (x < 0 || y < 0 || x >= r.bw || y >= h ? 0 : f.look[f.base[i] + y * (r.bw + 2) + x]);
            if (F.isSmall(r) && r.bw < 30) return;
            const add = (s, get) => { const v = features(f, get, i, s); if (v) out.push({ side: s, room: r.id, tiles: t, v }); };
            for (let x = IN; x < r.bw - IN; x += 2) for (let y = 0; y + LONG <= h; y += STEP) { add(1, (a, d) => at(x + d, y + a)); add(-1, (a, d) => at(x - 1 - d, y + a)); }
            for (let y = OUT; y + IN <= h; y += 1) for (let x = 0; x + LONG <= r.bw; x += STEP) add(0, (a, d) => at(x + a, y - 1 - d));
        });
    }
    return out;
}
// What the trees may look at: not how much ground there is, which the rules for walls decide, and not whether another room has the same
// two or nine blocks. Ours are only made of such, nobody can see that.
const LOOKS = NAMES.map((n) => !/^solid|known$|^filled$/.test(n));
// Boosted trees for yes and no. X: rows, y: 0 or 1, w: weights.
function boost(X, y, w, { trees = 120, depth = 3, rate = 0.1, bins = 24, seed = 1, least = 12 } = {}) {
    let s = seed; const rnd = () => (s = (s * 48271) % 2147483647) / 2147483647;
    const n = X.length, m = X[0].length, cuts = [], B = Array.from({ length: m }, () => new Uint8Array(n));
    for (let j = 0; j < m; j++) { const l = X.map((r) => r[j]).sort((a, b) => a - b), c = []; for (let k = 1; k < bins; k++) { const v = l[Math.floor(n * k / bins)]; if (!c.length || v > c[c.length - 1]) c.push(v); } cuts.push(c); for (let i = 0; i < n; i++) { let b = 0; while (b < c.length && X[i][j] >= c[b]) b++; B[j][i] = b; } }
    const F1 = new Float64Array(n), forest = [], gain = new Float64Array(m);
    for (let t = 0; t < trees; t++) {
        const G = new Float64Array(n), H = new Float64Array(n), use = [];
        for (let i = 0; i < n; i++) { const p = 1 / (1 + Math.exp(-F1[i])); G[i] = (y[i] - p) * w[i]; H[i] = Math.max(1e-6, p * (1 - p)) * w[i]; if (rnd() < 0.7) use.push(i); }
        const cols = [...Array(m).keys()].filter((j) => LOOKS[j] && rnd() < 0.5);
        const grow = (l, d) => {
            let g = 0, h = 0; for (const i of l) { g += G[i]; h += H[i]; }
            const leaf = { v: rate * g / (h + 1) };
            if (!d || l.length < least * 2) return leaf;
            let best = null;
            for (const j of cols) {
                const gs = new Float64Array(bins), hs = new Float64Array(bins), ns = new Int32Array(bins), b = B[j];
                for (const i of l) { gs[b[i]] += G[i]; hs[b[i]] += H[i]; ns[b[i]]++; }
                for (let k = 0, a = 0, c = 0, q = 0; k < cuts[j].length; k++) { a += gs[k]; c += hs[k]; q += ns[k]; if (q < least || l.length - q < least) continue; const e = a * a / (c + 1) + (g - a) ** 2 / (h - c + 1) - g * g / (h + 1); if (!best || e > best.e) best = { e, j, k }; }
            }
            if (!best || best.e < 1e-3) return leaf;
            gain[best.j] += best.e;
            return { j: best.j, c: cuts[best.j][best.k], a: grow(l.filter((i) => B[best.j][i] <= best.k), d - 1), b: grow(l.filter((i) => B[best.j][i] > best.k), d - 1) };
        };
        const tree = grow(use, depth); forest.push(tree);
        for (let i = 0; i < n; i++) F1[i] += walk(tree, X[i]);
    }
    return { gain, score: (x) => forest.reduce((a, t) => a + walk(t, x), 0) };
}
const walk = (t, x) => { while (t.a) t = x[t.j] < t.c ? t.a : t.b; return t.v; };
function auc(l) { l = [...l].sort((a, b) => a[0] - b[0]); let r = 0, p = 0, i = 0; while (i < l.length) { let j = i; while (j < l.length && l[j][0] === l[i][0]) j++; for (let k = i; k < j; k++) if (l[k][1]) { r += (i + j + 1) / 2; p++; } i = j; } const n = l.length - p; return (r - p * (p + 1) / 2) / (p * n); }

// The real lines that have as much ground and sky on both sides as ours: what is built of them is compared, not how much ground there is,
// which the walls behind the ends of the rooms decide.
const LAYOUT = [0, 1, 2, 18, 21, 43], SCALE = [1, 1.5, 1.5, 0.05, 0.05, 1.5], EACH = 12;
function alike(mine, theirs) {
    const pick = new Set(), used = new Map();
    for (const e of mine) {
        const l = [];
        for (const t of theirs) { let d = 0; for (let i = 0; i < LAYOUT.length; i++) d += Math.abs(e.v[LAYOUT[i]] - t.v[LAYOUT[i]]) * SCALE[i]; l.push([d + (t.tiles === e.tiles ? 0 : 0.15) + (used.get(t) || 0) * 0.05, t]); }
        l.sort((a, b) => a[0] - b[0]);
        for (const [, t] of l.slice(0, EACH)) { pick.add(t); used.set(t, (used.get(t) || 0) + 1); }
    }
    return [...pick];
}
let REAL = null;
const kind = (s) => (s === 0 ? 0 : 1);
// ours: [{room, side, v}]. Judges by halves of the rooms, so that no edge is judged by what was learned from its own room.
function train(ours, { folds = 4, seed = 1, trees } = {}) {
    REAL ??= real();
    let s = seed; const rnd = () => (s = (s * 48271) % 2147483647) / 2147483647, out = [];
    const fold = (id) => (id * 2654435761 >>> 7) % folds;
    for (const k of [0, 1]) {
        const mine = ours.filter((e) => kind(e.side) === k), some = alike(mine, REAL.filter((e) => kind(e.side) === k)), models = [], marks = [];
        const gain = new Float64Array(NAMES.length);
        for (let q = 0; q < folds; q++) {
            const a = mine.filter((e) => fold(e.room) !== q), b = some.filter((e) => fold(e.room) !== q);
            const m = boost([...a, ...b].map((e) => e.v), [...a.map(() => 1), ...b.map(() => 0)], [...a.map(() => (a.length + b.length) / 2 / a.length), ...b.map(() => (a.length + b.length) / 2 / b.length)], { trees });
            models.push(m); m.gain.forEach((g, i) => { gain[i] += g; });
            for (const e of mine) if (fold(e.room) === q) marks.push([m.score(e.v), 1]);
            for (const e of some) if (fold(e.room) === q) marks.push([m.score(e.v), 0]);
        }
        const sum = gain.reduce((a, b) => a + b, 0);
        out.push({ models, auc: auc(marks), why: [...gain.keys()].sort((a, b) => gain[b] - gain[a]).slice(0, 8).map((i) => `${NAMES[i]} ${Math.round(100 * gain[i] / sum)}%`), n: [mine.length, some.length] });
    }
    return { top: out[0], sides: out[1], edge: (id, e) => out[kind(e.side)].models[fold(id)].score(e.v) };
}
module.exports = { realEdges: () => (REAL ??= real()), family, edgesOf, lookOf, train, features, NAMES, auc, LONG, OUT };
