// Fills what lies around a small room with pieces of the rooms that have the same tiles. For around_table.js.
//
// Everything is in blocks of 2 * 2 tiles, as the rooms are built. Each block around the room gets a block of
// some room as its source.
//   The hard condition: every group of 2 * 2 tiles that touches the outside occurs like this in a part of a real
//   room that the original game shows. So an outline never ends in the open, and a patch is complete or absent.
//   Where that is impossible: every two of the four occur side by side like this (cost loose), or the
//   place of a real neighbour is taken by a tile that looks almost the same on that side (cost smooth and more). fill() lists these places.
//   Everything else is taste, and has a price: many small pieces, passages where the ground should go on,
//   something conspicuous that comes again nearby.
// The outermost blocks of the room itself take part where they are plain ground: the original never shows
// their outer half, which often does not fit anything.
//
// search() goes along the outside, from the room's edge outwards, and keeps the best few thousand ways to do it
// (beam search). Afterwards anneal() changes one piece after the other as long as that makes it better.
'use strict';
const R = require('./around_rom.js');
const SIDE = 5, FILLER = 2; // blocks beside the room; rows at the bottom that are never seen
const GROUND = 1, OPEN = 2, SLOPE = 3, LEDGE = 4, WATER = 5, LAVA = 6, NEVER = 7, ODD = 8, BACK = 9; // BACK: open, with a wall behind
const CLASS = new Uint8Array(256).fill(ODD);
for (const [c, l] of [[GROUND, [13, 80, 34, 35, 36, 37, 38, 39]], [OPEN, [0]], [SLOPE, [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 20, 21, 22, 23, 26, 27, 74, 75, 76, 77, 78, 79]],
    [LEDGE, [14, 15]], [WATER, [72, 253]], [LAVA, [90]],
    [NEVER, [28, 29, 30, 31, 32, 33, 91, 93, 94, 109, 110, 111, 112, 240, 241, 242, 244, 245, 247]]]) for (const k of l) CLASS[k] = c;
const SOLID = (c) => c === GROUND || c === NEVER || c === SLOPE;

const rooms = [];
for (let i = 0; i < 983; i++) { try { const r = R.room(i); if (r.w && r.kind.length === r.bw * r.bh) rooms.push(r); } catch (e) { /* no room has this number */ } }
const isSmall = (r) => (r.w < 52 || r.h < 36) && r.id !== 919 && r.id !== 918;

const T4 = 9000; // more than there are different tiles
// All rooms with these tiles, one after the other, with an empty border.
function family(tilesAt) {
    const f = { rooms: rooms.filter((r) => r.tilesAt === tilesAt && r.id !== 919) };
    let n = 0;
    for (const r of f.rooms) n += (r.bw + 2) * (r.bh + 2);
    f.look = new Int32Array(n); f.kind = new Uint8Array(n); f.stride = new Int32Array(n); f.of = new Int16Array(n).fill(-1); f.x = new Int16Array(n); f.y = new Int16Array(n);
    f.cls = new Uint8Array(n); f.base = [];
    const tiles = f.rooms[0].pixels, turned = new Map([['', 1]]), ids = new Map(), tile = new Map(), sample = [];
    // The same picture under another number is the same tile. 1: empty.
    const tileId = f.tileId = (e) => {
        if (tile.has(e)) return tile.get(e);
        let s = '';
        for (let y = 0; y < 8; y++) for (let x = 0; x < 8; x++) {
            const xx = e & 0x400 ? 7 - x : x, yy = e & 0x800 ? 7 - y : y;
            s += (tiles[(e & 0x3FF) * 32 + yy * 4 + (xx >> 1)] >> (xx & 1) * 4 & 15).toString(16);
        }
        s = /^0+$/.test(s) ? '' : s + (e >> 12);
        if (!turned.has(s)) turned.set(s, turned.size + 1);
        tile.set(e, turned.get(s));
        sample[turned.get(s)] ??= e;
        return turned.get(s);
    };
    f.tiles = [null]; f.clear = [0]; f.empty = 0; // of each look
    f.blockId = (c) => {
        const t = c.map(tileId), k = t.join();
        if (!ids.has(k)) {
            ids.set(k, ids.size + 1);
            f.tiles.push(t);
            let clear = 0;
            for (let i = 0; i < 256; i++) if (R.pixel(f.rooms[0], c[(i >> 7) * 2 + (i >> 3 & 1)], i & 7, i >> 4 & 7) < 0) clear++;
            f.clear.push(clear);
            if (clear === 256) f.empty = ids.size;
        }
        return ids.get(k);
    };
    // Four tiles as the original game shows them somewhere. Its screen never shows the outermost 8 pixels
    // of a room, nor the lowest 40 (the wide one the lowest 32).
    f.four = new Map(); f.across = new Set(); f.down = new Set();
    f.key = (a, b, c, d) => ((a * T4 + b) * T4 + c) * T4 + d;
    const votes = [];
    n = 0;
    f.rooms.forEach((r, i) => {
        const st = r.bw + 2, id = Array.from(r.cells.subarray(0, r.w * r.h), tileId);
        for (let y = 1; y < r.h - 5; y++) for (let x = 1; x < r.w - 2; x++) {
            const a = y * r.w + x, k = f.key(id[a], id[a + 1], id[a + r.w], id[a + r.w + 1]);
            f.four.set(k, (f.four.get(k) || 0) + 1);
            f.across.add(id[a] * T4 + id[a + 1]).add(id[a + r.w] * T4 + id[a + r.w + 1]);
            f.down.add(id[a] * T4 + id[a + r.w]).add(id[a + 1] * T4 + id[a + r.w + 1]);
        }
        f.base.push(n + st + 1);
        for (let y = 0; y < r.bh; y++) for (let x = 0; x < r.bw; x++) {
            const s = n + (y + 1) * st + x + 1, a = y * 2 * r.w + x * 2;
            const look = f.blockId([r.cells[a], r.cells[a + 1], r.cells[a + r.w], r.cells[a + r.w + 1]]);
            f.look[s] = look; f.kind[s] = r.kind[y * r.bw + x]; f.stride[s] = st; f.of[s] = i; f.x[s] = x; f.y[s] = y;
            (votes[look] ??= new Map()).set(f.kind[s], (votes[look].get(f.kind[s]) || 0) + 1);
        }
        n += st * (r.bh + 2);
    });
    if (turned.size >= T4) throw new Error('too many tiles');
    // What a block looks like counts, not what it hides: a class is what most blocks with this look are.
    f.lookClass = votes.map((v, id) => {
        if (id === f.empty) return OPEN;
        const c = new Map();
        for (const [k, m] of v) c.set(CLASS[k], (c.get(CLASS[k]) || 0) + m);
        if (c.size > 1) c.delete(ODD);
        const most = [...c].sort((a, b) => b[1] - a[1])[0][0];
        return most === OPEN && f.clear[id] < 64 ? BACK : most;
    });
    const L = f.looks = ids.size + 1;
    // The two rows of pixels along each side of a tile, softened: left, right, upper, lower side, 8 places of 4 values.
    const sides = [], sideOf = (t) => {
        if (sides[t]) return sides[t];
        const px = (x, y) => { const c = t === 1 ? -1 : R.pixel(f.rooms[0], sample[t], x, y); return c < 0 ? [0, 0, 0, 40] : [c & 31, c >> 5 & 31, c >> 10 & 31, 0]; };
        return sides[t] = [0, 1, 2, 3].map((k) => {
            const raw = Array.from({ length: 8 }, (v, i) => {
                const [p, q] = k === 0 ? [px(0, i), px(1, i)] : k === 1 ? [px(7, i), px(6, i)] : k === 2 ? [px(i, 0), px(i, 1)] : [px(i, 7), px(i, 6)];
                return p.map((v, c) => (v * 2 + q[c]) / 3);
            }), o = new Float32Array(32);
            for (let i = 0; i < 8; i++) for (let c = 0; c < 4; c++) o[i * 4 + c] = (raw[Math.max(0, i - 1)][c] + 2 * raw[i][c] + raw[Math.min(7, i + 1)][c]) / 4;
            return o;
        });
    };
    // How different two tiles look on one side, at the worst of the 8 places: 0 to 1.
    const differ = (a, b, side) => {
        const p = sideOf(a)[side], q = sideOf(b)[side];
        let worst = 0;
        for (let i = 0; i < 32; i += 4) worst = Math.max(worst, Math.abs(p[i] - q[i]) + Math.abs(p[i + 1] - q[i + 1]) + Math.abs(p[i + 2] - q[i + 2]) + Math.abs(p[i + 3] - q[i + 3]));
        return worst / 93;
    };
    const next = [new Map(), new Map(), new Map(), new Map()], unlike = new Map(); // who is seen beside whom: right of, left of, below, above
    for (const [set, down] of [[f.across, 0], [f.down, 2]]) for (const k of set) {
        const a = Math.floor(k / T4), b = k % T4;
        for (const [m, p, q] of [[next[down], a, b], [next[down + 1], b, a]]) { if (!m.has(p)) m.set(p, []); m.get(p).push(q); }
    }
    // Tiles a and b side by side: 0 if that occurs. Else how different one of them looks there from a tile that
    // does occur beside the other.
    f.unlike = (a, b, down) => {
        const k = a * T4 + b;
        if ((down ? f.down : f.across).has(k)) return 0;
        let v = unlike.get(k * 2 + down);
        if (v !== undefined) return v;
        v = 1;
        for (const c of next[down * 2].get(a) || []) v = Math.min(v, differ(b, c, down * 2));
        for (const c of next[down * 2 + 1].get(b) || []) v = Math.min(v, differ(a, c, down * 2 + 1));
        unlike.set(k * 2 + down, v);
        return v;
    };
    // The cost of four tiles together: 0 as in a real room, or loose, smooth, hard.
    const groups = new Map();
    f.group4 = (a, b, c, d) => {
        const k = f.key(a, b, c, d);
        if (f.four.has(k)) return 0;
        let v = groups.get(k);
        if (v !== undefined) return v;
        const x = Math.max(f.unlike(a, b, 0), f.unlike(c, d, 0), f.unlike(a, c, 1), f.unlike(b, d, 1));
        v = x === 0 ? W.loose : x <= W.most ? Math.round(W.smooth + (W.hard / 2 - W.smooth) * x / W.most) : W.hard + Math.round(Math.min(1, x - W.most) * 150);
        groups.set(k, v);
        return v;
    };
    // The same for a look right of, or below, another: the four tiles at the joint are known.
    f.costR = new Uint8Array(L * L); f.costB = new Uint8Array(L * L); f.whole = new Uint8Array(L);
    for (let a = 1; a < L; a++) {
        const p = f.tiles[a];
        f.whole[a] = f.four.has(f.key(...p)) ? 1 : 0;
        for (let b = 1; b < L; b++) {
            const q = f.tiles[b];
            f.costR[a * L + b] = f.group4(p[1], q[0], p[3], q[2]);
            f.costB[a * L + b] = f.group4(p[2], p[3], q[0], q[1]);
        }
    }
    f.corner = (a, b, c, d) => f.group4(f.tiles[a][3], f.tiles[b][2], f.tiles[c][1], f.tiles[d][0]);
    // Which blocks do meet in a room, as whole blocks; how often a look has open space beside it (bare), and
    // how often it stands on the bottom of the room with nothing but ground below (foot).
    f.right = new Set(); f.below = new Set(); f.group = new Map(); f.places = Array.from({ length: L }, () => []);
    f.bare = new Float64Array(L); f.foot = new Float64Array(L);
    for (let s = 0; s < n; s++) if (f.of[s] >= 0) f.cls[s] = f.lookClass[f.look[s]];
    f.rooms.forEach((r, i) => {
        for (let x = 0; x < r.bw; x++) for (let y = r.bh - FILLER - 1; y >= 0 && y >= r.bh - FILLER - 5; y--) {
            const s = f.base[i] + y * (r.bw + 2) + x;
            if (!SOLID(f.cls[s])) break;
            f.foot[f.look[s]]++;
        }
    });
    let all = 0;
    for (let s = 0; s < n; s++) {
        if (f.of[s] < 0) continue;
        const h = f.rooms[f.of[s]].bh, st = f.stride[s], y = f.y[s];
        if (y >= h - FILLER) continue;
        f.places[f.look[s]].push(s);
        for (const o of [s - 1, s + 1, s - st, s + st]) if (f.of[o] >= 0 && !SOLID(f.cls[o])) f.bare[f.look[s]]++;
        const a = f.look[s], b = f.look[s + 1], c = y + 1 < h - FILLER ? f.look[s + st] : 0, d = c ? f.look[s + st + 1] : 0;
        if (b) f.right.add(a * L + b);
        if (c) f.below.add(a * L + c);
        if (b && c && d) { const k = key4(f, a, b, c, d); f.group.set(k, (f.group.get(k) || 0) + 1); all++; }
    }
    for (let i = 1; i < L; i++) { const m = Math.max(1, f.places[i].length); f.bare[i] /= m; f.foot[i] /= m; }
    // Four blocks that are everywhere in these rooms may be so here, too. The others are noticed when they come again.
    f.common = new Map();
    for (const [k, m] of f.group) f.common.set(k, m / all > 0.006 ? 0 : m / all > 0.002 ? 0.4 : 1.2);
    f.common.set(key4(f, f.empty, f.empty, f.empty, f.empty), 0);
    return f;
}
// How real rooms are built of these looks: how common each one is among those of its class, and how much more often than by
// chance two of them meet. In nats, as costs: 0 is what is to be expected.
function model(f) {
    if (f.model) return f.model;
    const L = f.looks, n = new Float64Array(L), of = new Float64Array(10), R2 = new Map(), B2 = new Map();
    let all = 0;
    for (let a = 1; a < L; a++) { n[a] = f.places[a].length; of[f.lookClass[a]] += n[a]; all += n[a]; }
    for (let a = 1; a < L; a++) for (const s of f.places[a]) {
        const b = f.look[s + 1], c = f.y[s] + 1 < f.rooms[f.of[s]].bh - FILLER ? f.look[s + f.stride[s]] : 0;
        if (b) R2.set(a * L + b, (R2.get(a * L + b) || 0) + 1);
        if (c) B2.set(a * L + c, (B2.get(a * L + c) || 0) + 1);
    }
    const alone = new Float32Array(L), right = new Float32Array(L * L), below = new Float32Array(L * L), SOFT = 3;
    for (let a = 1; a < L; a++) alone[a] = n[a] ? -Math.log(n[a] / of[f.lookClass[a]]) : 9;
    for (const [m, o] of [[R2, right], [B2, below]]) for (let a = 1; a < L; a++) for (let b = 1; b < L; b++) {
        const by = n[a] * n[b] / all; // so many times if it were chance
        o[a * L + b] = Math.max(-4, Math.min(3, -Math.log(((m.get(a * L + b) || 0) + SOFT * by / (by + SOFT) * 0.3 + 0.02) / (by + 0.3))));
    }
    // An edge of the ground, an outline or a ledge has its open side. For each look and side: how often real rooms have something
    // open there. What stands against that costs, for both blocks of the pair.
    const open = (l) => f.lookClass[l] === 2 || l === f.empty, sides = Array.from({ length: 4 }, () => new Float32Array(L)), num = Array.from({ length: 4 }, () => new Float32Array(L));
    for (const [m, i, j] of [[R2, 0, 1], [B2, 2, 3]]) for (const [k, c] of m) { // right, left, below, above
        const a = k / L | 0, b = k % L;
        num[i][a] += c; num[j][b] += c;
        if (open(b)) sides[i][a] += c;
        if (open(a)) sides[j][b] += c;
    }
    const odd = (i, a, b) => (num[i][a] < 2 ? 0 : Math.max(0, -Math.log(((open(b) ? sides[i][a] : num[i][a] - sides[i][a]) + 0.15) / (num[i][a] + 0.3)) - 1.2));
    const rimR = new Float32Array(L * L), rimB = new Float32Array(L * L);
    for (let a = 1; a < L; a++) for (let b = 1; b < L; b++) { rimR[a * L + b] = Math.min(4, odd(0, a, b) + odd(1, b, a)); rimB[a * L + b] = Math.min(4, odd(2, a, b) + odd(3, b, a)); }
    return f.model = { alone, right, below, rimR, rimB };
}
const key4 = (f, a, b, c, d) => ((a * f.looks + b) * 65537 + (c * f.looks + d)) % 9007199254740881;

function random(seed) { let x = seed * 2654435761 + 12345 >>> 0 || 1; return () => { x ^= x << 13; x >>>= 0; x ^= x >>> 17; x ^= x << 5; x >>>= 0; return x / 4294967296; }; }

// The blocks around the room that a picture of 400 * 240 can show, and one row to spare for a shaking screen.
function extent(r) {
    const side = r.w * 8 < 416 ? Math.min(SIDE, Math.ceil((400 - r.w * 8) / 2 / 16)) : 0;
    const top = r.h * 8 < 288 ? Math.ceil((272 - r.h * 8) / 16) + 1 : 0;
    return { side, top };
}

const W = { hard: 60, smooth: 9, loose: 6, most: 0.2, cut: 0.5, strangers: 1.2, group: 0.8, near: 1, reach: 14, bare: 4, foot: 3, strange: 1, hidden: 0.3, visible: 12, deep: 20, loner: 14, dear: 5 };
// What a block of a class costs where the room's edge is of another: further out, next to the edge.
const COST = {
    [GROUND]: { [GROUND]: [0, 0], [OPEN]: [70, 70], [SLOPE]: [30, 30], [LEDGE]: [70, 70], [WATER]: [70, 70] },
    [OPEN]: { [GROUND]: [1.2, 3], [OPEN]: [0, 0], [SLOPE]: [0.6, 1], [LEDGE]: [3, 3], [WATER]: [4, 6] },
    [SLOPE]: { [GROUND]: [0.2, 0.2], [OPEN]: [0.4, 0.4], [SLOPE]: [0.4, 0], [LEDGE]: [3, 3], [WATER]: [3, 3] },
    [LEDGE]: { [GROUND]: [0.5, 0.5], [OPEN]: [0.5, 1], [SLOPE]: [1, 1], [LEDGE]: [0.3, 0], [WATER]: [3, 3] },
    [WATER]: { [GROUND]: [0.8, 1], [OPEN]: [4, 5], [SLOPE]: [1, 1], [LEDGE]: [4, 4], [WATER]: [0, 0] },
    [LAVA]: { [GROUND]: [1, 1], [OPEN]: [4, 4], [SLOPE]: [1, 1], [LEDGE]: [4, 4], [WATER]: [4, 4], [LAVA]: [0, 0] },
};
for (const c in COST) COST[c][BACK] = COST[c][OPEN];
COST[OPEN] = { ...COST[OPEN], [BACK]: [3, 5] };
COST[BACK] = { ...COST[OPEN], [OPEN]: [3, 5], [BACK]: [0, 0] };
COST[ODD] = { ...COST[OPEN], [GROUND]: [1, 1], [BACK]: [4, 6] }; COST[NEVER] = COST[GROUND];

// opt: steps, seed, donors (rooms to use), without (rooms not to use), avoid: looks not to use (their numbers, see look),
// dear: looks to use only where they are needed,
// mirror: [first, last] block rows, see below,
// put: [x, y, width, height, room, source x, source y, flip] pieces set by hand; the rest is found around them. Room 0: nothing
// there. flip: mirrored, source x is what comes leftmost,
// over: like put, but laid over the finished picture, so nothing else changes.
// deep: how many blocks of the room's own ground may be drawn differently (1: the outermost).
function fill(f, room, opt = {}) {
    const w = { ...W, ...opt.weights }, rnd = random(room.id * 7 + (opt.seed || 1)), { side, top } = extent(room);
    const bw = room.bw, bh = room.bh, seen = bh - FILLER, gw = bw + 2 * side + 2, gh = seen + top + 2, G = gw * gh, L = f.looks;
    const own = f.rooms.indexOf(room), at = (x, y) => (y + top + 1) * gw + x + side + 1, ownAt = (x, y) => f.base[own] + y * (bw + 2) + x;
    const src = new Int32Array(G).fill(-1), look = new Int32Array(G), out = new Uint8Array(G), cost = new Array(G), free = [];
    const inside = new Float64Array(G), foot = new Float64Array(G), loner = new Float64Array(G), mine = new Int32Array(G), change = new Array(G);
    const allow = f.rooms.map((r) => (!opt.donors || opt.donors.includes(r.id)) && !(opt.without || []).includes(r.id));
    const strange = new Float64Array(L).fill(w.strange); // looks that the room itself does not have
    for (let y = 0; y < seen; y++) for (let x = 0; x < bw; x++) strange[f.look[ownAt(x, y)]] = 0;
    const shy = new Set([...(opt.avoid || []), ...(opt.dear || [])]);
    for (const i of opt.dear || []) strange[i] = (strange[i] || 0) + w.dear;
    const set = new Int32Array(G).fill(-1), flipped = new Uint8Array(G);
    for (const [x, y, w, h, from, sx, sy, flip] of opt.put || []) {
        const i = from ? f.rooms.findIndex((r) => r.id === from) : -1;
        if (from && i < 0) throw new Error('room ' + from + ' has other tiles');
        for (let v = 0; v < h; v++) for (let u = 0; u < w; u++) {
            const p = at(x + u, y + v);
            if (x + u < -side || x + u >= bw + side || y + v < -top || y + v >= seen) continue;
            set[p] = from ? f.base[i] + (sy + v) * (f.rooms[i].bw + 2) + (flip ? sx - u : sx + u) : f.places[f.empty][0];
            flipped[p] = flip ? 1 : 0;
        }
    }
    // The room's own blocks that may look different: ground with ground above, near an edge that has an outside.
    const plain = (x, y) => x < 0 || x >= bw || y < 0 || y >= seen || f.cls[ownAt(x, y)] === GROUND;
    const pliable = (x, y) => {
        const s = ownAt(x, y), e = Math.min(side ? Math.min(x, bw - 1 - x) : 99, top ? y : 99), deep = opt.deep ?? 1;
        if (e >= deep || f.cls[s] !== GROUND || CLASS[f.kind[s]] !== GROUND || !plain(x, y - 1)) return 0;
        if (e > 0) for (let i = 0; i < 9; i++) if (!plain(x + i % 3 - 1, y + (i / 3 | 0) - 1)) return 0;
        return e + 1;
    };
    for (let y = -top; y < seen; y++) for (let x = -side; x < bw + side; x++) {
        const p = at(x, y), ex = Math.max(0, Math.min(bw - 1, x)), ey = Math.max(0, y), d = Math.max(Math.abs(x - ex), ey - y);
        src[p] = ownAt(ex, ey); look[p] = f.look[src[p]];
        if (set[p] >= 0) { if (!d) mine[p] = src[p]; src[p] = set[p]; look[p] = f.look[set[p]]; out[p] = 1; cost[p] = null; continue; }
        if (!d) {
            const deep = pliable(x, y);
            if (!deep) continue;
            mine[p] = src[p];
            loner[p] = Math.max(1.1, f.bare[look[p]]) + 0.1;
            cost[p] = new Float64Array(10).fill(1e4); cost[p][GROUND] = 0;
            // Every tile that differs has a price, small for those that the original never shows.
            change[p] = [0, 1, 2, 3].map((i) => { const tx = x * 2 + (i & 1), ty = y * 2 + (i >> 1); return tx < 1 || tx > room.w - 2 || ty < 1 ? w.hidden : deep > 1 ? w.deep : w.visible; });
            out[p] = 1; free.push(p);
            continue;
        }
        out[p] = 1; free.push(p);
        const e = f.cls[ownAt(ex, ey)], table = COST[e] || COST[OPEN];
        cost[p] = new Float64Array(10).fill(1e4);
        for (const c in table) cost[p][c] = table[c][d === 1 ? 1 : 0];
        if (table === COST[GROUND]) { loner[p] = Math.max(1.1, f.bare[f.look[ownAt(ex, ey)]]) + 0.1; inside[p] = d > 1 ? w.bare : w.bare / 4; foot[p] = f.foot[f.look[ownAt(ex, ey)]] + 0.2; } else foot[p] = 9;
        if (opt.unary) opt.unary(cost[p], x, y, e, d);
    }
    // Which sources may be used at all.
    const good = new Uint8Array(f.look.length), goodLook = new Uint8Array(L);
    for (let s = 0; s < good.length; s++) {
        if (f.of[s] < 0 || !allow[f.of[s]]) continue;
        const r = f.rooms[f.of[s]], c = f.cls[s];
        good[s] = f.y[s] < r.bh - FILLER && c !== NEVER && c !== ODD && f.whole[f.look[s]] && !(opt.avoid || []).includes(f.look[s]) ? 1 : 0;
        if (good[s]) goodLook[f.look[s]] = 1;
    }
    const places = f.places.map((l) => Int32Array.from(l.filter((s) => good[s]))), around = f.places.map((l) => Int32Array.from(l));
    // Good looks that fit on one side of a look: right, left, below, above.
    const lists = [new Map(), new Map(), new Map(), new Map()], usable = [];
    for (let i = 1; i < L; i++) if (goodLook[i]) usable.push(i);
    const fits = (dir, a) => {
        let l = lists[dir].get(a);
        if (!l) lists[dir].set(a, l = Int32Array.from(usable.filter((b) => (dir === 0 ? f.costR[a * L + b] : dir === 1 ? f.costR[b * L + a] : dir === 2 ? f.costB[a * L + b] : f.costB[b * L + a]) < W.hard)));
        return l;
    };
    const like0 = { taste: 0.5, ...opt.like }, set0 = (p) => set[p] >= 0;
    let report1;
    // like: {alone, pair, luck}: not the cheapest picture but one of those that real rooms could have. Each look at each place gets
    // its own luck, spread as in a draw with these odds, so the cheapest one then is a draw.
    const like = opt.like, M = like ? model(f) : null;
    const luck = (p, l) => { let h = (p * 73856093 ^ l * 19349663 ^ (opt.seed || 1) * 83492791 ^ room.id * 2971215073) >>> 0; h = Math.imul(h ^ h >>> 15, 2246822519) >>> 0; h = Math.imul(h ^ h >>> 13, 3266489917) >>> 0; h = (h ^ h >>> 16) >>> 0; return Math.log(-Math.log((h + 0.5) / 4294967296)); };
    // own: how common a look is counts by rooms built like this one: this room most, one of another material not at all.
    const native = M && like.own ? (() => {
        const n = f.rooms.map(() => new Float64Array(L)), idf = new Float64Array(L), of = new Float64Array(10), sum = new Float64Array(L), c = new Float32Array(L);
        for (let l = 1; l < L; l++) for (const s of f.places[l]) n[f.of[s]][l]++;
        for (let l = 1; l < L; l++) idf[l] = Math.log(1 + f.rooms.length / (1 + n.filter((h) => h[l]).length));
        const v = n.map((h) => { const w = h.map((x, l) => (l === f.empty ? 0 : Math.sqrt(x) * idf[l])), len = Math.hypot(...w) || 1; return w.map((x) => x / len); });
        const me = f.rooms.findIndex((r) => r.id === room.id);
        if (me < 0) return null;
        n.forEach((h, i) => {
            let dot = 0, area = 0;
            for (let l = 1; l < L; l++) { dot += v[i][l] * v[me][l]; area += h[l]; }
            const near = i === me ? 3 : Math.pow(dot, like.own);
            for (let l = 1; l < L; l++) sum[l] += near * h[l] / Math.sqrt(area || 1);
        });
        for (let l = 1; l < L; l++) of[f.lookClass[l]] += sum[l];
        for (let l = 1; l < L; l++) c[l] = Math.min(9, -Math.log((sum[l] + 1e-4 * of[f.lookClass[l]]) / (of[f.lookClass[l]] || 1)));
        return c;
    })() : null;
    const usual = M ? (p, l) => like.alone * (native ? native[l] : M.alone[l]) + like.luck * luck(p, l) : () => 0;
    const rim = (opt.like && opt.like.rim) || 0;
    const goesR = M ? (a, b) => like.pair * M.right[a * L + b] + rim * M.rimR[a * L + b] : () => 0, goesB = M ? (a, b) => like.pair * M.below[a * L + b] + rim * M.rimB[a * L + b] : () => 0;
    if (opt.like && opt.like.whole) transplant();
    // What did the makers of the game put beside an edge like this one? Looks for places in real rooms that have the same blocks
    // on this side of the line, and takes what is beyond the line there in one piece, over as many blocks as it fits.
    // The rest is found around these pieces. whole: how much of the edge they may take.
    function transplant() {
        const r3 = random(room.id * 31 + (opt.seed || 1) * 977), M = model(f), same = (a, b) => (a !== b ? 0 : a === f.empty ? 0.25 : Math.min(1.5, 0.3 + M.alone[a] * 0.2));
        const lines = [];
        if (side) lines.push({ n: seen, deep: side, to: (a, d) => at(-1 - d, a), step: () => -1, along: (st) => st }, { n: seen, deep: side, to: (a, d) => at(bw + d, a), step: () => 1, along: (st) => st });
        if (top) lines.push({ n: bw, deep: top, to: (a, d) => at(a, -1 - d), step: (st) => -st, along: () => 1, up: 1 });
        for (const q of lines) {
            const { n, deep, to, step, along } = q, runs = [], left = step(1) === -1 && !q.up;
            // s0: the block that comes to the first place beyond the line, for the first block along it.
            for (let i = 0; i < f.rooms.length; i++) {
                const d = f.rooms[i], st = d.bw + 2, h = d.bh - FILLER, out1 = step(st), al = along(st), long = q.up ? d.bw : h, wide = q.up ? h : d.bw;
                if (!allow[i]) continue;
                for (let c = 0; c < wide; c++) { // the row or column just beyond the line
                    const b0 = q.up ? f.base[i] + c * st : f.base[i] + c, inn = q.up ? h - 1 - c : left ? d.bw - 1 - c : c;
                    if (inn < 1) continue;
                    const room1 = q.up ? c : left ? c : d.bw - 1 - c; // blocks there are beyond it
                    if (room1 < 1) continue;
                    for (let shift = 1 - long; shift < n; shift++) {
                        let run = null;
                        const from = Math.max(0, -shift), end = Math.min(long, n - shift);
                        const close = () => { if (run && run.len >= 3 && run.sum > 2.5) runs.push(run); run = null; };
                        for (let k = from; k < end; k++) {
                            const a = k + shift, s = b0 + k * al, p = to(a, 0), pin = q.up ? p + gw : left ? p + 1 : p - 1, own1 = look[pin], x1 = f.look[s];
                            let deep1 = 0;
                            let ok = !set0(p) && (q.up ? f.costB[x1 * L + own1] : left ? f.costR[x1 * L + own1] : f.costR[own1 * L + x1]) < W.loose + 1, sum = 0;
                            for (let e = 0; ok && e <= room1 && e < deep; e++) {
                                const z = s + out1 * e, t = to(a, e);
                                if (!good[z] || !cost[t] || cost[t][f.cls[z]] > 3.5 || (like0.bare !== 0 && inside[t] > w.bare / 2 && f.bare[f.look[z]] > 0.6)) break;
                                deep1++;
                            }
                            if (deep1 < 2) ok = false;
                            if (!ok) { close(); continue; }
                            for (let e = 0; e < 3 && e < inn; e++) sum += same(f.look[s - out1 * (e + 1)], look[pin + (q.up ? gw : left ? 1 : -1) * e]) * (e === 0 ? 1 : 0.6);
                            sum += deep1 * 0.12 - 0.8;
                            if (run && run.sum + sum < sum) close();
                            if (!run) run = { i, s, a, al, out1, room1, len: 0, sum: 0, deep: [] };
                            run.deep.push(deep1); run.len++; run.sum += sum;
                            if (run.best === undefined || run.sum > run.best) { run.best = run.sum; run.cut = run.len; }
                        }
                        close();
                    }
                }
            }
            for (const r of runs) { r.len = r.cut; r.v = r.best * (1 + like0.taste * (r3() - 0.5)); }
            runs.sort((a, b) => b.v - a.v);
            const taken = new Uint8Array(n);
            let sum = 0;
            for (const r of runs) {
                if (sum >= n * like0.whole) break;
                if (r.len < 3) continue;
                let clash = false;
                for (let a = r.a - 2; a < r.a + r.len + 2; a++) if (a >= 0 && a < n && taken[a]) { clash = true; break; }
                if (clash) continue;
                for (let k = 0; k < r.len; k++) {
                    taken[r.a + k] = 1;
                    for (let e = 0; e < r.deep[k]; e++) {
                        const p = to(r.a + k, e);
                        if (set0(p)) continue;
                        src[p] = set[p] = r.s + r.al * k + r.out1 * e; look[p] = f.look[src[p]]; cost[p] = null;
                        free.splice(free.indexOf(p), 1);
                    }
                }
                sum += r.len;
                (report1 ??= []).push(`${q.up ? 'top' : left ? 'left' : 'right'} ${r.a}+${r.len} as in ${f.rooms[r.i].id} at ${f.x[r.s]},${f.y[r.s]}, ${r.v.toFixed(1)}`);
            }
        }
    }
    const pairR = (p) => {
        const a = look[p], b = look[p + 1];
        if (!a || !b || !(out[p] | out[p + 1])) return 0;
        const e = f.costR[a * L + b] + goesR(a, b);
        return src[p + 1] === src[p] + 1 ? e : e + (f.right.has(a * L + b) ? w.cut : w.strangers);
    };
    const pairB = (p) => {
        const a = look[p], b = look[p + gw];
        if (!a || !b || !(out[p] | out[p + gw])) return 0;
        const e = f.costB[a * L + b] + goesB(a, b);
        return src[p + gw] === src[p] + f.stride[src[p]] ? e : e + (f.below.has(a * L + b) ? w.cut : w.strangers);
    };
    const win = new Float64Array(G), where = new Map(), isWin = new Uint8Array(G);
    const outWin = (p) => out[p] | out[p + 1] | out[p + gw] | out[p + gw + 1];
    const winKey = (p) => key4(f, look[p], look[p + 1], look[p + gw], look[p + gw + 1]);
    const near = (p, k) => { // the same four blocks nearby
        const common = f.common.get(k);
        if (common === 0) return 0;
        const l = where.get(k), x = p % gw, y = (p / gw) | 0, o = outWin(p);
        let sum = 0;
        for (const q of l) {
            if (q === p || !(o | outWin(q))) continue;
            const dx = Math.abs(q % gw - x), dy = Math.abs(((q / gw) | 0) - y), d = dx > dy ? dx : dy;
            if (d <= w.reach) sum += 1 - (d - 1) / w.reach;
        }
        return sum * w.near * (common === undefined ? 1 : common);
    };
    const put = (p, k) => { let l = where.get(k); if (!l) where.set(k, l = []); l.push(p); };
    const take = (p, k) => { const l = where.get(k), i = l.indexOf(p); l[i] = l[l.length - 1]; l.pop(); };
    for (let y = -top; y < seen - 1; y++) for (let x = -side; x < bw + side - 1; x++) { const p = at(x, y); isWin[p] = 1; put(p, win[p] = winKey(p)); }
    const unary = (p) => {
        const l = look[p];
        if (set[p] >= 0) return 0;
        if (mine[p]) {
            if (src[p] === mine[p]) return (f.whole[l] ? 0 : f.group4(...f.tiles[l])) + (shy.has(l) ? w.dear : 0);
            if (!good[src[p]]) return 1e4;
            const a = f.tiles[f.look[mine[p]]], b = f.tiles[l], c = change[p];
            return cost[p][f.cls[src[p]]] + strange[l] + Math.max(0, f.bare[l] - loner[p]) * w.loner + (a[0] === b[0] ? 0 : c[0]) + (a[1] === b[1] ? 0 : c[1]) + (a[2] === b[2] ? 0 : c[2]) + (a[3] === b[3] ? 0 : c[3]);
        }
        if (!good[src[p]]) return 1e4;
        return usual(p, l) + cost[p][f.cls[src[p]]] + inside[p] * Math.min(1, f.bare[l]) + (loner[p] ? Math.max(0, f.bare[l] - loner[p]) * w.loner : 0) + strange[l]
            + Math.max(0, f.foot[l] - foot[p], foot[p] < 9 ? (foot[p] - f.foot[l] - 0.4) * 0.6 : 0) * w.foot;
    };
    const corner = (p) => f.corner(look[p], look[p + 1], look[p + gw], look[p + gw + 1]);
    // The cost of everything that a change of the rectangle can touch.
    const local = (x0, y0, x1, y1) => {
        let e = 0;
        for (let y = y0; y <= y1; y++) for (let p = at(x0, y), n = x1 - x0 + 1; n--; p++) if (out[p]) e += unary(p);
        for (let y = y0; y <= y1; y++) for (let p = at(x0, y) - 1, n = x1 - x0 + 2; n--; p++) e += pairR(p);
        for (let y = y0 - 1; y <= y1; y++) for (let p = at(x0, y), n = x1 - x0 + 1; n--; p++) e += pairB(p);
        for (let y = y0 - 1; y <= y1; y++) for (let p = at(x0, y) - 1, n = x1 - x0 + 2; n--; p++) {
            if (!isWin[p] || !outWin(p)) continue;
            if (!f.group.has(win[p])) e += w.group;
            e += corner(p) + near(p, win[p]);
        }
        return e;
    };
    const windows = (x0, y0, x1, y1) => {
        for (let y = y0 - 1; y <= y1; y++) for (let p = at(x0, y) - 1, n = x1 - x0 + 2; n--; p++) {
            if (!isWin[p]) continue;
            const k = winKey(p);
            if (k === win[p]) continue;
            take(p, win[p]);
            put(p, win[p] = k);
        }
    };
    const old = new Int32Array(400), oldPlace = new Int32Array(400), pool = new Int32Array(L);
    const dirs = [1, -1, gw, -gw];
    // Block p alone: something that fits all its neighbours, or all but the corners.
    const fitting = (p) => {
        const l = look[p - 1], r = look[p + 1], u = look[p - gw], d = look[p + gw];
        let best = null;
        for (const [dir, a] of [[0, l], [1, r], [2, u], [3, d]]) if (a) { const c = fits(dir, a); if (!best || c.length < best.length) best = c; }
        if (!best) return 0;
        let n = 0;
        for (const b of best) if ((l ? f.costR[l * L + b] : 0) < W.hard && (r ? f.costR[b * L + r] : 0) < W.hard && (u ? f.costB[u * L + b] : 0) < W.hard && (d ? f.costB[b * L + d] : 0) < W.hard) pool[n++] = b;
        return n;
    };
    const anneal = (steps, hot, cold, area) => {
        for (let i = 0; i < steps; i++) {
            const T = hot * Math.pow(cold / hot, i / steps), p = area[rnd() * area.length | 0], what = rnd();
            let s, big = [2, 5, 9][rnd() * 3 | 0];
            if (mine[p] && rnd() < 0.3) { s = mine[p]; big = rnd() < 0.5 ? 1 : 4; }
            else if (what < 0.62) {
                const dir = rnd() * 4 | 0, l = around[look[p + dirs[dir]]] || [];
                if (!l.length) continue;
                const o = l[rnd() * l.length | 0];
                s = dir === 0 ? o - 1 : dir === 1 ? o + 1 : dir === 2 ? o - f.stride[o] : o + f.stride[o];
            } else if (what < 0.92) {
                const n = fitting(p);
                if (!n) continue;
                const l = places[pool[rnd() * n | 0]];
                s = l[rnd() * l.length | 0];
                big = rnd() < 0.5 ? 1 : 3;
            } else { const l = places[look[p]]; if (!l.length) continue; s = l[rnd() * l.length | 0]; }
            if (f.of[s] < 0 || (!good[s] && s !== mine[p])) continue;
            const px = p % gw - side - 1, py = ((p / gw) | 0) - top - 1, st = f.stride[s], r = f.rooms[f.of[s]];
            const x0 = Math.max(px - (rnd() * big | 0), -side, px - f.x[s]), y0 = Math.max(py - (rnd() * big | 0), -top, py - f.y[s]);
            const x1 = Math.min(px + (rnd() * big | 0), bw + side - 1, px + r.bw - 1 - f.x[s]), y1 = Math.min(py + (rnd() * big | 0), seen - 1, py + r.bh - FILLER - 1 - f.y[s]);
            const before = local(x0, y0, x1, y1);
            let n = 0, changed = false;
            for (let y = y0; y <= y1; y++) for (let x = x0; x <= x1; x++) {
                const c = at(x, y), from = s + (y - py) * st + (x - px);
                if (!out[c] || set[c] >= 0 || (!good[from] && from !== mine[c])) continue;
                oldPlace[n] = c; old[n++] = src[c];
                if (src[c] !== from) changed = true;
                src[c] = from; look[c] = f.look[from];
            }
            if (!changed) continue;
            windows(x0, y0, x1, y1);
            const after = local(x0, y0, x1, y1);
            if (after <= before || rnd() < Math.exp((before - after) / T)) continue;
            while (n--) { src[oldPlace[n]] = old[n]; look[oldPlace[n]] = f.look[old[n]]; }
            windows(x0, y0, x1, y1);
        }
    };
    // The places where four tiles are not as in a real room: [cost, block, 1 (in it), 2 (to its right), 3 (below) or 4 (corner)].
    const broken = (least = W.hard) => {
        const l = [], note = (c, p, n) => { if (c >= least) l.push([c, p, n]); };
        for (let y = -top; y < seen; y++) for (let x = -side; x < bw + side; x++) {
            const p = at(x, y), any = (q) => look[q] && (out[p] | out[q]);
            if (out[p] && !f.whole[look[p]]) note(f.group4(...f.tiles[look[p]]), p, 1);
            if (any(p + 1)) note(f.costR[look[p] * L + look[p + 1]], p, 2);
            if (any(p + gw)) note(f.costB[look[p] * L + look[p + gw]], p, 3);
            if (isWin[p] && outWin(p)) note(corner(p), p, 4);
        }
        return l;
    };
    // Around what is still broken, start again a little warmer, and keep it only if that helps.
    const energy = () => local(-side, -top, bw + side - 1, seen - 1);
    const settle = (rounds) => {
        for (let round = 0, now = broken(); round < rounds && now.length; round++) {
            const c = now[rnd() * now.length | 0][1], reach = 2 + round % 4, cx = c % gw, cy = (c / gw) | 0;
            const area = free.filter((p) => Math.abs(p % gw - cx) <= reach && Math.abs(((p / gw) | 0) - cy) <= reach);
            const keep = free.map((p) => src[p]), e = energy();
            anneal(area.length * 400, 4 + round % 3 * 3, 0.05, area);
            const then = broken();
            if (then.length < now.length || (then.length === now.length && energy() <= e)) { now = then; continue; }
            free.forEach((p, i) => { src[p] = keep[i]; look[p] = f.look[keep[i]]; });
            windows(-side + 1, -top + 1, bw + side - 1, seen - 1);
        }
    };
    // Whatever hangs in the open sky and has no contact with the room goes away.
    const drop = () => {
        const sky = places[f.empty], seenAt = new Uint8Array(G);
        if (!f.empty || !sky.length) return;
        for (const p0 of free) {
            if (seenAt[p0] || mine[p0] || look[p0] === f.empty) continue;
            const part = [p0];
            let held = false;
            seenAt[p0] = 1;
            for (let i = 0; i < part.length; i++) for (const o of dirs) {
                const q = part[i] + o;
                if (!look[q] || look[q] === f.empty || seenAt[q]) continue;
                if (!out[q] || mine[q] || set[q] >= 0) { held = true; continue; }
                seenAt[q] = 1; part.push(q);
            }
            if (held) continue;
            for (const p of part) { src[p] = sky[0]; look[p] = f.empty; }
        }
        windows(-side + 1, -top + 1, bw + side - 1, seen - 1);
    };
    // Small blocks and platforms that float freely are taken out, where the sky then fits as well as they did.
    const clean = () => {
        const sky = places[f.empty], seenAt = new Uint8Array(G), firm = (p) => look[p] && (SOLID(f.lookClass[look[p]]) || f.lookClass[look[p]] === LEDGE);
        if (!f.empty || !sky.length) return;
        const price = () => broken(1).reduce((a, b) => a + b[0], 0);
        let now = price();
        for (const p0 of free) {
            if (seenAt[p0] || !firm(p0)) continue;
            const part = [p0];
            let held = false;
            seenAt[p0] = 1;
            for (let i = 0; i < part.length; i++) for (const o of [...dirs, gw + 1, gw - 1, -gw + 1, -gw - 1]) {
                const q = part[i] + o;
                if (!look[q]) { if (dirs.includes(o)) held = true; continue; } // it may go on outside the picture
                if (!firm(q) || seenAt[q]) continue;
                if (!out[q] || mine[q] || set[q] >= 0) { held = true; continue; }
                seenAt[q] = 1; part.push(q);
            }
            if (held || part.length > 12 || mine[p0]) continue;
            // What hangs on it, like leaves or its shadow, goes with it if nothing else holds it.
            const more = new Set();
            for (const p of part) for (const o of dirs) {
                const q = p + o;
                if (out[q] && !mine[q] && set[q] < 0 && !firm(q) && look[q] !== f.empty && f.lookClass[look[q]] !== BACK && !dirs.some((d) => firm(q + d) && !part.includes(q + d))) more.add(q);
            }
            for (const l of [[...part, ...more], part]) {
                const keep = l.map((p) => src[p]);
                for (const p of l) { src[p] = sky[0]; look[p] = f.empty; }
                const then = price();
                if (then <= now) { now = then; report0.floating += part.length; break; }
                l.forEach((p, i) => { src[p] = keep[i]; look[p] = f.look[keep[i]]; });
            }
        }
        windows(-side + 1, -top + 1, bw + side - 1, seen - 1);
    };
    const report0 = { floating: 0 };
    // ---- The way along the outside: up the left side, along the top, down the right side.
    const order = [], isOwn = (x, y) => x >= 0 && x < bw && y >= 0;
    const go = (x, y) => { const p = at(x, y); if (out[p] && set[p] < 0 && !order.includes(p)) order.push(p); };
    const ups = Array.from({ length: seen }, (v, y) => (top ? seen - 1 - y : y));
    if (side) for (const y of ups) for (let d = 0; d <= side; d++) go(-d, y);
    if (top) {
        if (side) for (let y = -1; y >= -top; y--) for (let x = -1; x >= -side; x--) go(x, y);
        for (let x = 0; x < bw; x++) for (let y = 0; y >= -top; y--) go(x, y);
        if (side) for (let x = bw; x < bw + side; x++) for (let y = -1; y >= -top; y--) go(x, y);
    }
    if (side) for (let y = 0; y < seen; y++) for (let d = 0; d <= side; d++) go(bw - 1 + d, y);

    // What it still costs, at least, to get along the room's edge from here to the end, for each look at each
    // place next to the room. Only the blocks beside the room count, so it is a chain and can be solved.
    const price = (p, b, s) => { const a = look[p], c = src[p]; look[p] = b; src[p] = s; const u = unary(p); look[p] = a; src[p] = c; return u; };
    const sourceOf = (b) => places[b][0];
    const options = order.map(() => null), pos = new Int32Array(G).fill(-1);
    order.forEach((p, i) => { pos[p] = i; });
    const optionsOf = (p) => {
        const i = pos[p];
        if (options[i]) return options[i];
        const l = [];
        if (mine[p]) l.push([f.look[mine[p]], mine[p], price(p, f.look[mine[p]], mine[p])]);
        for (const b of usable) { if (mine[p] && b === f.look[mine[p]]) continue; const s = sourceOf(b), u = price(p, b, s); if (u < 1e3) l.push([b, s, u]); }
        l.sort((a, b) => a[2] - b[2]);
        return options[i] = l;
    };
    const search = (beam) => {
        const n = order.length;
        for (const p of order) { look[p] = 0; src[p] = -1; }
        const fixed = Int32Array.from(look), fixedSrc = Int32Array.from(src);
        // The chain, from its end backwards: first[i] is the cost to go for each look of cell chain[i].
        const chain = order.filter((p) => {
            const x = p % gw - side - 1, y = ((p / gw) | 0) - top - 1;
            return !isOwn(x, y) && x >= -1 && x <= bw && y >= -1;
        });
        const toGo = new Map();
        const ringOf = (p) => { // the room's block beside it, if there is one
            const x = p % gw - side - 1, y = ((p / gw) | 0) - top - 1;
            return x < 0 && y >= 0 ? [p + 1, 1] : x >= bw && y >= 0 ? [p - 1, 0] : y < 0 && x >= 0 && x < bw ? [p + gw, 3] : null;
        };
        const alone = (p, b, u) => { // the look b here, with the best own block beside it
            const r = ringOf(p);
            if (!r) return u;
            const [q, dir] = r, fit = (a) => (dir === 1 ? f.costR[b * L + a] : dir === 0 ? f.costR[a * L + b] : f.costB[b * L + a]);
            if (fixed[q]) return u + fit(fixed[q]);
            let best = 1e9;
            for (const [a, , c] of optionsOf(q)) { if (c >= best) break; best = Math.min(best, c + fit(a)); }
            return u + best;
        };
        for (let i = chain.length - 1; i >= 0; i--) {
            const p = chain[i], next = i + 1 < chain.length ? chain[i + 1] : -1, d = next - p, go = new Float64Array(L).fill(1e6);
            const linked = next >= 0 && (d === 1 || d === gw || d === -gw), then = next >= 0 ? toGo.get(next) : null;
            let least = 0;
            if (then) { least = 1e9; for (const [b, , u] of optionsOf(next)) least = Math.min(least, then.own[b]); }
            const own1 = new Float64Array(L).fill(1e6);
            for (const [b, , u] of optionsOf(p)) {
                let rest = least;
                if (linked) {
                    rest = 1e9;
                    for (const [c] of optionsOf(next)) if (then.own[c] < rest) rest = Math.min(rest, then.own[c] + (d === 1 ? f.costR[b * L + c] : d === gw ? f.costB[b * L + c] : f.costB[c * L + b]));
                }
                go[b] = rest;
                own1[b] = rest + alone(p, b, u);
            }
            toGo.set(p, { go, own: own1 });
        }
        // After cell order[i] the chain is at chain cell upTo[i].
        let states = [{ look: Uint16Array.from(fixed), src: Int32Array.from(fixedSrc), cost: 0, rest: 0 }];
        const shown = new Uint8Array(G);
        for (let y = -top; y < seen; y++) for (let x = -side; x < bw + side; x++) shown[at(x, y)] = 1;
        for (let i = 0; i < n; i++) {
            const p = order[i], opts = optionsOf(p), priceOf = new Float64Array(L).fill(1e9), kids = [], h = toGo.get(p);
            for (const [b, , u] of opts) priceOf[b] = Math.min(priceOf[b], u);
            // Cells that later ones will touch.
            const front = [];
            for (let k = 0; k <= i; k++) {
                const q = order[k];
                for (const o of [1, -1, gw, -gw, gw + 1, gw - 1, -gw + 1, -gw - 1]) if (pos[q + o] > i) { front.push(q); break; }
            }
            for (let k = 0; k < states.length; k++) {
                const S = states[k], K = S.look, l = K[p - 1], r = K[p + 1], u = K[p - gw], d = K[p + gw];
                const ul = K[p - gw - 1], ur = K[p - gw + 1], dl = K[p + gw - 1], dr = K[p + gw + 1];
                let list = null;
                for (const [dir, a] of [[0, l], [1, r], [2, u], [3, d]]) if (a) { const c = fits(dir, a); if (!list || c.length < list.length) list = c; }
                const hard = (b) => {
                    let e = (l ? f.costR[l * L + b] : 0) + (r ? f.costR[b * L + r] : 0) + (u ? f.costB[u * L + b] : 0) + (d ? f.costB[b * L + d] : 0);
                    if (e >= W.hard) return e;
                    if (ul && u && l) e += f.corner(ul, u, l, b);
                    if (u && ur && r) e += f.corner(u, ur, b, r);
                    if (l && dl && d) e += f.corner(l, b, dl, d);
                    if (r && d && dr) e += f.corner(b, r, d, dr);
                    return e;
                };
                const add = (b, bad) => {
                    // From where: best the place that goes on from a neighbour.
                    let s = -1, cut = 1e9;
                    const seams = (s) => {
                        let e = M ? (l ? goesR(l, b) : 0) + (r ? goesR(b, r) : 0) + (u ? goesB(u, b) : 0) + (d ? goesB(b, d) : 0) : 0;
                        if (l) e += S.src[p - 1] + 1 === s ? 0 : f.right.has(l * L + b) ? w.cut : w.strangers;
                        if (r) e += S.src[p + 1] - 1 === s ? 0 : f.right.has(b * L + r) ? w.cut : w.strangers;
                        if (u) e += S.src[p - gw] + f.stride[S.src[p - gw]] === s ? 0 : f.below.has(u * L + b) ? w.cut : w.strangers;
                        if (d) e += S.src[p + gw] - f.stride[S.src[p + gw]] === s ? 0 : f.below.has(b * L + d) ? w.cut : w.strangers;
                        return e;
                    };
                    const own1 = mine[p] && b === f.look[mine[p]];
                    if (own1) s = mine[p], cut = seams(s);
                    else {
                        for (const c of [l && S.src[p - 1] + 1, r && S.src[p + 1] - 1, u && S.src[p - gw] + f.stride[S.src[p - gw]], d && S.src[p + gw] - f.stride[S.src[p + gw]]])
                            if (c && good[c] && f.look[c] === b) { const e = seams(c); if (e < cut) cut = e, s = c; }
                        if (s < 0) { const m = places[b]; s = m[rnd() * m.length | 0]; cut = seams(s); }
                    }
                    let e = priceOf[b] + bad + cut;
                    for (const [a1, a2, a3, a4] of [[ul, u, l, b], [u, ur, b, r], [l, b, dl, d], [b, r, d, dr]])
                        if (a1 && a2 && a3 && a4 && !f.group.has(key4(f, a1, a2, a3, a4))) e += w.group;
                    const rest = h ? h.go[b] : S.rest;
                    kids.push({ k, b, s, cost: S.cost + e, rest, f: S.cost + e + rest + rnd() * 0.4 });
                };
                let any = 0;
                const own1 = mine[p] ? f.look[mine[p]] : 0;
                if (own1) { add(own1, hard(own1)); any = 1; }
                for (const b of list || usable) {
                    if (b === own1 || priceOf[b] >= 1e3) continue;
                    const e = hard(b);
                    if (e < W.hard) { add(b, e); any++; }
                }
                if (!any) {
                    const l2 = opts.map(([b, , u1]) => [b, hard(b), u1]).sort((a, b) => a[1] + a[2] - b[1] - b[2]).slice(0, 6);
                    for (const [b, m] of l2) add(b, m);
                }
            }
            kids.sort((a, b) => a.f - b.f);
            // The same four blocks nearby: only for those that have a chance.
            kids.length = Math.min(kids.length, beam * 4);
            for (const c of kids) {
                const K = states[c.k].look, was = K[p];
                let e = 0;
                K[p] = c.b;
                for (const q0 of [p - gw - 1, p - gw, p - 1, p]) {
                    const a1 = K[q0], a2 = K[q0 + 1], a3 = K[q0 + gw], a4 = K[q0 + gw + 1];
                    if (!a1 || !a2 || !a3 || !a4) continue;
                    const common = f.common.get(key4(f, a1, a2, a3, a4)) ?? 1;
                    if (common === 0) continue;
                    const cx = q0 % gw, cy = (q0 / gw) | 0, x0 = Math.max(1, cx - w.reach), x1 = Math.min(gw - 3, cx + w.reach), y0 = Math.max(1, cy - w.reach), y1 = Math.min(gh - 3, cy + w.reach);
                    for (let yy = y0; yy <= y1; yy++) for (let q = yy * gw + x0, m = x1 - x0 + 1; m--; q++)
                        if (K[q] === a1 && K[q + 1] === a2 && K[q + gw] === a3 && K[q + gw + 1] === a4 && q !== q0)
                            e += w.near * (1 - (Math.max(Math.abs(q % gw - cx), Math.abs(yy - cy)) - 1) / w.reach) * common;
                }
                K[p] = was;
                c.cost += e; c.f += e;
            }
            kids.sort((a, b) => a.f - b.f);
            const known = new Set(), next = [];
            for (const c of kids) {
                const S = states[c.k];
                let key = c.b;
                for (const q of front) if (q !== p) key = (key * 1000003 + S.look[q]) % 9007199254740881 % 4503599627;
                if (front.includes(p)) key = key * 7 + 1;
                if (known.has(key)) continue;
                known.add(key);
                const t = { look: S.look.slice(), src: S.src.slice(), cost: c.cost, rest: c.rest };
                t.look[p] = c.b; t.src[p] = c.s;
                next.push(t);
                if (next.length >= beam) break;
            }
            states = next;
        }
        for (const p of order) { look[p] = states[0].look[p]; src[p] = states[0].src[p]; }
    };
    if (free.length) {
        search(opt.beam || 400);
        for (let y = -top; y < seen - 1; y++) for (let x = -side; x < bw + side - 1; x++) { const p = at(x, y); if (win[p] !== winKey(p)) { take(p, win[p]); put(p, win[p] = winKey(p)); } }
        if (opt.log) console.log('search', energy().toFixed(1), broken().length);
        anneal(Math.round((opt.steps ?? 500) * free.length), opt.hot || 1, 0.05, free);
        settle(opt.rounds ?? 30);
        drop();
        clean();
    }
    const all = []; // free ones and those set by hand
    for (let p = 0; p < G; p++) if (out[p]) all.push(p);
    const spot = (p) => [p % gw - side - 1, ((p / gw) | 0) - top - 1], left = broken(1);
    const report = { room: room.id, blocks: free.length, energy: +energy().toFixed(1), ...report0, ...(report1 && { pieces: report1 }), ...Object.fromEntries([['hard', W.hard, 1e9], ['smooth', W.smooth, W.hard - 1], ['loose', W.loose, W.loose]].map(([k, c, d]) => [k, left.filter((b) => b[0] >= c && b[0] <= d).map((b) => spot(b[1]).join() + '/' + b[2])])), changed: all.filter((p) => mine[p] && look[p] !== f.look[mine[p]]).map((p) => spot(p).join() + (f.tiles[look[p]].some((t, i) => t !== f.tiles[f.look[mine[p]]][i] && (!change[p] || change[p][i] > 1)) ? '!' : '')) };
    const cells = [];
    for (const p of all) if (!mine[p] || look[p] !== f.look[mine[p]]) { const [x, y] = spot(p); cells.push({ x, y, room: f.rooms[f.of[src[p]]].id, sx: f.x[src[p]], sy: f.y[src[p]], ...(flipped[p] ? { flip: true } : {}) }); }
    // Rows whose picture is one painting that ends at the room's edge: it goes on as its mirror image.
    const placed = new Map(cells.map((c) => [c.x + ',' + c.y, c]));
    for (const [y0, y1] of opt.mirror || []) for (const c of cells) {
        if (c.y < y0 || c.y > y1 || (c.x >= 0 && c.x < bw)) continue;
        const x = c.x < 0 ? -1 - c.x : 2 * bw - 1 - c.x, from = placed.get(x + ',' + c.y) || { room: room.id, sx: x, sy: c.y };
        Object.assign(c, { room: from.room, sx: from.sx, sy: from.sy, flip: !from.flip });
    }
    lay(f, room, cells, opt.over);
    return { room, side, top, cells, report };
}
// Pieces laid over the finished picture; around them everything stays as it is.
function lay(f, room, cells, over) {
    const { side, top } = extent(room), none = f.places[f.empty][0];
    for (const [x, y, w, h, from, sx, sy, flip] of over || []) for (let v = 0; v < h; v++) for (let u = 0; u < w; u++) {
        const cx = x + u, cy = y + v, i = cells.findIndex((c) => c.x === cx && c.y === cy);
        if (cx < -side || cx >= room.bw + side || cy < -top || cy >= room.bh) continue;
        if (i >= 0) cells.splice(i, 1);
        if (from === room.id && sx + u === cx && sy + v === cy && !flip) continue; // the room's own block again
        cells.push({ x: cx, y: cy, room: from || f.rooms[f.of[none]].id, sx: from ? (flip ? sx - u : sx + u) : f.x[none], sy: from ? sy + v : f.y[none], ...(flip ? { flip: true } : {}) });
    }
}
module.exports = { lay, rooms, isSmall, family, fill, extent, CLASS, FILLER, SIDE };
