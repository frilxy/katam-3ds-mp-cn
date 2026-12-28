// Follows every picture in the rooms by the game's own sprite, from frame to frame, over the wide picture. What comes to the
// border of the original view has to go on as before: it may not stop there, disappear there or be moved to somewhere else.
//   node wide_follow.js FILE...    sessions made by port/ctr/test/tour.js, one after the other
//   node wide_follow.js quiet [frames] [room ...]    goes into the rooms of the bosses and touches nothing, so that every scene
//                                  before a fight runs as it does for a player who watches
//   node wide_follow.js defeat [frames] [room ...]   the same, but the bosses are beaten after 600 frames, and nobody touches
//                                  anything from then on: the scenes after the fights. All bosses have to be beaten
//   node wide_follow.js use TYPE [frames] [room ...]    puts Kirby onto every object of a type (object_types.h, hexadecimal) in its
//                                  room and uses it: 8a and 8b cannons, 80 and 81 chests, 65 shards, 8c mirrors of the lobby
// Judged by comparison: a picture that does the same inside the original view does it anyway.
//   stops     came 24 pixels or more, and then stands still for 30 frames, but not on the ground, visible only outside the
//             original view
//   goes      on its way out, and gone with its middle still in the picture, while only the part of the picture outside the original view shows it
//   comes     is suddenly there, whole in the picture and outside the original view, or more than 16 pixels of it at its edge
//   leaps     more than 48 pixels in one frame, seen before and after
//   shifted   drawn at another distance from its place in the game than the rest of the picture
// Needs the build of port/ppu/test/screens.mk or wide.mk (WIDE_BUILD).
'use strict';
const fs = require('fs'), path = require('path');
const { Wide, ROOT } = require('../../ppu/test/wide.js');
const W = 400, H = 240, STAND = 30, GONE = 8, LEAP = 48, SEEN = 3, CAME = 24, IN = 16, HP = 0x02020EE0 + 0x100, EFFECT_PARENT = 0x44;
const SECONDS = '2e6'; // left in the goal game: they stand in the corner of the screen, see wide_presents.js
const TABLES = Number(/define gSpriteTables .*?(0x0[23][0-9A-Fa-f]+)/.exec(fs.readFileSync(path.join(ROOT, 'build/web/generated/port/ram_symbols.h'), 'utf8'))[1]);

class Follow {
    constructor(c, kinds) { this.c = c; this.info = c.m._malloc(32); this.kinds = kinds; this.frames = 0; this.break(); }
    // A Kirby is put somewhere else by the test: he and what hangs on him begin anew, everything else goes on.
    moved(i) {
        const { c } = this, K = HP - 0x100 + i * 0x1A8, u32 = (a) => c.u32(a) >>> 0;
        for (const at of this.tracks.keys()) if (at >= K && at < K + 0x1A8 || u32(at - 0x10 + 0x70) === K && c.u8(at - 0x10) !== 3 || c.u8(at - 0xC) === 3 && u32(at - 0xC + EFFECT_PARENT) === K) this.tracks.get(at).moved = 2; // drawn there one frame later
    }
    break() { this.tracks = new Map(); this.view = null; this.age = 0; }
    of(kind) { let k = this.kinds.get(kind); if (!k) this.kinds.set(kind, k = { stops: [0, 0], goes: [0, 0], comes: [0, 0], leaps: [0, 0], shifted: [0, 0], text: {} }); return k; }
    say(t, what, outside, text) { const k = this.of(t.kind); if (outside && RIGHT.some((r) => r[0] === what && r[1] === t.kind && (!r[2] || r[2] === this.room))) return; k[what][outside ? 1 : 0]++; if (outside && !k.text[what]) k.text[what] = `${text}, room ${this.room}, ${this.what}`; }
    box(s, x, y) {
        const c = this.c, anim = c.u16(s + 12), index = c.u32(s + 4) >>> 0, size = index >>> 28 ? 16 : 12, a = c.u32((c.u32(TABLES) >>> 0) + 4) >>> 0;
        const f = (c.u32(a + anim * 4) >>> 0) + (index & 0x0FFFFFFF) * size, s16 = (p) => c.u16(p) << 16 >> 16, flags = c.u32(s + 8);
        if (f < 0x08000000 || f >= 0x09000000) return null;
        const w = c.u16(f + 4), h = c.u16(f + 6), ox = s16(f + 8), oy = s16(f + 10);
        const x0 = x - (flags & 0x400 ? w - ox : ox), y0 = y - (flags & 0x800 ? h - oy : oy);
        return [x0, y0, x0 + w, y0 + h];
    }
    // On the ground, or one of the common enemies and foods, which stand and lie about anywhere (wide_alive.js has the enemies).
    rests(o) { const { c } = this, type = c.u8(o + 0x82); return !!(c.u8(o + 0x62) & 4) || c.u8(o) === 1 && (type < 0x38 || type >= 0x5e && type <= 0x64); }
    end(t) {
        // Its last step led away from the original view.
        const out = t.vx * (t.x - W / 2) > 0 && (t.box[2] <= t.left || t.box[0] >= t.left + 240) || t.vy * (t.y - H / 2) > 0 && (t.box[3] <= t.top || t.box[1] >= t.top + 160);
        if (t.inside) this.say(t, 'goes', false); else if (t.shows && out && t.x > 0 && t.x < W && t.y > 0 && t.y < H) this.say(t, 'goes', true, `${t.kind} at ${t.x},${t.y} of the picture, speed ${t.vx},${t.vy}`);
    }
    look() {
        const { c } = this, m = c.m, P = c.picture();
        if (P.reason !== 'ok' || !m._WideTestIsRoom() && c.room() !== 918) return this.break(); // 918 is drawn as a screen
        if (c.room() !== this.room) { this.break(); this.room = c.room(); }
        const list = m._WideTestDrawn(this.info), n = m.HEAP32[this.info >> 2], vx = m.HEAP32[this.info + 4 >> 2], vy = m.HEAP32[this.info + 8 >> 2];
        const shake = [0, 2].map((k) => c.u16(0x0203AD18 + k) << 16 >> 16);
        if (this.view && Math.max(Math.abs(vx - this.view[0]), Math.abs(vy - this.view[1])) > 24) this.break(); // a cut
        this.view = [vx, vy];
        this.frames++; this.age++;
        const now = [], count = new Map(), seen = new Set(), noted = new Map();
        for (let a = m._WideTestNoteList(this.info + 16), i = 0; i < m.HEAP32[this.info + 20 >> 2]; i++, a += m.HEAP32[this.info + 16 >> 2]) noted.set(m.HEAPU32[a >> 2], noted.has(m.HEAPU32[a >> 2]) ? 0 : a + 4); // as it was when the game displayed it; 0: several times
        for (let i = 0; i < n; i++) {
            const e = list + i * 12 >> 2, at = m.HEAPU32[e], x = m.HEAP32[e + 1], y = m.HEAP32[e + 2];
            if (at < 0x02000000 || at >= 0x03008000 || seen.has(at)) continue; // one sprite can be displayed several times
            const box = this.box(at, x, y);
            if (!box) continue;
            const from = noted.get(at);
            seen.add(at);
            const s = { at, x, y, box, kind: c.u16(at + 12).toString(16), dx: from && x - (c.u16(from + 16) << 16 >> 16), dy: from && y - (c.u16(from + 18) << 16 >> 16) }, k = s.dx + ',' + s.dy;
            now.push(s); if (from && s.kind === SECONDS) s.dx = undefined; else if (from) count.set(k, (count.get(k) || 0) + 1); else s.dx = undefined;
        }
        const [shift, many] = [...count].sort((a, b) => b[1] - a[1])[0] || ['0,0', 0], [cx, cy] = shift.split(',').map(Number); // that most sprites have
        for (const s of now) {
            s.inside = s.box[2] > P.left && s.box[0] < P.left + 240 && s.box[3] > P.top && s.box[1] < P.top + 160;
            s.shows = Math.min(s.box[2], W) - Math.max(s.box[0], 0) >= SEEN && Math.min(s.box[3], H) - Math.max(s.box[1], 0) >= SEEN;
            s.left = P.left; s.top = P.top; s.f = this.frames;
            s.wx = s.x + vx - shake[0]; s.wy = s.y + vy - shake[1];
            if (many > 2 && s.dx !== undefined && Math.abs(s.dx - cx) + Math.abs(s.dy - cy) > 2 && s.shows) this.say(s, 'shifted', true, `${s.kind} at ${s.x},${s.y} by ${s.dx},${s.dy}, the rest by ${shift}`);
            const t = this.tracks.get(s.at);
            s.vx = s.vy = s.still = s.steps = s.way = 0; s.told = true; s.ox = s.wx; s.oy = s.wy;
            if (t && t.moved) s.moved = t.moved - 1;
            else if (t && t.kind === s.kind) {
                const px = s.wx - t.wx, py = s.wy - t.wy, d = Math.max(Math.abs(px), Math.abs(py));
                if (d > LEAP && t.f === s.f - 1 && s.shows && t.shows) this.say(s, 'leaps', !(s.inside && t.inside), `${s.kind} from ${t.x},${t.y} to ${s.x},${s.y}`);
                if (d <= LEAP) { s.ox = t.ox; s.oy = t.oy; } // where it was when it began to move: a shake of the picture is no way
                if (d) { s.vx = px; s.vy = py; s.steps = d > LEAP ? 0 : t.steps + 1; s.way = d > LEAP ? 0 : Math.max(t.way, Math.abs(s.wx - s.ox), Math.abs(s.wy - s.oy)); s.told = false; } else {
                    s.still = t.still + 1; s.steps = t.steps; s.way = t.way; s.told = t.told;
                    if (s.still < 4) { s.vx = t.vx; s.vy = t.vy; }
                    if (s.still === STAND && s.steps >= 6 && s.way >= CAME && !s.told && !this.rests(s.at - 0x10)) { s.told = true; if (s.inside) this.say(s, 'stops', false); else if (s.shows) this.say(s, 'stops', true, `${s.kind} at ${s.x},${s.y}`); }
                    if (s.still === STAND) { s.steps = s.way = 0; s.ox = s.wx; s.oy = s.wy; }
                }
            }
            else if (!t && this.age > 40 && s.shows) {
                if (s.inside) this.say(s, 'comes', false);
                else if (s.box[0] >= 0 && s.box[1] >= 0 && s.box[2] <= W && s.box[3] <= H) this.say(s, 'comes', true, `${s.kind} at ${s.x},${s.y}`);
                else if (Math.min(...[s.box[2], s.box[3], W - s.box[0], H - s.box[1]].filter((d, i) => i < 2 ? s.box[i] < 0 : s.box[i] > [W, H][i - 2])) > IN) this.say(s, 'comes', true, `${s.kind} at ${s.x},${s.y}, over the edge`);
            }
            this.tracks.set(s.at, s);
        }
        for (const [at, t] of this.tracks) if (this.frames - t.f > GONE) { this.end(t); this.tracks.delete(at); }
    }
}

// Looked at in pictures and right as it is: check, kind of picture, room (0: any, goal: the goal game's), why.
const RIGHT = [
    ['shifted', '398', 0, 'Dark Mind waits above the original view and is drawn higher, out of the picture'],
    ['shifted', '33d', 738, 'the head of Mega Titan waits above, too'],
    ['shifted', '399', 918, 'the mirrors leave the picture between two passes'], ['leaps', '399', 918, 'the same'],
    ['shifted', '29c', 918, 'the star flies out of the picture'], ['shifted', '2de', 918, 'the same'], ['shifted', '2d', 918, 'the same'],
    ['shifted', '39c', 919, 'comes from above the picture'], ['shifted', '2de', 919, 'comes from below'], ['shifted', '2d', 919, 'the same'], ['shifted', '247', 919, 'the same'],
    ...[980, 981, 982].flatMap((r) => ['2de', '2d'].map((k) => ['shifted', k, r, 'the star of the goal game flies out of the picture'])),
    ['stops', '2df', 0, 'lands and stands'],
    ['shifted', '390', 909, 'the second picture of the knight'], ['shifted', '391', 909, 'the same'],
    ['leaps', '390', 909, 'one object is in both places in turn, with a second picture where it is not'], ['leaps', '391', 909, 'the same'],
    ['goes', '32a', 918, 'explodes with the other enemies when the eye closes'],
    ['goes', 'b', 417, 'Kirby falls out of the room'],
    ['comes', '30d', 822, 'a baby of Gobbler, starts behind him'],
    ['comes', '321', 208, 'ball, shot out of a cannon in the wall'],
    ['comes', '302', 513, 'leaves of the plant that is pulled out'],
    ['stops', '131', 736, 'another Kirby, stands below the picture, where only his arrow shows'],
    ['comes', '32d', 427, 'boomerang, leaves the hand of its thrower'], ['goes', '32d', 427, 'the same one, caught again'], ['comes', '32d', 408, 'the same'], ['goes', '32d', 408, 'the same'],
    ['comes', '315', 705, 'enemy, made anew while the whole picture is white'], ['comes', '309', 326, 'the same'],
    ['comes', '22a', 232, 'on the head of another Kirby, who steps out of a mirror'],
    ['goes', '166', 736, 'flames of a burning Kirby, go out'], ['leaps', '166', 605, 'flames of a burning Kirby, the next one starts at him again'], ['leaps', '166', 736, 'the same'],
    ['comes', '128', 611, 'another Kirby turns into a wheel and back'], ['goes', '128', 611, 'the same'], ['comes', '129', 611, 'sparks behind the wheel'], ['goes', '129', 611, 'the same'],
    ['shifted', '6', 918, 'Kirby, one frame in the yellow flash while the picture shakes'],
    // The recording `last` puts the Kirbys onto a boss that waits above the room, and the game takes them back into it.
    ...['0', '6', '7'].flatMap((k) => [['leaps', k, 912, 'Kirby, back into the room'], ['leaps', k, 914, 'the same'], ['leaps', k, 916, 'the same']]),
    // With `defeat` Kirby is put onto the bosses, and what they throw starts there.
    ['comes', '2ef', 557, 'thrown'], ['comes', '2f0', 557, 'thrown'], ['comes', '2ee', 557, 'thrown'], ['comes', '2f4', 557, 'thrown'],
];

// Where the ROM's room lists have bosses: [room, x, y] in tiles.
function bosses(c) {
    const LISTS = 0x08d637ac, PROPS = 0x089331ac, out = new Map(), inRom = (a) => a >= 0x08000000 && a < 0x09000000;
    for (let r = 0; r < 983; r++) {
        const at = c.u16(PROPS + r * 0x28 + 0x20), a = at < 287 ? c.u32(LISTS + at * 4) >>> 0 : 0;
        for (let o = inRom(a) ? c.u32(a) >>> 0 : 0, n = 0; inRom(o) && n < 200 && c.u8(o + 1); n++, o += c.u8(o + 1))
            if (c.u8(o + 12) >= 0x38 && c.u8(o + 12) <= 0x52 && !out.has(r)) out.set(r, [r, Math.max(3, (c.u16(o + 6) >> 4) - 6), c.u16(o + 8) >> 4]);
    }
    const doors = new Map(require('./core.js').doors(c).reverse().map((d) => [d[0], d])); // the game's own way in, if there is one
    return [...out.values()].map((d) => doors.get(d[0]) || d);
}

// Goes into a boss's room and calls look(frame) after every frame. With `defeat` its bosses are left with 1 health after 600
// frames and Kirby attacks right on them until they are gone, sparking or with the Master Sword. Returns whether the room was reached, and the frame of the defeat.
const FIGHT = 600, ABILITY = HP + 3, SPARK = 15, MASTER = 26;
function play(c, begin, d, long, defeat, look, put = () => {}) {
    const none = [0, 0, 0, 0], { tasks, fn } = require('./core.js');
    const alive = () => tasks(c).filter((t) => ['ObjectMain', 'sub_0810B1F4', 'sub_08101560'].includes(fn(t.main)) && c.u8(t.p + 0x82) >= 0x38 && c.u8(t.p + 0x82) <= 0x52 && c.u16(t.p + 0x60) === c.room()).map((t) => t.p);
    const u32 = (a, v) => { c.m.HEAPU32[a >> 2] = v; };
    let sent = 0, beaten = 0;
    c.load(begin);
    for (let t = 0; c.room() !== d[0]; t++) { if (t === 900) return { reached: false }; sent = sent || c.m._NodeWarp(0, ...d); c.frame(none, 0, 1); }
    for (let f = 0; f < long + (defeat ? beaten || 6000 : 0); f++) {
        const hp = c.u8(HP);
        if (hp > 0 && hp < 4) c.m.HEAPU8[HP] = 6;
        if (defeat && f >= FIGHT && !beaten) {
            const here = alive();
            if (!here.length) beaten = f;
            for (const p of here) if (c.u16(p + 0x80) << 16 >> 16 > 1) c.m.HEAPU16[p + 0x80 >> 1] = 1;
            const every = 15, take = c.room() >= 910 && c.room() < 919 && c.u8(ABILITY) !== MASTER;
            const goal = take ? tasks(c).filter((t) => c.u8(t.p + 0x82) === 0x90 && c.u16(t.p + 0x60) === c.room()).map((t) => t.p) : here; // the sword first
            if (goal.length && f % every === 0) { const p = goal[f / every % goal.length]; u32(HP - 0x100 + 0x40, c.u32(p + 0x40)); u32(HP - 0x100 + 0x44, c.u32(p + 0x44)); put(); }
        }
        const fight = defeat && f >= FIGHT && !beaten;
        const sword = c.room() >= 910;
        if (fight && f % 60 === 0 && c.u8(ABILITY) !== SPARK && !sword) c.m.HEAPU8[ABILITY] = SPARK;
        c.frame(fight && (sword ? f % 12 < 4 : f % 60 < 50) ? [2, 0, 0, 0] : none, 0, 0);
        look(f, beaten);
        if (!defeat && c.room() !== d[0]) break;
    }
    return { reached: true, beaten };
}

// The same with four people who press at random and are put onto the bosses in turn, for bosses that one Kirby with one kind
// of attack does not beat. Nobody touches anything any more once they are beaten.
const CROWD = [516, 710, 910, 912, 916];
function crowd(c, d, long, look, put) {
    const { tasks, fn, players } = require('./core.js'), KIRBY = HP - 0x100, SIZE = 0x1A8, none = [0, 0, 0, 0], who = [0, 1, 2, 3], next = players(5);
    const at = (i) => c.u16(KIRBY + i * SIZE + 0x60), s16 = (a) => c.u16(a) << 16 >> 16;
    let beaten = 0;
    c.start(15, 0, 3);
    for (let t = 0; t < 120; t++) c.frame(none, 0, 1);
    for (let t = 0; who.some((i) => at(i) !== d[0]); t++) {
        if (t === 900) return { reached: false };
        if (t % 60 === 0) for (const i of who) if (at(i) !== d[0]) c.m._NodeWarp(i, ...d);
        c.frame(none, 0, 1);
    }
    for (let f = 0; f < long + (beaten || 6000); f++) {
        for (const i of who) { const p = HP + i * SIZE; if (c.u8(p) < 4) c.m.HEAPU8[p] = 6; if (c.u8(p + 2) < 3) c.m.HEAPU8[p + 2] = 3; }
        const here = tasks(c).filter((t) => fn(t.main) === 'ObjectMain' && c.u8(t.p + 0x82) >= 0x38 && c.u8(t.p + 0x82) <= 0x52 && c.u16(t.p + 0x60) === d[0]).map((t) => t.p);
        if (f >= FIGHT && !here.length && !beaten) beaten = f;
        if (f >= FIGHT && !beaten) {
            for (const p of here) if (s16(p + 0x80) > 1) c.m.HEAPU16[p + 0x80 >> 1] = 1;
            const p = here[f / 15 % here.length], i = f / 15 % 4;
            if (f % 15 === 0) { for (const o of [0x40, 0x44]) c.m.HEAPU32[KIRBY + i * SIZE + o >> 2] = c.u32(p + o); put(i); }
        }
        const k = next().map((v) => v & ~0x4C); // no menu, no door
        c.frame(beaten ? none : k, 0, 0);
        look(f, beaten);
    }
    return { reached: true, beaten };
}

// Where the ROM's room lists have a type of object: [room, x, y] in tiles, one for each room.
function placed(c, type) {
    const LISTS = 0x08d637ac, PROPS = 0x089331ac, out = new Map(), inRom = (a) => a >= 0x08000000 && a < 0x09000000;
    for (let r = 0; r < 983; r++) {
        const at = c.u16(PROPS + r * 0x28 + 0x20), a = at < 287 ? c.u32(LISTS + at * 4) >>> 0 : 0;
        for (let o = inRom(a) ? c.u32(a) >>> 0 : 0, n = 0; inRom(o) && n < 200 && c.u8(o + 1); n++, o += c.u8(o + 1))
            if (c.u8(o + 12) === type && !out.has(r)) out.set(r, [r, c.u16(o + 6) >> 4, c.u16(o + 8) >> 4]);
    }
    return [...out.values()];
}

// Kirby onto the objects of a type in turn, with Up and B, for `long` frames; a cannon he sits in is lit. Returns whether
// the room was reached.
const CANNON = 0x8a, LIT = 0xb6, INSIDE = 0xb8;
function use(c, begin, d, type, long, look) {
    const { tasks, fn } = require('./core.js'), KIRBY = HP - 0x100;
    let sent = 0, wait = 0, fired = 0;
    c.load(begin);
    for (let t = 0; c.room() !== d[0]; t++) { if (t === 900) return { reached: false }; sent = sent || c.m._NodeWarp(0, ...d); c.frame([0, 0, 0, 0], 0, 1); }
    for (let f = 0; f < long; f++) {
        const here = tasks(c).filter((t) => fn(t.main) === 'ObjectMain' && c.u8(t.p + 0x82) === type && c.u16(t.p + 0x60) === c.room()).map((t) => t.p);
        if (c.u8(HP) < 4) c.m.HEAPU8[HP] = 6;
        let moved = false;
        // Some cannons are closed until something else in the room has happened: gUnk_02023388[room in use][number].
        if (type === CANNON) for (const p of here) c.m.HEAPU32[0x02023388 + c.u8(0x02023530 + 0x65E) * 0x40 + c.u16((c.u32(p + 0xB0) >>> 0) + 0x14) * 4 >> 2] = 0;
        const sits = type === CANNON && here.find((p) => c.u8(p + INSIDE) & 1);
        if (sits && ++wait > 40) { c.m.HEAPU8[sits + LIT] |= 2; wait = 0; fired = f; }
        if (here.length && !sits && f % 150 === 40 && (!fired || f - fired > 400)) {
            const p = here[Math.floor(f / 150) % here.length];
            c.m.HEAPU32[KIRBY + 0x40 >> 2] = c.u32(p + 0x40); c.m.HEAPU32[KIRBY + 0x44 >> 2] = c.u32(p + 0x44) - 0x800;
            moved = true; // the camera jumps with him, and the game makes the enemies anew
        }
        c.frame([f % 150 > 55 && f % 150 < 75 ? 0x40 : f % 150 > 90 && f % 20 < 4 ? 2 : 0, 0, 0, 0], 0, 0);
        look(f, moved);
    }
    return { reached: true, fired };
}

module.exports = { Follow, bosses, play, placed, use };
if (require.main === module) (async () => {
    const kinds = new Map(), args = process.argv.slice(2); let frames = 0, bad = 0;
    if (args[0] === 'use') {
        const c = await Wide.open(1), type = parseInt(args[1], 16), long = +args[2] || 700, only = args.slice(3).map(Number), rooms = new Set();
        let fired = 0;
        c.start(1, 0, 3);
        for (let i = 0; i < 120; i++) c.frame([0, 0, 0, 0], 0, 1);
        const begin = c.save(), all = placed(c, type).filter((d) => !only.length || only.includes(d[0])), missed = [];
        for (const d of all) {
            const w = new Follow(c, kinds), r = use(c, begin, d, type, long, (f, moved) => { if (moved) w.break(); w.what = `use ${args[1]} in ${d[0]}, frame ${f}`; w.look(); rooms.add(c.room()); });
            if (!r.reached) missed.push(d[0]);
            fired += !!r.fired; frames += w.frames;
        }
        console.log(`  type ${args[1]}: ${all.length} rooms, ${rooms.size} seen${type === CANNON ? `, fired in ${fired}` : ''}${missed.length ? ', not entered: ' + missed.join(' ') : ''}`);
        if (!all.length || type === CANNON && fired < all.length) bad++;
    } else if (args[0] === 'quiet' || args[0] === 'defeat') {
        const c = await Wide.open(1), long = +args[1] || 1500, only = args.slice(2).map(Number), rooms = new Set();
        c.start(1, 0, 3);
        for (let i = 0; i < 120; i++) c.frame([0, 0, 0, 0], 0, 1);
        const begin = c.save();
        for (const d of bosses(c)) {
            if (only.length && !only.includes(d[0])) continue;
            const w = new Follow(c, kinds);
            const see = (f, beaten) => { w.what = `${args[0]} ${d[0]}, frame ${f}${beaten ? ', beaten at ' + beaten : ''}`; w.look(); rooms.add(c.room()); }, many = args[0] === 'defeat' && CROWD.includes(d[0]);
            const r = many ? crowd(c, d, long, see, (i) => w.moved(i)) : play(c, begin, d, long, args[0] === 'defeat', see, () => w.moved(0));
            if (!r.reached) { console.log('  room', d[0], 'not entered'); bad++; } else if (args[0] === 'defeat' && !r.beaten) { console.log('  room', d[0], 'boss not beaten'); bad++; }
            frames += w.frames;
        }
        console.log('  rooms', [...rooms].join(' '));
    } else for (const name of args) {
        const file = fs.readFileSync(name), c = await Wide.open(1), w = new Follow(c, kinds);
        c.start(file.readUInt32LE(12), 0, file.readUInt32LE(8));
        for (let f = 0; f < file.readUInt32LE(4); f++) {
            const at = 16 + f * 172, k = [0, 1, 2, 3].map((i) => file.readUInt16LE(at + i * 2));
            for (let i = 0; i < 4; i++) if (file.readUInt16LE(at + 12 + i * 4) !== 0xffff) c.m._NodeWarp(i, file.readUInt16LE(at + 12 + i * 4), file[at + 14 + i * 4], file[at + 15 + i * 4]);
            for (let i = 0, a; i < 12 && (a = file.readUInt32LE(at + 76 + i * 8)); i++) {
                c.m.HEAPU32[a >> 2] = file.readUInt32LE(at + 80 + i * 8);
                const of = a - (HP - 0x100); if (of >= 0 && of < 4 * 0x1A8 && [0x40, 0x44].includes(of % 0x1A8)) w.moved(Math.floor(of / 0x1A8));
            }
            c.frame(k, file[at + 8], 0);
            w.what = `${path.basename(name)} frame ${f}`;
            w.look();
        }
        frames += w.frames;
    }
    for (const k of kinds.values()) for (const what of ['stops', 'goes', 'comes', 'leaps', 'shifted']) if (k[what][1] && !k[what][0]) { bad++; console.log(`  ${what}: ${k[what][1]} times, ${k.text[what]}`); }
    console.log(bad ? 'FAIL' : 'ok', `${frames} frames in rooms, ${kinds.size} kinds of pictures, ${bad} do outside the original view what they never do inside`);
    process.exitCode = bad ? 1 : 0;
})();
