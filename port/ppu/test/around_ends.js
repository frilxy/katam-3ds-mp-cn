// Lines that end in the middle of nowhere, for around_check.js. Everything here can be made of joints that real rooms
// have, one by one, and still be wrong as a whole:
//   stub    an outline that in real rooms has open space beside it, here deep in the ground
//   line    a straight edge over four tiles and more that no real room has in such a place
//   floor   the top of a floor that ends flat against something, where the game also has a proper end for it
// ends(f, room, at, area): f from family() of around_fill.js, at(x, y) the tile there, area {x0, y0, x1, y1} in blocks.
// Gives [what, block x, block y, more].
'use strict';
const R = require('./around_rom.js');
const GROUND = 1, SLOPE = 3, LEDGE = 4, NEVER = 7, solid = (c) => c === GROUND || c === SLOPE || c === NEVER;
const JUMP = 9, LONG = 4;

const light = new Map();
function pixels(r, e) { // brightness of the 64 pixels, -1 for empty ones
    const k = r.palAt * 65536 + e;
    let p = light.get(k);
    if (!p) {
        p = new Float32Array(64);
        for (let i = 0; i < 64; i++) { const c = R.pixel(r, e, i & 7, i >> 3); p[i] = c < 0 ? -1 : ((c & 31) * 3 + (c >> 5 & 31) * 6 + (c >> 10 & 31)) / 10; }
        light.set(k, p);
    }
    return p;
}
// Straight edges in a grid of tiles: calls back with the tiles of each stretch of LONG tiles that one runs through.
function edges(r, at, x0, y0, x1, y1, found) {
    for (const down of [1, 0]) {
        const [a0, a1, b0, b1] = down ? [x0, x1, y0, y1] : [y0, y1, x0, x1];
        const cell = (a, b) => (down ? at(a, b) : at(b, a));
        for (let a = a0; a < a1; a++) for (let o = 0; o < 8; o++) {
            if (o === 7 && a + 1 >= a1) continue;
            for (const sign of [1, -1]) for (let b = b0, run = 0; b < b1; b++) {
                const p = pixels(r, cell(a, b)), q = o === 7 ? pixels(r, cell(a + 1, b)) : p, n = o === 7 ? 0 : o + 1;
                let bad = 0;
                for (let i = 0; i < 8 && bad < 2; i++) {
                    const u = p[down ? i * 8 + o : o * 8 + i], v = q[down ? i * 8 + n : n * 8 + i];
                    if (u < 0 || v < 0 || (v - u) * sign < JUMP * 31 / 93) bad++;
                }
                run = bad < 2 ? run + 1 : 0;
                if (run >= LONG) found(down, a, b - LONG + 1, o, sign);
            }
        }
    }
}

function learn(f) {
    if (f.ends) return f.ends;
    const known = new Set(), r0 = f.rooms[0];
    f.rooms.forEach((r, i) => {
        const at = (x, y) => r.cells[y * r.w + x], open = openIn(f, at, r.w, r.h - 4, 0, 0);
        edges(r0, at, 1, 1, r.w - 1, r.h - 5, (...e) => { for (const k of edgeKeys(f, at, open, ...e)) known.add(k); });
    });
    // What stands right or left of the top of a floor in real rooms, and how flat the floor ends there.
    const beside = [new Map(), new Map()];
    f.rooms.forEach((r, i) => {
        for (let y = 1; y < r.bh - 2; y++) for (let x = 1; x < r.bw - 2; x++) {
            const s = f.base[i] + y * (r.bw + 2) + x, st = r.bw + 2;
            for (const [a, b, k] of [[s, s + 1, 0], [s + 1, s, 1]]) {
                if (!isTop(f, f.look[a], f.look[a - st])) continue;
                if (!beside[k].has(f.look[a])) beside[k].set(f.look[a], new Set());
                beside[k].get(f.look[a]).add(f.look[b]);
            }
        }
    });
    // How few open neighbours a look has in real rooms, and whether it is ever without any of the eight around it.
    const least = new Float64Array(f.looks).fill(9), deep = new Uint8Array(f.looks);
    f.rooms.forEach((r, i) => {
        const st = r.bw + 2, no = (s) => (solid(f.cls[s]) ? 0 : 1);
        for (let y = 1; y < r.bh - 3; y++) for (let x = 1; x < r.bw - 1; x++) {
            const s = f.base[i] + y * st + x, l = f.look[s], four = no(s - 1) + no(s + 1) + no(s - st) + no(s + st);
            least[l] = Math.min(least[l], four);
            if (!four && !(no(s - st - 1) + no(s - st + 1) + no(s + st - 1) + no(s + st + 1))) deep[l] = 1;
        }
    });
    return f.ends = { known, beside, least, deep };
}
const isOpen = (f, l) => l && !solid(f.lookClass[l]) && f.lookClass[l] !== LEDGE;
const isTop = (f, l, above) => l && above && (f.lookClass[l] === GROUND || f.lookClass[l] === LEDGE) && isOpen(f, above);
const lookAt = (f, at, x, y) => f.blockId([at(x * 2, y * 2), at(x * 2 + 1, y * 2), at(x * 2, y * 2 + 1), at(x * 2 + 1, y * 2 + 1)]);
function openIn(f, at, w, h, x0, y0) { // is there open space at this tile
    const kept = new Map();
    return (x, y) => {
        if (x < x0 || y < y0 || x >= x0 + w || y >= y0 + h) return 0;
        const bx = x >> 1, by = y >> 1, k = by * 4096 + bx;
        if (!kept.has(k)) kept.set(k, isOpen(f, lookAt(f, at, bx, by)) ? 1 : 0);
        return kept.get(k);
    };
}
// The tiles along the edge two by two, and on which sides there is open space.
function edgeKeys(f, at, open, down, a, b, o, sign) {
    const t = [], keys = [];
    let l = 0, r = 0;
    for (let i = 0; i < LONG; i++) {
        const c = (n) => (down ? [a + n, b + i] : [b + i, a + n]);
        t.push(f.tileId(at(...c(0))) + (o === 7 ? ',' + f.tileId(at(...c(1))) : ''));
        l |= open(...c(-1)) | open(...c(-2)); r |= open(...c(1)) | open(...c(2));
    }
    for (let i = 1; i < LONG; i++) keys.push([down, o, sign, l, r, t[i - 1], t[i]].join());
    return keys;
}
// How straight the joint of two looks is: the smallest jump over its 16 pixels, but two.
function flat(f, a, b) {
    const r = f.rooms[0], A = f.places[a][0], B = f.places[b][0], l = [];
    if (A === undefined || B === undefined) return 0;
    const cell = (s, x, y) => { const q = f.rooms[f.of[s]]; return q.cells[(f.y[s] * 2 + y) * q.w + f.x[s] * 2 + x]; };
    for (let i = 0; i < 16; i++) {
        const c = R.pixel(r, cell(A, 1, i >> 3), 7, i & 7), d = R.pixel(r, cell(B, 0, i >> 3), 0, i & 7);
        l.push(c < 0 || d < 0 ? (c === d ? 0 : 93) : Math.abs((c & 31) - (d & 31)) + Math.abs((c >> 5 & 31) - (d >> 5 & 31)) + Math.abs((c >> 10) - (d >> 10)));
    }
    return l.sort((p, q) => p - q)[4];
}
function ends(f, room, at, area) {
    const { known, beside, least, deep } = learn(f), { x0, y0, x1, y1 } = area, out = [], r0 = f.rooms[0];
    const own = (x, y) => x >= 0 && x < room.bw && y >= 0, look = (x, y) => (x < x0 || y < y0 || x >= x1 || y >= y1 ? 0 : lookAt(f, at, x, y));
    const outer = (x, y) => !own(x, y) || (x0 < 0 && (x === 0 || x === room.bw - 1)) || (y0 < 0 && y === 0);
    for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) {
        const l = look(x, y);
        if (!l || !outer(x, y) || !(l < f.looks) || !solid(f.lookClass[l])) continue;
        let n = 0, m = 0, rim = 0;
        for (let k = 0; k < 9; k++) {
            const q = look(x + k % 3 - 1, y + (k / 3 | 0) - 1);
            if (!q) rim = 1; else if (!solid(f.lookClass[q])) { m++; if (k & 1) n++; }
        }
        if (!rim && least[l] < 9 && (n < least[l] || (!m && !deep[l]))) out.push(['stub', x, y, `${l} ${n} ${least[l]}`]);
    }
    const open = openIn(f, at, (x1 - x0) * 2, (y1 - y0) * 2, x0 * 2, y0 * 2), seen = new Set();
    edges(r0, at, x0 * 2, y0 * 2, x1 * 2, y1 * 2, (down, a, b, o, sign) => {
        let any = 0;
        for (let i = 0; i < LONG; i++) { const [x, y] = down ? [a, b + i] : [b + i, a]; if (outer(x >> 1, y >> 1)) any = 1; }
        if (!any || edgeKeys(f, at, open, down, a, b, o, sign).every((k) => known.has(k))) return;
        const k = down + ',' + a + ',' + (b >> 3);
        if (seen.has(k)) return;
        seen.add(k);
        out.push(['line', (down ? a : b) >> 1, (down ? b : a) >> 1, down ? 'down' : 'across']);
    });
    for (let y = y0 + 1; y < y1; y++) for (let x = x0; x < x1 - 1; x++) for (const [a, b, k] of [[x, x + 1, 0], [x + 1, x, 1]]) {
        if (!outer(a, y) && !outer(b, y)) continue;
        const l = look(a, y), m = look(b, y);
        if (!isTop(f, l, look(a, y - 1)) || isTop(f, m, look(b, y - 1)) || !(l < f.looks) || !(m < f.looks)) continue;
        const how = k ? flat(f, m, l) : flat(f, l, m);
        if (how < 12) continue;
        const better = [...(beside[k].get(l) || [])].filter((q) => solid(f.lookClass[q]) === solid(f.lookClass[m]) && (k ? flat(f, q, l) : flat(f, l, q)) < how / 2);
        if (better.length) out.push(['floor', b, y, `${l}|${m} ${how} better ${better.slice(0, 5)}`]);
    }
    return out;
}
module.exports = { ends };
