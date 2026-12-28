// The presents and the star blocks that fall down during the flight of the goal game, as the wide picture shows them.
//   node wide_presents.js [rides] [first seed]     default: 6 rides, the three rooms in turn with 1 to 4 players
//   PLAY=1: the Kirbys fly around and catch things; nobody pauses
//   SHOT=folder: also writes pictures of the first ride
// It fails if one of them
//   appears   is seen for the first time anywhere but at the upper edge of the picture, unless the picture is still white
//   moves     is not drawn where it is in the game, or falls faster or slower in sight than when it reaches the original view
//   late      is not where the original creates it, in a frame of the ROM's list, or does not fall from there as the original's do
// if the seconds that are left are not as far from the lower right corner of the picture as on the original's screen,
// if the star hangs at the upper edge afterwards, or if the game runs out of tasks, places for objects or memory for sprites. ORIGINAL=1 shows how it is with the original's rule.
// Needs the build of port/ppu/test/screens.mk or wide.mk (WIDE_BUILD).
'use strict';
const fs = require('fs'), path = require('path');
const { Wide, players } = require('../../ppu/test/wide.js');
const { tasks, fn, symbol } = require('./core.js');
const { placed, Follow } = require('./wide_follow.js');
const KIRBY = 0x02020EE0, SIZE = 0x1A8, LEVEL = 0x02023530, LEVEL_SIZE = 0x668, GOAL_STAR = 0x85, PRESENT = 0x69, NO_VIDEO = 1, RIDING = 90;
const SECONDS = 0x2E6; // the picture of the digits
const STAR = 0x2DE; // that they ride on
const LIST = 0xD4; // of the goal star: when something falls, and what
const PLACES = 0x020229D4; // one bit for each of the 32 places for objects that the game creates itself
const kirby = (i, o) => KIRBY + i * SIZE + o, s32 = (c, a) => c.u32(a) | 0;

function board(c, n, room) {
    const none = [0, 0, 0, 0], cpu = 15 & ~((1 << n) - 1);
    for (let i = 0; i < 120; i++) c.frame(none, cpu, NO_VIDEO);
    const d = placed(c, GOAL_STAR).find((d) => d[0] === room);
    for (let i = 0; i < n; i++) c.m._NodeWarp(i, ...d);
    for (let f = 0; f < 900; f++) {
        const star = tasks(c).find((t) => fn(t.main) === 'ObjectMain' && c.u8(t.p + 0x82) === GOAL_STAR);
        if (star && f > 100 && f % 4 === 0) for (let i = 0; i < n; i++) if (c.u16(kirby(i, 0xD4)) < RIDING && c.u16(kirby(i, 0x60)) === room)
            for (const o of [0x40, 0x44]) c.m.HEAPU32[kirby(i, o) >> 2] = c.u32(star.p + o);
        c.frame(none, cpu, 0);
        if ([...Array(n).keys()].every((i) => c.u16(kirby(i, 0xD4)) >= RIDING)) return true;
    }
    return false;
}

// One ride. Returns what fell: kind, column, and for every frame its place.
function ride(c, n, me, seed, room, shot) {
    const cpu = 15 & ~((1 << n) - 1), level = LEVEL + me * LEVEL_SIZE, fell = [], now = new Map(), most = { tasks: 0, places: 0, presents: 0, vram: 0 }, digits = { n: 0, off: 0 };
    const F = new Follow(c, new Map()), info = c.m._malloc(32), keys = players(seed);
    c.start((1 << n) - 1, me, seed);
    if (!board(c, n, room)) throw new Error('nobody got onto the star');
    let begun = -1, when = [];
    for (let f = 0; f < 1700; f++) {
        c.frame(process.env.PLAY === '1' ? keys().map((k) => k & 0xF3) : [0, 0, 0, 0], cpu, 0);
        if (c.room() !== room) break;
        const flying = c.u32(level + 0x1EC) === 3, list = tasks(c);
        if (!flying) { if (begun >= 0 && !now.size) break; if (begun < 0) continue; }
        if (begun < 0) {
            begun = f;
            const star = list.find((t) => fn(t.main) === 'ObjectMain' && c.u8(t.p + 0x82) === GOAL_STAR);
            for (let a = c.u32(star.p + LIST) >>> 0; c.u16(a) !== 0xFFFF; a += 0x3C) when.push(c.u16(a) + 2); // the star begins to count two frames after the camera stands
        }
        const view = s32(c, level + 0x10) >> 8, P = c.picture(), drawn = new Map(), here = new Set();
        for (let a = c.m._WideTestDrawn(info) >> 2, i = 0; i < c.m.HEAP32[info >> 2]; i++, a += 3) drawn.set(c.m.HEAPU32[a], [c.m.HEAP32[a + 1], c.m.HEAP32[a + 2]]);
        for (let a = c.m._WideTestNoteList(info + 16), i = 0; i < c.u32(info + 20); i++, a += c.u32(info + 16)) if (c.u16(a + 16) === SECONDS && P.width === 400) {
            const [x, y] = [20, 22].map((o) => c.u16(a + o) << 16 >> 16), d = drawn.get(c.u32(a) >>> 0);
            digits.n++;
            if (!d || d[0] !== x + 160 || d[1] !== y + 80) digits.off++;
        }
        let white = null;
        const pale = () => { if (white === null) { const p = c.m.HEAPU16; let k = 0; for (let i = 0; i < 400; i++) { const v = p[(P.pixels >> 1) + (i * 7 % P.height) * P.stride + i * 13 % P.width]; k += (v & 31) + (v >> 5 & 31) + (v >> 10 & 31); } white = k / 400 / 93; } return white; };
        for (const t of list) {
            if (fn(t.main) !== 'ObjectMain' || c.u8(t.p + 0x82) !== PRESENT) continue;
            here.add(t.p);
            const x = s32(c, t.p + 0x40), y = s32(c, t.p + 0x44) - (view << 8);
            let o = now.get(t.p);
            if (!o) { now.set(t.p, o = { kind: c.u32(t.p + 0xB4), col: x >> 8, at: [], n: fell.length }); fell.push(o); }
            const d = drawn.get(t.p + 0x10), box = d && F.box(t.p + 0x10, d[0], d[1]);
            const gone = !!(c.u32(t.p + 8) & 0x1400);
            o.at.push({ f: f - begun, riding: flying && view === 0x280, x, y, box: gone ? null : box, dy: d ? d[1] - P.top - (y >> 8) : 0, wide: P.width === 400, white: box && box[3] > 0 && !o.seen ? pale() : 0, gone });
            if (box && box[3] > 0) o.seen = true;
        }
        for (const p of now.keys()) if (!here.has(p)) now.delete(p);
        most.tasks = Math.max(most.tasks, list.length); most.presents = Math.max(most.presents, here.size);
        let b = c.u32(PLACES) >>> 0, k = 0; for (; b; b &= b - 1) k++; most.places = Math.max(most.places, k);
        if (shot && P.width === 400 && here.size && shot.frames(f - begun)) c.write(path.join(shot.dir, `ride${String(f - begun).padStart(4, '0')}.ppm`), P.pixels, P.width, P.height, P.stride);
    }
    // The star flies away. Where the original does not show it any more, it does not hang in the picture.
    let still = 0, hangs = 0, old = '';
    for (let f = 0; f < 200 && c.room() === room; f++) {
        c.frame([0, 0, 0, 0], cpu, 0);
        const P = c.picture(), here = [];
        for (let a = c.m._WideTestDrawn(info) >> 2, i = 0; i < c.m.HEAP32[info >> 2]; i++, a += 3) {
            const at = c.m.HEAPU32[a], body = at >= KIRBY && at < KIRBY + 4 * SIZE, box = at && (body || c.u16(at + 12) === STAR) && F.box(at, c.m.HEAP32[a + 1], c.m.HEAP32[a + 2]);
            if (box && box[3] > 0 && box[1] < P.top) here.push(box.join());
        }
        still = here.length && here.join(' ') === old ? still + 1 : 0;
        old = here.join(' ');
        hangs = Math.max(hangs, still);
    }
    return { fell, most, when, digits, hangs };
}

// What is wrong with the drawing of one.
function look(all) {
    const o = { ...all, at: all.at.filter((a) => a.riding) }; // later the camera moves
    const bad = [], seen = o.at.filter((a) => a.box && !a.gone && a.wide);
    const first = seen.find((a) => a.box[3] > 0), fall = o.at.filter((a) => !a.gone);
    const steps = fall.slice(1).map((a, i) => a.y - fall[i].y).filter((d) => d).sort((a, b) => a - b), speed = steps[steps.length >> 1] || 0; // most of the time
    if (first && first.box[3] > (speed >> 8) + 2 && first.white < 0.97) bad.push(['appears', `${first.box[3]} pixels of it are suddenly there`]);
    const off = seen.filter((a) => a.box[3] > 0 && Math.abs(a.dy) > 1);
    if (off.length) bad.push(['moves', `drawn ${Math.max(...off.map((a) => Math.abs(a.dy)))} pixels away from its place, in ${off.length} frames`]);
    for (let i = 1; i < seen.length; i++) if (seen[i].box[3] > 0 && seen[i - 1].box[3] > 0 && Math.abs(seen[i].box[1] - seen[i - 1].box[1] - speed / 256) > 1.01) { bad.push(['moves', `${seen[i].box[1] - seen[i - 1].box[1]} pixels in a frame instead of ${speed / 256}`]); break; }
    return bad;
}
const side = (o) => (o.at[0].x >> 8) > 0x90; // the columns are 25 pixels apart, the first step may be 6 already
module.exports = { ride };
if (require.main === module) (async () => {
    const rides = Number(process.argv[2] || 6), from = Number(process.argv[3] || 1), sum = new Map(), shot = process.env.SHOT;
    let all = 0, faults = 0, compared = 0;
    const ways = new Map(), rest = []; // kind and side: the way from the first frame on, as often as the original has shown it
    const learn = (q, when) => {
        const w = q.at.filter((x) => x.riding), key = `${q.kind},${side(q)}`;
        if (!w.length) return;
        if (!when.includes(w[0].f)) count('list', `the original has one in frame ${w[0].f}`);
        const old = ways.get(key), way = w.map((x) => [x.x - w[0].x, x.y, x.gone]);
        if (!old || way.length > old.length) ways.set(key, way);
    };
    const count = (what, text) => { faults++; const e = sum.get(what) || { n: 0, text }; e.n++; sum.set(what, e); };
    for (let r = 0; r < rides; r++) {
        const n = 1 + r % 4, room = 980 + r % 3, seed = from + r, me = r % n;
        const c = await Wide.open(1), o = await Wide.open(1);
        o.m._WideTestRule(0);
        const pic = shot && !r ? { dir: shot, frames: (f) => f < 400 && f % 2 === 0 } : null;
        if (process.env.ORIGINAL) c.m._WideTestRule(0);
        const a = ride(c, n, me, seed, room, pic), b = ride(o, n, me, seed, room, null);
        for (const p of a.fell) { all++; for (const [what, text] of look(p)) count(`${what}, kind ${p.kind}`, `${text}, room ${room}, seed ${seed}`); }
        // Which ones come is drawn by lot, and others draw lots too, so both rides differ. But the frames are the ROM's, and so is the way.
        for (const q of b.fell) learn(q, b.when);
        rest.push([a, room, seed]);
        console.log(`room ${room}, ${n} players, seed ${seed}: ${a.fell.length} fell; at most ${a.most.presents} at a time, ${a.most.places} of 32 places, ${a.most.tasks} tasks (original's rule: ${b.fell.length} fell; ${b.most.presents}, ${b.most.places}, ${b.most.tasks})`);
        if (!a.digits.n || a.digits.off) count('seconds', `${a.digits.off} of ${a.digits.n} digits are not in the corner, room ${room}`);
        if (a.hangs > 4) count('hangs', `the star stands at the upper edge for ${a.hangs} frames after the ride, room ${room}`);
        if (a.most.places >= 32) count('places', 'all places for objects were in use');
    }
    for (const [a, room, seed] of rest) for (const p of a.fell) {
        const way = ways.get(`${p.kind},${side(p)}`), w = p.at.filter((x) => x.riding);
        if (!way || !w.length) continue;
        const i = w.findIndex((x) => x.y === way[0][1]), last = [...w].reverse().findIndex((x) => x.y === way[0][1]), at = i < 0 ? -1 : w.length - 1 - last;
        if (at < 0 ? w[w.length - 1].y > way[0][1] : !a.when.includes(w[at].f)) { count('late', `kind ${p.kind} is there in frame ${at < 0 ? '-' : w[at].f}, which is not in the list, room ${room}, seed ${seed}`); continue; }
        if (at < 0) continue; // the ride was over before
        compared++;
        if (w.some((x) => x.x !== w[0].x && x.f < w[at].f)) count('late', `kind ${p.kind} moves aside too early`);
        // Once it was caught it goes its own way.
        for (let k = 0; at + k < w.length && k < way.length && !w[at + k].gone && !way[k][2]; k++) if (w[at + k].y !== way[k][1] || w[at + k].x - w[at].x !== way[k][0]) {
            count('late', `kind ${p.kind} is at ${(w[at + k].x - w[at].x) / 256},${w[at + k].y / 256} after ${k} frames instead of ${way[k][0] / 256},${way[k][1] / 256}, room ${room}, seed ${seed}`); break; }
    }
    for (const [what, e] of [...sum].sort()) console.log(`  ${what}: ${e.n} times, ${e.text}`);
    console.log(faults || !all || !compared ? 'FAIL' : 'ok', `presents: ${all} looked at, ${compared} compared with the original's way, ${faults} faults`);
    process.exit(faults || !all || !compared ? 1 : 0);
})();
