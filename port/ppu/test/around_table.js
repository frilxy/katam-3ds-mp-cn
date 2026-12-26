// Writes around_table.h for ppu_wide_around.c: with which pieces of other rooms the outside of every small room
// is filled. Needs only the ROM. The same ROM always gives the same table.
//   node around_table.js OUT                   everything, about 15 minutes
//   node around_table.js OUT part parts        a piece of it, for several processes
//   node around_table.js OUT join PIECE...     the table from all pieces
'use strict';
const fs = require('fs');
const R = require('./around_rom.js'), F = require('./around_fill.js');
const HAND = require('./around_hand.js');
const EDGE = 6; // PPU_AROUND in blocks

const small = F.rooms.filter(F.isSmall);
function make(part, parts) {
    const families = new Map(), size = (r) => { const e = F.extent(r); return r.bw * e.top + r.bh * 2 * e.side; };
    return [...small].sort((a, b) => size(b) - size(a) || a.id - b.id).filter((r, i) => i % parts === part).map((r) => {
        if (!families.has(r.tilesAt)) families.set(r.tilesAt, F.family(r.tilesAt));
        const { cells, report, side, top } = F.fill(families.get(r.tilesAt), r, HAND.of(r));
        return { id: r.id, side, top, cells, report };
    });
}

// Which rooms to read: a block is in many of them. cells: [{x, y, room, sx, sy, flip}]. Gives [{x, y, sx, sy, w, h,
// flip, room}], the same picture from as few bytes of maps as possible.
const HOLDERS = new Map();
function holders(tilesAt) { // rooms with these tiles, with the places of each block in them
    if (!HOLDERS.has(tilesAt)) HOLDERS.set(tilesAt, F.rooms.filter((s) => s.tilesAt === tilesAt && s.bw < 256 && s.bh < 256).map((s) => {
        const at = new Map();
        for (let y = 0; y < s.bh; y++) for (let x = 0; x < s.bw; x++) { const k = block(s, x, y, 0); if (!at.has(k)) at.set(k, []); at.get(k).push([x, y]); }
        return { s, at };
    }));
    return HOLDERS.get(tilesAt);
}
function block(s, x, y, flip) {
    const a = y * 2 * s.w + x * 2, c = [s.cells[a], s.cells[a + 1], s.cells[a + s.w], s.cells[a + s.w + 1]];
    return (flip ? [c[1] ^ 0x400, c[0] ^ 0x400, c[3] ^ 0x400, c[2] ^ 0x400] : c).join();
}
function pieces(tilesAt, cells) {
    const want = new Map(cells.map((c) => [c.x + ',' + c.y, block(R.room(c.room), c.sx, c.sy, c.flip)]));
    const turn = (k) => { const c = k.split(',').map((e) => e ^ 0x400); return [c[1], c[0], c[3], c[2]].join(); };
    // The first row of each room that has the block, either way round.
    const kinds = [...new Set(want.values())].sort(), list = holders(tilesAt);
    const first = list.map(({ at }) => new Map(kinds.map((k) => [k, Math.min(at.get(k)?.[0][1] ?? 999, at.get(turn(k))?.[0][1] ?? 999)]).filter((e) => e[1] < 999)));
    const rows = new Map(), cost = (i, n) => n * list[i].s.w * 4 + (n ? 400 : 0);
    const left = new Set(kinds);
    while (left.size) {
        let best = null;
        list.forEach((_, i) => {
            const l = [...first[i]].filter(([k]) => left.has(k)).map((e) => e[1] + 1).sort((a, b) => a - b), now = rows.get(i) || 0;
            l.forEach((n, j) => { const price = Math.max(1, cost(i, Math.max(n, now)) - cost(i, now)) / (j + 1); if (!best || price < best.price) best = { price, i, n: Math.max(n, now) }; });
        });
        rows.set(best.i, best.n);
        for (const [k, y] of first[best.i]) if (y < best.n) left.delete(k);
    }
    // What turned out not to be needed.
    for (const i of [...rows.keys()].sort((a, b) => cost(b, rows.get(b)) - cost(a, rows.get(a)))) {
        const others = [...rows].filter((e) => e[0] !== i);
        const need = kinds.filter((k) => !others.some(([o, n]) => (first[o].get(k) ?? 999) < n)).map((k) => first[i].get(k) + 1);
        if (need.length) rows.set(i, Math.max(...need)); else rows.delete(i);
    }
    const open = new Map(want), out = [], use = [...rows].sort((a, b) => a[0] - b[0]);
    for (const c of [...cells].sort((a, b) => a.y - b.y || a.x - b.x)) {
        const k = open.get(c.x + ',' + c.y);
        if (k === undefined) continue;
        let best = null;
        for (const [i, n] of use) for (const flip of [0, 1]) for (const [sx, sy] of list[i].at.get(flip ? turn(k) : k) || []) {
            if (sy >= n) break;
            const s = list[i].s;
            for (let h = 1, w = 8; h <= 16 && sy + h <= n; h++) {
                let m = 0;
                while (m < w) {
                    const x = flip ? sx - m : sx + m;
                    if (x < 0 || x >= s.bw || open.get((c.x + m) + ',' + (c.y + h - 1)) !== block(s, x, sy + h - 1, flip)) break;
                    m++;
                }
                if (!(w = m)) break;
                if (!best || w * h > best.w * best.h) best = { x: c.x, y: c.y, room: s.id, flip, sx: flip ? sx - w + 1 : sx, sy, w, h };
            }
        }
        for (let y = 0; y < best.h; y++) for (let x = 0; x < best.w; x++) open.delete((c.x + x) + ',' + (c.y + y));
        out.push(best);
    }
    return out;
}

function table(list) {
    list.sort((a, b) => a.id - b.id);
    const rooms = [], sources = [], all = [], first = [];
    let map = 4, unpacked = 0;
    for (const { id, cells } of list) {
        const r = R.room(id), by = new Map();
        for (const p of pieces(r.tilesAt, cells)) { if (!by.has(p.room)) by.set(p.room, []); by.get(p.room).push(p); }
        rooms.push(`{${id}, ${r.w}, ${r.h}, ${sources.length}, ${by.size}}`);
        let sum = 0;
        for (const [from, l] of [...by].sort((a, b) => a[0] - b[0])) {
            const s = R.room(from), rows = Math.max(...l.map((p) => p.sy + p.h)) * 2, bytes = rows * s.w * 2;
            if (s.tilesAt !== r.tilesAt || rows > s.h) throw new Error(`room ${id} cannot use room ${from}`);
            for (const p of l) for (let y = 0; y < p.h * 2; y++) for (let x = 0; x < p.w * 2; x++) {
                const e = s.cells[(p.sy * 2 + y) * s.w + p.sx * 2 + x];
                if (((e & 0x3FF) + 1) * 32 > r.pixels.length) throw new Error(`room ${id}: tile ${e & 0x3FF} is not loaded`);
            }
            first.push(all.length);
            sources.push(`{${from}, ${l.length}, ${bytes}}`);
            for (const p of l) all.push(`{${p.x + EDGE},${p.y + EDGE},${p.sx},${p.sy},${p.w - 1 | (p.flip ? 8 : 0) | (p.h - 1) << 4}}`);
            map = Math.max(map, bytes);
            sum += bytes;
        }
        unpacked = Math.max(unpacked, sum);
    }
    const lines = (l, n) => { let s = ''; for (let i = 0; i < l.length; i += n) s += '    ' + l.slice(i, i + n).join(', ') + ',\n'; return s; };
    console.log(`${rooms.length} rooms, ${sources.length} sources, ${all.length} pieces, ${rooms.length * 10 + sources.length * 12 + all.length * 5} bytes; at most ${unpacked} bytes to unpack for a room, ${map} at once`);
    return `// Made by port/ppu/test/around_table.js from the ROM. Only numbers: which piece of which room goes where.
#define AROUND_ROOMS ${rooms.length}
#define AROUND_MAP ${map}
static const struct AroundRoom kAroundRoom[] = {
${lines(rooms, 6)}};
static const struct AroundSource kAroundSource[] = {
${lines(sources, 8)}};
static const u32 kAroundFirst[] = {
${lines(first, 20)}};
static const struct AroundPiece kAroundPiece[] = {
${lines(all, 10)}};
`;
}

if (require.main === module) {
    const [out, a, ...rest] = process.argv.slice(2);
    if (a === 'join') fs.writeFileSync(out, table(rest.flatMap((p) => JSON.parse(fs.readFileSync(p)))));
    else if (a !== undefined) fs.writeFileSync(out, JSON.stringify(make(+a, +rest[0])));
    else fs.writeFileSync(out, table(make(0, 1)));
}
module.exports = { make, table, pieces, small };
