// Behind the ends of a small room where Kirby is stopped stands something that one cannot walk into: the ground of
// that place, as high as Kirby can get there. around_table.js takes it after around_fill.js for the rooms in this list;
// all others, and the rest of these rooms, stay as they come from there. Only the picture: the game does not know it.
//
// The room's own blocks are never drawn anew for a wall. rows: the block rows where Kirby can get to the room's end
// and the picture showed open space behind it, from the room's collision and its entrances. gap: the rock of this
// place has an uneven edge, which sticks out into the block in front of it; so the rock begins one block further out.
// Rooms with such an end that are not in the list (955 to 957, 969, 980 to 982: arenas without rock of their own) stay as they are.
'use strict';
const F = require('./around_fill.js'), HAND = require('./around_hand.js');
const F_GROUND = 1; // F.CLASS
const walls = {
    103: { rows: { L: [[0, 38]], R: [[0, 3]] }, keep: [[16, 4, 5, 40]], donors: [103, 107], avoid: [79, 80], moved: [[16, 0, 5, 4, 14, 14], [-5, 5, 4, 3, 16, 17], [-5, 13, 4, 2, 16, 28], [-5, 23, 4, 3, 16, 17], [-5, 31, 4, 2, 16, 28]], put: [[-1, 5, 1, 1, 103, 12, 39], [-1, 6, 1, 1, 107, 38, 0], [-1, 7, 1, 1, 103, 12, 39], [-1, 8, 1, 4, 107, 1, 0], [-1, 13, 1, 1, 103, 12, 39], [-1, 14, 1, 1, 107, 38, 0], [-1, 15, 1, 1, 107, 9, 0], [-1, 23, 1, 1, 103, 12, 39], [-1, 24, 1, 1, 107, 38, 0], [-1, 25, 1, 1, 103, 12, 39], [-1, 26, 1, 4, 107, 1, 0], [-1, 31, 1, 1, 103, 12, 39], [-1, 32, 1, 1, 107, 38, 0], [-1, 33, 1, 1, 107, 9, 0]], seed: 4 },
    110: { rows: { L: [[26, 32], [37, 43]], R: [[26, 32], [39, 43]] }, seed: 3 },
    114: { rows: { L: [[0, 7]], R: [[0, 7]] }, avoid: [164, 189, 201, 218, 221, 235, 238, 259], put: [[-5, -3, 4, 2, 102, 2, 1], [-1, -3, 1, 2, 0, 0, 0], [-5, -1, 5, 6, 102, 2, 3], [-1, 5, 1, 3, 102, 6, 5], [16, -1, 2, 1, 113, 33, 2], [16, 0, 1, 1, 102, 59, 18], [16, 1, 1, 2, 102, 59, 17], [16, 3, 1, 2, 102, 59, 17], [16, 5, 1, 2, 102, 59, 17]], seed: 2 },
    129: { rows: { L: [[0, 7]], R: [[0, 7]] }, avoid: [164, 189, 201, 218, 221, 235, 238, 259], put: [[-5, -3, 4, 2, 102, 2, 1], [-1, -3, 1, 2, 0, 0, 0], [-5, -1, 5, 6, 102, 2, 3], [-1, 5, 1, 3, 102, 6, 5], [16, -1, 2, 1, 113, 33, 2], [16, 0, 1, 2, 102, 59, 17], [16, 2, 1, 2, 102, 59, 17], [16, 4, 1, 2, 102, 59, 17], [16, 6, 1, 2, 102, 59, 17]], seed: 3 },
    190: { rows: { L: [[7, 8]], R: [[7, 8]] }, seed: 3 },
    191: { rows: { R: [[5, 6]] } },
    192: { rows: { L: [[7, 8]], R: [[7, 8]] }, seed: 2 },
    193: { rows: { L: [[7, 8]], R: [[7, 8]] } },
    194: { rows: { L: [[5, 6]], R: [[5, 6]] }, avoid: [18, 23, 29, 57, 58, 89, 106, 107, 110, 131, 188] },
    218: { rows: { R: [[0, 2]] }, gap: 1, avoid: [115, 121, 206] },
    225: { rows: { L: [[0, 9], [11, 12], [14, 15], [17, 18], [20, 21], [23, 24], [26, 27], [29, 30], [32, 37], [41, 43], [47, 49], [53, 55], [59, 61], [65, 66]] }, gap: 1, avoid: [115, 121, 206], seed: 2 },
    231: { rows: { L: [[0, 13], [15, 18], [20, 23], [25, 28], [30, 33], [35, 38], [40, 43], [45, 48], [50, 53], [55, 58], [60, 63], [65, 68], [70, 77]], R: [[0, 90]] }, gap: 1, avoid: [115, 121, 206, 35, 87, 114], seed: 2 },
    291: { rows: { L: [[7, 8]], R: [[7, 8]] }, gap: 1, seed: 3 },
    300: { rows: { R: [[0, 17]] } },
    318: { rows: { L: [[0, 12]], R: [[0, 12]] }, seed: 2 },
    324: { rows: { L: [[0, 18]], R: [[0, 18]] }, seed: 4 },
    390: { rows: { L: [[4, 5]], R: [[4, 5]] }, seed: 4 },
    400: { rows: { L: [[0, 30]], R: [[0, 30]] }, seed: 4 },
    406: { rows: { L: [[9, 10]], R: [[9, 10]] }, seed: 3 },
    416: { rows: { L: [[0, 24], [37, 42], [47, 56], [62, 72], [77, 88], [94, 100]], R: [[0, 24], [37, 46], [55, 72], [77, 88], [94, 100]] }, avoid: [35, 87] },
    424: { rows: { L: [[9, 10]], R: [[9, 10]] }, seed: 3 },
    490: { rows: { L: [[4, 5]], R: [[4, 5]] }, seed: 3 },
    540: { rows: { L: [[36, 38]] }, avoid: [11, 21, 32] },
    544: { rows: { L: [[57, 61]], R: [[57, 61]] }, seed: 4 },
    546: { rows: { L: [[0, 49]], R: [[0, 49]] }, avoid: [11, 21, 32, 47, 50], put: [[-1, 0, 1, 1, 543, 4, 7], [-1, 1, 1, 2, 543, 4, 8], [-1, 3, 1, 2, 543, 4, 8], [-1, 5, 1, 2, 543, 4, 8], [-1, 7, 1, 2, 543, 4, 8], [-1, 9, 1, 2, 543, 4, 8], [-1, 11, 1, 2, 543, 4, 8], [-1, 13, 1, 2, 543, 4, 8], [-1, 15, 1, 2, 543, 4, 8], [-1, 17, 1, 2, 543, 4, 8], [-1, 19, 1, 2, 543, 4, 8], [-1, 21, 1, 2, 543, 4, 8], [-1, 23, 1, 2, 543, 4, 8], [-1, 25, 1, 2, 543, 4, 8], [-1, 27, 1, 2, 543, 4, 8], [-1, 29, 1, 2, 543, 4, 8], [-1, 31, 1, 2, 543, 4, 8], [-1, 33, 1, 2, 543, 4, 8], [-1, 35, 1, 2, 543, 4, 8], [-1, 37, 1, 2, 543, 4, 8], [-1, 39, 1, 2, 543, 4, 8], [-1, 41, 1, 2, 543, 4, 8], [-1, 43, 1, 2, 543, 4, 8], [-1, 45, 1, 2, 543, 4, 8], [-1, 47, 1, 2, 543, 4, 8]], seed: 3 },
    555: { rows: { L: [[36, 46]] }, gap: 1, seed: 2 },
    590: { rows: { L: [[5, 6]], R: [[5, 6]] }, avoid: [21, 32], seed: 3 },
    591: { rows: { L: [[7, 8]], R: [[7, 8]] }, gap: 1, seed: 3 },
    592: { rows: { L: [[5, 6]], R: [[5, 6]] }, gap: 1, seed: 2 },
    690: { rows: { L: [[7, 8]], R: [[7, 8]] }, seed: 3 },
    705: { rows: { L: [[0, 22]], R: [[0, 22]] }, seed: 4 },
    710: { rows: { L: [[9, 18]] }, seed: 2 },
    744: { rows: { L: [[1, 2], [33, 36]] }, seed: 3 },
    790: { rows: { L: [[7, 8]] }, seed: 3 },
    800: { rows: { L: [[25, 30]] }, seed: 5 },
    822: { rows: { L: [[6, 18]], R: [[6, 18]] }, seed: 2 },
    890: { rows: { L: [[7, 8]], R: [[7, 8]] } },
    // The rooms with the vortex, where the last battle is: one material on both sides, that of the floor, up to the top
    // of the picture. 910 has the edge of the high wall in 413, 912 the walls of 911, 916 those of 216.
    910: { rows: { L: [[-5, 8]], R: [[-5, 8]] }, gap: 1, donors: [413, 417], avoid: [17, 24, 33, 82, 121, 153, 154, 156, 157, 158], put: [[-1, -5, 1, 7, 413, 40, 8, 1], [-1, 2, 1, 6, 413, 40, 9, 1], [-1, 8, 1, 3, 417, 1, 8], [16, -5, 1, 4, 413, 40, 11], [16, -1, 1, 6, 413, 40, 9], [16, 5, 1, 3, 413, 40, 9], [16, 8, 1, 1, 417, 1, 8, 1], [16, 9, 1, 2, 417, 14, 9]] },
    912: { rows: { L: [[-5, 8]], R: [[-5, 8]] }, donors: [911], put: [[-1, -5, 1, 2, 911, 20, 4], [-1, -3, 1, 3, 911, 20, 3], [-1, 0, 1, 3, 911, 20, 3], [-1, 3, 1, 3, 911, 20, 3], [-1, 6, 1, 3, 911, 20, 3], [-1, 9, 1, 2, 911, 20, 14], [-4, -5, 3, 6, 911, 21, 6], [-4, 1, 3, 6, 911, 21, 6], [-4, 7, 3, 2, 911, 21, 6], [-4, 9, 3, 2, 911, 21, 14], [-5, -5, 1, 6, 911, 20, 6], [-5, 1, 1, 10, 911, 20, 6], [16, -5, 1, 2, 911, 20, 4], [16, -3, 1, 3, 911, 20, 3], [16, 0, 1, 3, 911, 20, 3], [16, 3, 1, 3, 911, 20, 3], [16, 6, 1, 3, 911, 20, 3], [16, 9, 1, 2, 911, 20, 14], [17, -5, 3, 6, 911, 21, 6], [17, 1, 3, 6, 911, 21, 6], [17, 7, 3, 2, 911, 21, 6], [17, 9, 3, 2, 911, 21, 14], [20, -5, 1, 6, 911, 20, 6], [20, 1, 1, 10, 911, 20, 6]] },
    914: { rows: { L: [[-5, 9]], R: [[-5, 9]] }, gap: 1, avoid: [27, 47, 59, 138, 139] },
    916: { rows: { L: [[-5, 8]], R: [[-5, 8]] }, gap: 1, avoid: [35, 87, 96, 115, 121, 192, 206, 213, 221, 233, 244], put: [[-1, -5, 1, 8, 216, 1, 2], [-2, -5, 1, 8, 216, 0, 2], [-1, 3, 1, 5, 216, 1, 5], [-2, 3, 1, 6, 216, 0, 5]] },
};
const sure = (id) => { const w = walls[id]; if (!w) throw new Error('no wall for room ' + id); return w; };

// r: the room, as in around_fill.js. cells: what lies around it without walls. Gives the same with walls, and the report of fill().
function build(f, r, cells, wall = sure(r.id)) {
    const hand = HAND.of(r), near = wall.near ?? 4, sides = Object.entries(wall.rows).map(([side, l]) => ({ left: side === 'L', has: (y) => l.some(([a, b]) => y >= a && y <= b), close: (y, n) => l.some(([a, b]) => y >= a - n && y <= b + n) }));
    const depth = (s, x) => (s.left ? -x : x - r.bw + 1), { side, top } = F.extent(r), was = new Map(cells.map((c) => [c.x + ',' + c.y, c]));
    // May the block be chosen anew?
    const free = (x, y) => sides.some((s) => depth(s, x) >= 1 && s.close(y, near)) && !(wall.keep || []).some(([a, b, w, h]) => x >= a && x < a + w && y >= b && y < b + h);
    const put = [...(wall.put || [])];
    // turned: [side, y, height, column, row, width]: the mirror image of the room's other side, from that column outwards.
    for (const [to, y, h, column, row, width = side] of wall.turned || []) for (let v = 0; v < h; v++) for (let u = 0; u < width; u++) {
        const sx = to === 'L' ? column + u : column - u, sy = row + v, c = was.get(sx + ',' + sy) || { room: r.id, sx, sy };
        put.push([to === 'L' ? -1 - u : r.bw + u, y + v, 1, 1, c.room, c.sx, c.sy, c.flip ? 0 : 1]);
    }
    // moved: [x, y, width, height, column, row]: the same as there in today's picture.
    for (const [x, y, w, h, sx, sy] of wall.moved || []) for (let v = 0; v < h; v++) for (let u = 0; u < w; u++) {
        const c = was.get((sx + u) + ',' + (sy + v)) || { room: r.id, sx: sx + u, sy: sy + v };
        put.push([x + u, y + v, 1, 1, c.room, c.sx, c.sy, c.flip ? 1 : 0]);
    }
    const byHand = (x, y) => put.some(([a, b, w, h]) => x >= a && x < a + w && y >= b && y < b + h);
    const kept = [];
    for (let y = -top; y < r.bh - F.FILLER; y++) for (let x = -side; x < r.bw + side; x++) {
        const inside = x >= 0 && x < r.bw && y >= 0;
        if (inside && x > 0 && x < r.bw - 1 && y > 0 || free(x, y) || byHand(x, y)) continue;
        const c = was.get(x + ',' + y);
        if (c) kept.push([x, y, 1, 1, c.room, c.sx, c.sy, c.flip ? 1 : 0]);
        else if (inside) kept.push([x, y, 1, 1, r.id, x, y]);
    }
    const opt = {
        ...hand, over: [], mirror: [], put: [...put, ...kept], seed: wall.seed || 1, beam: wall.beam || hand.beam, steps: wall.steps || hand.steps,
        avoid: [...hand.avoid, ...(wall.avoid || [])], dear: [...(hand.dear || []), ...(wall.dear || [])], weights: { ...hand.weights, ...wall.weights }, donors: wall.donors, without: wall.without,
        unary: (cost, x, y) => {
            for (const s of sides) {
                const d = depth(s, x);
                if (d < 1 || !s.has(y)) continue;
                // gap: the edge of this rock sticks out into the open block in front of it.
                if (d <= (wall.gap || 0)) continue;
                if (d === 1 + (wall.gap || 0)) { cost.fill(1e4); cost[F_GROUND] = 0; } else for (const k of [2, 3, 4, 5, 6, 8, 9]) cost[k] += wall.open ?? 1000;
            }
            if (wall.unary) wall.unary(cost, x, y);
        },
    };
    const a = F.fill(f, r, opt);
    F.lay(f, r, a.cells, wall.over);
    // Kept places stay exactly as they were, whatever fill() says about them.
    const now = new Map(a.cells.map((c) => [c.x + ',' + c.y, c])), out = [];
    for (let y = -top; y < r.bh - F.FILLER; y++) for (let x = -side; x < r.bw + side; x++) {
        const k = x + ',' + y, inside = x >= 0 && x < r.bw && y >= 0, c = !inside && (free(x, y) || byHand(x, y)) ? now.get(k) : was.get(k);
        if (c) out.push(c);
    }
    return { cells: out, report: a.report };
}
module.exports = { walls, build };
