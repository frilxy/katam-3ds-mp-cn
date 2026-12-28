// The scenes in which something waits, stops or changes place just outside the original view, where the original's player does
// not see it. In the wide picture it has to be out of sight there, too, or to be drawn twice.
//   node wide_scenes.js [opening knight leaves arrival head star mirrors border parts]
// Needs the build of port/ppu/test/screens.mk (WIDE_BUILD).
'use strict';
const fs = require('fs'), path = require('path');
const { Wide, ROOT } = require('../../ppu/test/wide.js');
const { bosses, play, Follow } = require('./wide_follow.js'), { players, doors } = require('./core.js');
const W = 400, H = 240, KIRBY = 0x02020EE0, KIRBY_SIZE = 0x1A8;
let bad = 0;
function check(name, ok, text) { if (!ok) bad++; console.log(ok ? 'ok  ' : 'FAIL', name + ':', text); }

// What is drawn in this frame: { kind, x, y, box, at }.
function drawn(c, w) {
    const m = c.m, list = m._WideTestDrawn(w.info), out = [];
    for (let i = 0; i < m.HEAP32[w.info >> 2]; i++) {
        const e = list + i * 12 >> 2, at = m.HEAPU32[e], x = m.HEAP32[e + 1], y = m.HEAP32[e + 2], box = w.box(at, x, y);
        if (box) out.push({ at, kind: c.u16(at + 12), x, y, box });
    }
    return out;
}
const seen = (s) => s.box[2] > 0 && s.box[0] < W && s.box[3] > 0 && s.box[1] < H;
const all = (s) => s.box[0] >= 0 && s.box[2] <= W && s.box[1] >= 0 && s.box[3] <= H;
const inOriginal = (s, p) => s.box[2] > p.left && s.box[0] < p.left + 240 && s.box[3] > p.top && s.box[1] < p.top + 160;

let one;
async function room(number, long, defeat, look) {
    if (!one) {
        const c = await Wide.open(1);
        c.start(1, 0, 3);
        for (let i = 0; i < 120; i++) c.frame([0, 0, 0, 0], 0, 1);
        one = { c, begin: c.save(), w: new Follow(c, new Map()) };
    }
    const { c, begin, w } = one;
    return play(c, begin, bosses(c).find((d) => d[0] === number), long, defeat, (f, beaten) => { const p = c.picture(); look(f, beaten, drawn(c, w), p, c); });
}
// The longest time that one of these kinds is in sight outside the original view without going on (a shake does not count).
class Parked {
    constructor(kinds) { this.kinds = kinds; this.last = new Map(); this.most = 0; this.seen = 0; this.text = 'nowhere'; }
    add(list, p, f) {
        const now = new Map();
        for (const s of list) {
            if (!this.kinds.includes(s.kind)) continue;
            const key = `${s.at}:${s.kind}`, t = this.last.get(key), out = seen(s) && !inOriginal(s, p);
            this.seen += seen(s);
            const n = out && t && Math.max(Math.abs(t.x - s.x), Math.abs(t.y - s.y)) <= 3 ? t.n + 1 : 0;
            now.set(key, n ? { ...t, n } : { x: s.x, y: s.y, n: 0 });
            if (n > this.most) { this.most = n; this.text = `${s.kind.toString(16)} at ${s.x},${s.y} until frame ${f}`; }
        }
        this.last = now;
    }
    ok(name, what) { check(name, this.seen > 20 && this.most < 12, `${what}: in sight in ${this.seen} frames, longest standstill outside the original view ${this.most}, ${this.text}`); }
}
const STAR = 0x2DE, SMALL_STAR = 0x29C, EYE = 0x39C, HEAD = 0x33D, MIRROR = 0x399, KNIGHT = [0x390, 0x391];

const TESTS = {
    // A new game: Meta Knight flies away over the hills, right out of the picture.
    async opening() {
        const c = await Wide.open(1, Buffer.alloc(0x10000, 0xff)), w = new Follow(c, new Map()), parked = new Parked(KNIGHT);
        const keys = fs.readFileSync(path.join(__dirname, 'tutorial_keys.txt'), 'utf8').trim().split('\n').map((l) => l.split(' ')).map(([f, k]) => [+f, parseInt(k, 16)]);
        for (let f = 0, k = 0; f < 700; f++) {
            while (keys.length && keys[0][0] <= f) k = keys.shift()[1];
            c.frame([k, 0, 0, 0], 0, 0);
            const p = c.picture();
            if (c.room() === 803 && c.m._WideTestIsRoom()) parked.add(drawn(c, w), p, f);
        }
        parked.ok('opening', 'Meta Knight');
    },
    // Room 909: the knight on the ledge and the one in the mirror are one object in turn. Both have to be there.
    async knight() {
        const PLACES = [[0x60, 0x49], [0x19F, 0x119]]; // in the room
        let times = 0, empty = 0, text = '';
        await room(909, 520, false, (f, beaten, list, p, c) => {
            if (f < 300) return;
            const [vx, vy] = [1, 2].map((i) => c.m.HEAP32[one.w.info + i * 4 >> 2]), knights = list.filter((s) => KNIGHT.includes(s.kind));
            for (const [px, py] of PLACES) {
                const x = px - vx, y = py - vy;
                if (x < 0 || x > W || y < 8 || y > H) continue;
                times++;
                if (!knights.some((s) => Math.abs(s.x - x) < 24 && Math.abs(s.y - y) < 24)) { empty++; text = `, the last at ${x},${y} in frame ${f}`; }
            }
        });
        check('knight', times > 150 && empty < 4, `${times} times one of the two places is in sight, ${empty} times empty${text}`);
    },
    // Room 909, beaten: Meta Knight walks in from outside the picture.
    async leaves() {
        const parked = new Parked(KNIGHT);
        let first;
        const r = await room(909, 900, true, (f, beaten, list, p) => {
            if (!beaten) return;
            parked.add(list, p, f);
            const s = list.find((s) => s.kind === 0x390 && seen(s) && !inOriginal(s, p));
            if (s && !first) first = s;
        });
        check('leaves', r.beaten && first && !all(first) && parked.most < 12, `beaten in frame ${r.beaten}, first seen at ${first ? `${first.x},${first.y}` : 'no place'}, longest standstill ${parked.most}, ${parked.text}`);
    },
    // Room 919: the star waits below and the eye above.
    async arrival() {
        const parked = new Parked([STAR, EYE]);
        await room(919, 230, false, (f, beaten, list, p) => { if (f > 8) parked.add(list, p, f); });
        parked.ok('arrival', 'star and eye');
    },
    // Room 738: the head of Mega Titan waits above until it falls.
    async head() {
        const parked = new Parked([HEAD]);
        await room(738, 400, true, (f, beaten, list, p) => parked.add(list, p, f));
        parked.ok('head', 'the head');
    },
    // Room 918, beaten: a small star flies out on the right and comes back large; Kirby leaves on it at the top.
    async star() {
        const parked = new Parked([STAR, SMALL_STAR]);
        let small, turned = 0;
        const r = await room(918, 300, true, (f, beaten, list, p) => {
            if (!beaten) return;
            parked.add(list, p, f);
            const s = list.find((s) => s.kind === SMALL_STAR && s.x > 200), big = list.find((s) => s.kind === STAR);
            if (big && small) turned = seen(big) || seen(small) ? -1 : 1;
            if (s) small = s;
            if (big) small = null;
        });
        check('star', r.beaten && turned === 1, turned ? `it ${turned > 0 ? 'turns large out of sight' : 'turns large in sight'}` : 'it never turned large');
        parked.ok('star', 'the star');
    },
    // Room 918: the mirrors change their height between two passes.
    async mirrors() {
        let last = new Map(), jumps = 0, frames = 0, text = '';
        await room(918, 2450, false, (f, beaten, list) => {
            const now = new Map(list.filter((s) => s.kind === MIRROR).map((s) => [s.at, s]));
            for (const [at, s] of now) {
                const t = last.get(at);
                frames++;
                if (t && Math.abs(t.y - s.y) > 48 && (seen(t) || seen(s))) { jumps++; text = `, from ${t.x},${t.y} to ${s.x},${s.y} in frame ${f}`; }
            }
            last = now;
        });
        check('mirrors', frames > 500 && !jumps, `${frames} times drawn, ${jumps} jumps in sight${text}`);
    },
    // Another Kirby comes into the original view: he is drawn in every frame.
    async border() {
        const c = await Wide.open(1), w = new Follow(c, new Map()), none = [0, 0, 0, 0], gone = [0, 0, 0, 0];
        let gaps = 0, frames = 0;
        c.start(15, 0, 3);
        for (let i = 0; i < 120; i++) c.frame(none, 0, 1);
        const d = bosses(c).find((d) => d[0] === 919);
        for (let i = 0; i < 4; i++) c.m._NodeWarp(i, ...d);
        for (let t = 0; c.room() !== 919 && t < 900; t++) c.frame(none, 0, 1);
        for (let f = 0; f < 260; f++) {
            c.frame(none, 0, 0);
            const p = c.picture(), list = drawn(c, w);
            for (let i = 1; i < 4; i++) {
                const s = list.find((s) => s.at === KIRBY + i * KIRBY_SIZE + 0x10 && seen(s));
                if (f < 10) continue; // the room begins
                if (s) { frames++; if (gone[i] > 0 && gone[i] <= 4) gaps++; gone[i] = 0; } else gone[i]++;
            }
        }
        check('border', frames > 100 && !gaps, `other Kirbys drawn ${frames} times, ${gaps} gaps`);
    },
    // Two consoles in one session: what a Kirby is made of on his own console (body, hat or goggles, closed eyes) is what the
    // other one shows of him, wherever he is in its wide picture.
    async parts(file) {
        const both = [await Wide.open(1), await Wide.open(1)], w = both.map((c) => new Follow(c, new Map())), PARTS = [0x10, 0x7C, 0xA4];
        const tape = file && fs.readFileSync(file), keys = players(3), kinds = new Set();
        let times = 0, wrong = 0, dying = 0, text = '';
        const late = [0, 0];
        both.forEach((c, i) => c.start(15, i, tape ? tape.readUInt32LE(8) : 3));
        const compare = (f) => {
            const p = both.map((c) => c.picture()), r = both.map((c) => c.room());
            if (r[0] !== r[1] || p.some((q) => q.reason !== 'ok') || both.some((c) => !c.m._WideTestIsRoom())) return;
            const list = both.map((c, i) => drawn(c, w[i])), view = w.map((v, i) => [1, 2].map((k) => both[i].m.HEAP32[v.info + k * 4 >> 2]));
            for (const i of [0, 1]) { // the Kirby of console i, as he is shown there and on the other one
                const K = KIRBY + i * KIRBY_SIZE, at = (n) => PARTS.map((o) => list[n].find((s) => s.at === K + o)), own = at(i), there = at(1 - i);
                const dx = view[i][0] - view[1 - i][0], dy = view[i][1] - view[1 - i][1], s = own[0] ? { box: own[0].box, x: own[0].x + dx, y: own[0].y + dy } : there[0];
                if (!s) continue;
                const [l, t, r, b] = s.box.map((v, k) => (own[0] ? v + (k & 1 ? dy : dx) : v));
                if (l < 8 || r > W - 8 || t < 8 || b > H - 8) continue;
                if (Math.abs(s.x - p[1 - i].left - 120) <= 135 && Math.abs(s.y - p[1 - i].top - 80) <= 95) continue; // there the game draws him itself, after a door one frame later
                // His own console, too, begins one frame after a door.
                late[i] = own[0] ? 0 : late[i] + 1;
                if (late[i] === 1) continue;
                if (own[0] && !(both[0].u8(K + 0x100) << 24 >> 24 > 0)) dying++;
                times++;
                const c8 = (o) => both[1 - i].u8(K + o), c32 = (o) => (both[1 - i].u32(K + o) >>> 0).toString(16);
                own.forEach((q, k) => {
                    if (q) kinds.add(PARTS[k]);
                    if (!q === !there[k]) return;
                    if (process.env.WATCH) console.log('  room', both[0].room(), 'frame', f, 'part', k, 'of Kirby', i + 1, 'own', +!!q, 'at', [l, t, r, b].join(), 'health', c8(0x100), 'flags', c32(8), 'unkC', c32(12), 'sprite', c32(0x18), 'there', there.map((o) => +!!o).join(''));
                    if (!wrong++) text = `, first in room ${both[0].room()}, frame ${f}: part ${k} of Kirby ${i + 1} (${(q || there[k]).kind.toString(16)}) only on ${q ? 'his own' : 'the other'} console`;
                });
            }
        };
        if (tape) for (let f = 0; f < tape.readUInt32LE(4); f++) {
            const at = 16 + f * 172, k = [0, 1, 2, 3].map((i) => tape.readUInt16LE(at + i * 2));
            for (const c of both) {
                for (let i = 0; i < 4; i++) if (tape.readUInt16LE(at + 12 + i * 4) !== 0xffff) c.m._NodeWarp(i, tape.readUInt16LE(at + 12 + i * 4), tape[at + 14 + i * 4], tape[at + 15 + i * 4]);
                for (let i = 0, a; i < 12 && (a = tape.readUInt32LE(at + 76 + i * 8)); i++) c.m.HEAPU32[a >> 2] = tape.readUInt32LE(at + 80 + i * 8);
                c.frame(k, tape[at + 8], 0);
            }
            compare(f);
        }
        else {
            for (let i = 0; i < 120; i++) for (const c of both) c.frame([0, 0, 0, 0], 0, 1);
            const begin = both.map((c) => c.save());
            // A room, its door, and where the two are put again and again: each outside the other's original view, in his wide picture.
            for (const [d, places] of [[[913, 6, 27], [[231, 330], [73, 428]]], [doors(both[0]).find((d) => d[0] === 221), [[850, 292], [676, 292]]]]) {
                both.forEach((c, i) => { c.load(begin[i]); for (let i = 0; i < 4; i++) c.m._NodeWarp(i, ...d); });
                for (let t = 0; t < 900 && both.some((c) => c.room() !== d[0]); t++) for (const c of both) c.frame([0, 0, 0, 0], 0, 0);
                for (let f = 0; f < 1600; f++) {
                    // At random, then they stand and close their eyes now and then. At the end one of them dies.
                    const k = f % 400 < 120 ? keys().map((v) => v & ~0x40) : [0, 0, 0, 0]; // not up, that is into doors
                    for (const c of both) {
                        for (let i = 0; i < 2; i++) {
                            const K = KIRBY + i * KIRBY_SIZE;
                            if (f % 100 === 0 && f % 400 < 200) places[i].forEach((v, n) => { c.m.HEAPU32[K + 0x40 + n * 4 >> 2] = v << 8; });
                            if (f < 1450) c.m.HEAPU8[K + 0x100] = 6; else if (f === 1450 && i === 1) c.m.HEAPU8[K + 0x100] = 0;
                            c.m.HEAPU8[K + 0x102] = 2;
                        }
                        c.frame(k, 0, 0);
                    }
                    if (f > 20) compare(f);
                }
            }
        }
        check('parts', times > 500 && kinds.size === 3 && dying && !wrong, `${times} times a Kirby on two consoles, ${dying} without health, ${kinds.size} kinds of parts, ${wrong} wrong${text}`);
    },
};
module.exports = { TESTS };
if (require.main === module) (async () => {
    for (const name of process.argv.length > 2 ? process.argv.slice(2) : Object.keys(TESTS)) await TESTS[name]();
    console.log(bad ? 'FAIL' : 'ok', `${bad} faults`);
    process.exit(bad ? 1 : 0);
})();
