// Rooms whose surroundings are not the cheapest ones that fit but go on the way real rooms are built: of what this room and those
// like it are made of, with the open side of every edge open. See `like` in around_fill.js. Of eight tries for each room the one that
// carries on best what the room begins was taken after looking at all of them; rooms that are not in the list were better as they were.
'use strict';
const F = require('./around_fill.js'), HAND = require('./around_hand.js'), WALLS = require('./around_walls.js'), FIT = require('./around_edge.js');
const styles = {
    // Of what this room and those like it are built, with the open side of every edge open.
    r: { beam: 200, steps: 250, like: { alone: 0.8, pair: 0.8, luck: 0.5, own: 2, rim: 1.5 }, weights: { strange: 0.4, cut: 0.8, group: 1.2, near: 0.5 } },
    s: { beam: 200, steps: 250, like: { alone: 1, pair: 0.6, luck: 0.25, own: 3, rim: 2 }, weights: { strange: 0.6, cut: 1, group: 1, near: 0.7 } },
};
// room: [style, seed, blocks laid by hand afterwards as in around_hand.js]
const picks = {
    115: ['r', 3], 117: ['r', 3], 118: ['r', 1], 119: ['r', 3], 121: ['s', 3], 122: ['s', 4], 171: ['r', 1], 172: ['r', 3],
    175: ['r', 3], 178: ['r', 1], 192: ['r', 3], 193: ['s', 4], 204: ['r', 3], 212: ['r', 2], 214: ['r', 1], 219: ['r', 2],
    224: ['r', 1], 232: ['s', 2], 291: ['s', 2], 313: ['s', 1], 316: ['s', 1], 318: ['s', 2], 322: ['s', 8],
    326: ['r', 1], 390: ['r', 1], 400: ['r', 1], 406: ['r', 2], 409: ['s', 1], 415: ['s', 1], 422: ['s', 2], 423: ['s', 1],
    539: ['s', 4], 600: ['r', 3], 603: ['s', 1], 604: ['r', 3], 609: ['r', 4], 610: ['r', 2], 613: ['s', 2],
    617: ['r', 10], 618: ['r', 1], 619: ['r', 2], 690: ['s', 1], 735: ['r', 1], 740: ['r', 1], 800: ['r', 3], 821: ['r', 3],
    824: ['s', 10], 826: ['r', 3], 828: ['r', 5, [[51, -2, 2, 1, 814, 27, 15], [51, -1, 1, 1, 815, 42, 6]]], 829: ['r', 3], 830: ['r', 1], 890: ['r', 10],
};

function fill(f, r, name, seed) {
    const hand = HAND.of(r), style = styles[name], wall = WALLS.walls[r.id];
    const unary = (cost, x, y) => {
        if (hand.unary) hand.unary(cost, x, y);
        if (!wall) return;
        const gap = wall.gap || 0;
        for (const [side, rows] of Object.entries(wall.rows)) {
            const d = side === 'L' ? -x : x - r.bw + 1;
            if (d <= gap || !rows.some(([a, b]) => y >= a && y <= b)) continue;
            if (d === 1 + gap) { cost.fill(1e4); cost[1] = 0; } else for (const k of [2, 3, 4, 5, 6, 8, 9]) cost[k] += 1000;
        }
    };
    return F.fill(f, r, { ...hand, ...style, over: [], unary, seed, weights: { ...hand.weights, ...style.weights } });
}
function finish(f, r, cells, lay) {
    FIT.fit(r, cells);
    F.lay(f, r, cells, lay);
    return cells;
}
function make(f, r) {
    const [name, seed, lay] = picks[r.id], out = fill(f, r, name, seed);
    finish(f, r, out.cells, lay);
    return { cells: out.cells, report: out.report };
}
module.exports = { styles, picks, fill, finish, make };
