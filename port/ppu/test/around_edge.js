// The room's outermost blocks. Of these only the half that the original never shows can be drawn differently (see
// PPU_AROUND_OWN), the other half is always the room's own. fit() finds for each such half what goes with the other
// half, with what is outside and with what is above and below: the block's own, or another block of the same ground.
// The blocks next to it outside can change with it.
'use strict';
const R = require('./around_rom.js'), F = require('./around_fill.js');
const NEVER = F.CLASS[28], hard = (kind) => (R.attr(kind) & 0x200) !== 0 && F.CLASS[kind] !== NEVER;
const FLIPPED = 1.5, OTHER = 0.75, BROKEN = 12; // what a mirrored piece costs, any that is not the room's own, and a block that no room has
const SWEEPS = 6, NOTHING = -1; // the second: outside, and the table has nothing for it

const turn = (c) => [c[1] ^ 0x400, c[0] ^ 0x400, c[3] ^ 0x400, c[2] ^ 0x400];
const blockAt = (s, x, y) => { const a = y * 2 * s.w + x * 2; return [s.cells[a], s.cells[a + 1], s.cells[a + s.w], s.cells[a + s.w + 1]]; };

const KNOWN = new Map();
function known(tilesAt) { // what is next to what in the rooms with these tiles, and which blocks are ground
    if (KNOWN.has(tilesAt)) return KNOWN.get(tilesAt);
    const k = { four: new Set(), across: new Set(), down: new Set(), blocks: [] }, seen = new Map();
    for (const q of F.rooms) {
        if (q.tilesAt !== tilesAt || q.id === 919) continue;
        const s = R.room(q.id);
        for (let y = 0; y < s.h - 5; y++) for (let x = 0; x < s.w - 1; x++) {
            const a = y * s.w + x, c = [s.cells[a], s.cells[a + 1], s.cells[a + s.w], s.cells[a + s.w + 1]];
            for (const d of [c, turn(c)]) {
                if (x > 0 && y > 0 && x < s.w - 2) k.four.add(d.join());
                k.across.add(d[0] + ',' + d[1]).add(d[2] + ',' + d[3]);
                k.down.add(d[0] + ',' + d[2]).add(d[1] + ',' + d[3]);
            }
        }
        for (let y = 0; y < s.bh - F.FILLER; y++) for (let x = 0; x < s.bw; x++) for (const flip of [0, 1]) {
            const c = flip ? turn(blockAt(s, x, y)) : blockAt(s, x, y), key = c.join();
            if (!seen.has(key)) seen.set(key, { c, room: s.id, sx: x, sy: y, flip, ground: 0, all: 0 });
            const e = seen.get(key);
            e.ground += hard(s.kind[y * s.bw + x]);
            e.all++;
        }
    }
    k.whole = new Set(seen.keys());
    k.blocks = [...seen.values()].filter((e) => e.ground * 2 > e.all);
    KNOWN.set(tilesAt, k);
    return k;
}
// How much the colours jump between two tiles, 0 to 93.
const STEPS = new Map();
function step(r, a, b, down) {
    const key = r.tilesAt * 2 + (down ? 1 : 0) + ':' + a + ',' + b;
    let v = STEPS.get(key);
    if (v !== undefined) return v;
    v = 0;
    for (let i = 0; i < 8; i++) {
        const p = down ? R.pixel(r, a, i, 7) : R.pixel(r, a, 7, i), q = down ? R.pixel(r, b, i, 0) : R.pixel(r, b, 0, i);
        v += p < 0 || q < 0 ? (p === q ? 0 : 93) : Math.abs((p & 31) - (q & 31)) + Math.abs((p >> 5 & 31) - (q >> 5 & 31)) + Math.abs((p >> 10) - (q >> 10));
    }
    STEPS.set(key, v /= 8);
    return v;
}

const OPEN = new Map();
function holes(r, t) { // pixels of a tile without a colour
    const key = r.tilesAt + ':' + t;
    if (!OPEN.has(key)) { let n = 0; for (let i = 0; i < 64; i++) n += R.pixel(r, t, i & 7, i >> 3) < 0; OPEN.set(key, n); }
    return OPEN.get(key);
}

// cells: as in around_table.js, changed in place. keep: blocks that are not to be touched, 'x,y'.
// pick: which of the two results a group of blocks takes, 0 or 1, by 'x,y' of any block in it; the others take the cheaper one.
function fit(r0, cells, keep = new Set(), pick = {}, seen = null) {
    const r = R.room(r0.id), k = known(r.tilesAt), put = new Map(cells.map((c) => [c.x + ',' + c.y, c]));
    const hidden = (x, y) => x === 0 || x === r.w - 1 || y === 0, inside = (x, y) => x >= 0 && x < r.w && y >= 0;
    const of = (c) => { const b = blockAt(R.room(c.room), c.sx, c.sy); return c.flip ? turn(b) : b; };
    const looks = new Map([...put].map(([key, c]) => [key, of(c)]));
    const at = (x, y) => {
        if (inside(x, y) && !hidden(x, y)) return r.cells[y * r.w + x];
        const b = looks.get((x >> 1) + ',' + (y >> 1));
        return b ? b[(y & 1) * 2 + (x & 1)] : inside(x, y) ? r.cells[y * r.w + x] : NOTHING;
    };
    const open = (t) => holes(r, t);
    const joint = (x, y) => {
        const a = at(x, y), b = at(x + 1, y), c = at(x, y + 1), d = at(x + 1, y + 1);
        if (k.four.has(a + ',' + b + ',' + c + ',' + d)) return 0;
        let sum = 0;
        if (a < 0 || b < 0 || c < 0 || d < 0) { // nothing is drawn there, and only the rest has to go together
            for (const [p, q, down] of [[a, b, 0], [c, d, 0], [a, c, 1], [b, d, 1]]) if (p >= 0 && q >= 0 && !(down ? k.down : k.across).has(p + ',' + q)) sum += 1 + step(r, p, q, down) / 4;
            return sum;
        }
        for (const [p, q, down] of [[a, b, 0], [c, d, 0], [a, c, 1], [b, d, 1]]) if (!(down ? k.down : k.across).has(p + ',' + q)) sum += 1 + step(r, p, q, down) / 4;
        return sum || 1;
    };
    const cost = (x, y) => { let s = 0; for (let v = y * 2 - 1; v <= y * 2 + 1; v++) for (let u = x * 2 - 1; u <= x * 2 + 1; u++) s += joint(u, v); return s + (k.whole.has([0, 1, 2, 3].map((i) => at(x * 2 + (i & 1), y * 2 + (i >> 1))).join()) ? 0 : BROKEN); };
    const todo = [];
    for (const [key, c] of put) {
        if (!inside(c.x * 2, c.y * 2) || c.y >= r.bh - F.FILLER || keep.has(key)) continue;
        // Only where the block and the room's own were taken as a whole.
        const own = blockAt(r, c.x, c.y);
        if (looks.get(key).some((e, i) => e !== own[i] && !hidden(c.x * 2 + (i & 1), c.y * 2 + (i >> 1)))) todo.push([c.x, c.y, key, own]);
    }
    // The blocks next to them outside, where there is ground already: these can change too, and as a whole.
    const ground = new Set(k.blocks.map((e) => e.c.join())), free = new Set();
    for (const [x, y] of todo.slice()) for (let v = y - 1; v <= y + 1; v++) for (let u = x - 1; u <= x + 1; u++) {
        const key = u + ',' + v;
        if (inside(u * 2, v * 2) || v >= r.bh - F.FILLER || free.has(key) || keep.has(key) || !put.has(key) || !ground.has(looks.get(key).join())) continue;
        free.add(key);
        todo.push([u, v, key, looks.get(key), put.get(key)]);
    }
    todo.sort((a, b) => a[1] - b[1] || a[0] - b[0]);
    const before = todo.map(([x, y]) => cost(x, y));
    // Twice: from the room's own blocks, where first only what is outside is fitted to them, and from what is there now.
    const start = new Map(put), shown = new Map(looks);
    const search = (own_first) => {
        put.clear(); looks.clear();
        for (const [key, c] of start) { put.set(key, c); looks.set(key, shown.get(key)); }
        if (own_first) for (const [, , key, own, was] of todo) if (!was) { looks.set(key, own); put.delete(key); }
        for (let n = 0; n < SWEEPS; n++) {
            let changed = own_first && n < 2;
            for (const [x, y, key, own, was] of todo) {
                if (own_first && n < 2 && !was) continue;
                const now = looks.get(key), tried = new Set();
                looks.set(key, own);
                let best = { price: cost(x, y), look: own, cell: was || null };
                for (const e of k.blocks) {
                    const half = (was ? e.c : e.c.filter((_, i) => hidden(x * 2 + (i & 1), y * 2 + (i >> 1)))).join();
                    if (tried.has(half)) continue;
                    tried.add(half);
                    if (e.c.some((t, i) => (was || hidden(x * 2 + (i & 1), y * 2 + (i >> 1))) && open(t) > open(own[i]))) continue; // never a hole
                    looks.set(key, e.c);
                    const price = cost(x, y) + OTHER + (e.flip ? FLIPPED : 0);
                    if (price < best.price) best = { price, look: e.c, cell: { x, y, room: e.room, sx: e.sx, sy: e.sy, ...(e.flip ? { flip: true } : {}) } };
                }
                looks.set(key, best.look);
                if (best.look.join() !== now.join()) changed = true;
                if (best.cell) put.set(key, best.cell); else put.delete(key);
            }
            if (!changed) break;
        }
        return { put: new Map(put), looks: new Map(looks), cost: new Map(todo.map(([x, y, key]) => [key, cost(x, y)])) };
    };
    const tries = [search(true), search(false)], group = new Map(), spots = new Map(todo.map((e) => [e[2], e]));
    // The better one of both, for each group of blocks that touch.
    for (const [, , lead] of todo) {
        if (group.has(lead)) continue;
        const list = [lead];
        group.set(lead, lead);
        for (const key of list) {
            const [x, y] = spots.get(key);
            for (let v = y - 1; v <= y + 1; v++) for (let u = x - 1; u <= x + 1; u++) {
                const next = u + ',' + v;
                if (spots.has(next) && !group.has(next)) { group.set(next, lead); list.push(next); }
            }
        }
        const sum = tries.map((t) => list.reduce((n, key) => n + t.cost.get(key), 0)), told = list.map((key) => pick[key]).find((v) => v !== undefined), best = tries[told !== undefined ? told : sum[1] < sum[0] ? 1 : 0];
        if (seen && list.some((key) => tries[0].looks.get(key).join() !== tries[1].looks.get(key).join())) seen.push({ list, sum, tries });
        for (const key of list) {
            looks.set(key, best.looks.get(key));
            if (best.put.has(key)) put.set(key, best.put.get(key)); else put.delete(key);
        }
    }
    cells.splice(0, cells.length, ...put.values());
    return todo.map(([x, y], i) => [x, y, before[i], cost(x, y), put.has(x + ',' + y)]);
}
module.exports = { fit, known, step };
