// Does everything in the wide picture live? Follows what is drawn from frame to frame, by the sprites of the
// scene alone, and compares it with how the same pictures behave inside the original view.
//   node wide_alive.js learn OUT [part parts] [room ...]    stands for 10 seconds at every place of every room: how
//                                                            long things rest and how they move inside
//   node wide_alive.js rooms OUT [part parts] [room ...]    a walk through the rooms, with turns and stops
//   node wide_alive.js tour OUT FILE                         a session of port/ctr/test/tour.js
//   node wide_alive.js witness OUT FAULTS [part parts]      with the original's rule: stands so that each place in FAULTS
//                                                            is inside the original view, and looks what happens there
//   node wide_alive.js report DETAIL IN...                   the numbers of all of these together
// Outside the original view:
//   frozen   more than 20 frames without another picture, colour or place, and one and a half times as long as
//            this picture ever stood still inside, although its object moves or changes there
//   jumps    a step from one frame to the next that is longer than any of this object inside
//   slides   moves on with one picture, one and a half times as long as this picture ever does inside
//   appears  in the middle of the picture, or vanishes there, and no picture of this object does so inside
//   hidden   an object that the game still has is not drawn any more, one and a half times as long as this kind ever inside
// "game": drawn by the game itself, which shows how much of this is the game's own behaviour.
'use strict';
const fs = require('fs'), path = require('path');
const [mode, ...args] = process.argv.slice(2);
const KIRBY = 0x02020EE0, LEVEL = 0x02023530, STRIDE = 0x668, W = 400, H = 240, SPEED = 2.5, EDGE = 8, DARK = 8, DEFEATED = 0x8000, LOWEST = 208; // below, the display is left out, and things come out from under it
const SIZE = [[8, 8], [16, 16], [32, 32], [64, 64], [16, 8], [32, 8], [32, 16], [64, 32], [8, 16], [8, 32], [16, 32], [32, 64]];

const SPRITE = 20; // sizeof(PpuWideSprite)

class Watch {
    constructor(c) {
        this.c = c;
        this.info = c.m._malloc(32);
        this.at = c.m._WideTestSceneSize() - 0x6000 - 4 - 256 * SPRITE; // scene.sprite
        this.ref = new Map(); this.runs = []; this.steps = []; this.ends = []; this.lists = []; this.hides = new Map(); this.hid = []; // hides: the longest of each kind inside
        this.pairs = new Set(); this.frames = 0; this.seen = [0, 0, 0]; // sprites: inside, outside by the game, outside by the wide view
        this.break();
    }
    break() { this.objects = new Map(); this.tracks = []; this.there = null; this.age = 0; this.view = null; this.fresh = true; }
    of(h) {
        let r = this.ref.get(h);
        if (!r) this.ref.set(h, r = { n: 0, still: 0, slide: 0, step: 0, starts: 0, ends: 0, types: {} });
        return r;
    }
    // How much there is to be seen while a room fades in or out: the range of its brightness, 0 to 255.
    contrast() {
        const p = this.c.picture();
        let lo = 255, hi = 0;
        for (let y = 30; y < 210; y += 10) for (let x = 5; x < p.width; x += 10) {
            const v = this.c.m.HEAPU16[(p.pixels >> 1) + y * p.stride + x], b = ((v & 31) + (v >> 5 & 31) + (v >> 10 & 31)) * 255 / 93;
            lo = Math.min(lo, b); hi = Math.max(hi, b);
        }
        return hi - lo;
    }
    // A thing that the game draws and that jumps, jumps in the game's list as well. If the object there stays, another
    // spark, star or limb of it has got this picture.
    still(g, at, step) {
        let near = 32, own = Infinity;
        for (const [o, q] of at) {
            const d = Math.hypot(q[1] - g.cx, q[2] - g.cy), was = this.places && this.places.get(o);
            if (d < near && was && was[0] === q[0]) { near = d; own = Math.hypot(q[1] - was[1], q[2] - was[2]); }
        }
        return own < step - 2 && own < 4;
    }
    groups() {
        const { c } = this, m = c.m, u16 = m.HEAPU16, u32 = m.HEAPU32, s16 = (a) => u16[a >> 1] << 16 >> 16;
        const scene = m._WideTestScene(), n = u32[scene + this.at - 4 >> 2], list = [], vram = u32[scene >> 2] + 0x10000;
        m._WideTestDrawn(this.info);
        const vx = m.HEAP32[this.info + 4 >> 2], vy = m.HEAP32[this.info + 8 >> 2];
        if (n > 256) throw Error(`${n} sprites: PpuWideSprite is not ${SPRITE} bytes long`);
        let g = null, next = 0;
        for (let i = 0, a = scene + this.at; i < n; i++, a += SPRITE) {
            const x = s16(a), y = s16(a + 2), a0 = u16[a + 4 >> 1], a1 = u16[a + 6 >> 1], a2 = u16[a + 8 >> 1], tiles = u32[a + 12 >> 2];
            const [w, h] = SIZE[(a0 >> 14) * 4 + (a1 >> 14)] || [8, 8], tile = a2 & 0x3FF, size = w * h / 64, pal = a2 >> 12, k = tiles + ':' + (a2 >> 10);
            if (!g || g.k !== k || (tile !== next && !(tile >= g.lo && tile < g.hi)) || x > g.x1 + 8 || x + w < g.x0 - 8 || y > g.y1 + 8 || y + h < g.y0 - 8) {
                g = { k, ours: tiles !== vram, lo: tile, hi: tile, x0: x, y0: y, x1: x + w, y1: y + h, hash: 0, pal };
                list.push(g);
            }
            next = tile + size;
            g.lo = Math.min(g.lo, tile); g.hi = Math.max(g.hi, next);
            g.x0 = Math.min(g.x0, x); g.y0 = Math.min(g.y0, y); g.x1 = Math.max(g.x1, x + w); g.y1 = Math.max(g.y1, y + h);
            let q = 0x811c9dc5 ^ w << 8 ^ h;
            for (let p = tiles + tile * 32 >> 2, e = p + size * 8; p < e; p++) q = Math.imul(q ^ u32[p], 0x01000193) ^ q >>> 15;
            g.hash = g.hash + (q >>> 0) >>> 0;
        }
        for (const g of list) {
            const p = scene + 4 + 88 + 512 + g.pal * 32 >> 2; // its colours
            let q = 0;
            for (let i = 0; i < 8; i++) q = Math.imul(q ^ u32[p + i], 0x01000193) ^ q >>> 15;
            g.colour = q;
        }
        return { list, vx, vy };
    }
    look() {
        const { c } = this;
        if (c.picture().reason !== 'ok' || !c.m._WideTestIsRoom()) return this.break();
        const slot = c.u8(0x0203AD3C), L = LEVEL + slot * STRIDE, room = c.room(), P = c.picture(), { list, vx, vy } = this.groups();
        if (room !== this.room) { this.break(); this.room = room; }
        const shake = [0, 2].map((k) => c.u16(0x0203AD18 + k) << 16 >> 16); // of the whole picture
        const still = c.u32(0x03000510 + 4) & (1 << slot | 0x10);
        this.frames++;
        // What belongs to a Kirby is not looked at.
        const kirbys = [0, 1, 2, 3].map((i) => KIRBY + i * 0x1A8).filter((k) => c.u16(k + 0x60) === room).map((k) => [(c.m.HEAP32[k + 0x40 >> 2] >> 8) - vx, (c.m.HEAP32[k + 0x44 >> 2] >> 8) - vy]);
        const objects = [], all = [], there = new Map(), at = new Map();
        for (let p = 0; p < 4; p++) { // the game hands objects over from one player's list to another's
            if (c.u16(LEVEL + p * STRIDE + 0x5F8) !== room) continue;
            for (let n = c.u32(LEVEL + p * STRIDE + 0x1F0), i = 0; n && i < 64; n = c.u32(n), i++) {
                const o = c.u32(n + 8) - 0x56, q = { type: c.u8(o + 0x82), x: (c.m.HEAP32[o + 0x40 >> 2] >> 8) - vx, y: (c.m.HEAP32[o + 0x44 >> 2] >> 8) - vy, health: c.u16(o + 0x80) << 16 >> 16, flags: c.u32(o + 8) };
                objects.push([q.type, q.x, q.y]);
                q.o = o; all.push(q);
                at.set(o, [q.type, q.x + vx, q.y + vy]);
                // An object of the room comes and goes outside the picture. One that is defeated or used up may go.
                if (c.u32(o + 0xB0) >>> 24 === 8) there.set(c.u32(o + 0xB0), q);
            }
        }
        const shows = (q) => q.x >= EDGE && q.x <= W - EDGE && q.y >= EDGE && q.y <= H - EDGE, before = this.there;
        if (this.view && Math.max(Math.abs(vx - this.view[0]), Math.abs(vy - this.view[1])) > 16) this.age = 0;
        if (before && !before.size) this.age = 0; // the same room, entered again
        this.view = [vx, vy]; this.age++;
        if (before && !this.fresh) {
            const cut = this.age === 1 ? 'with the cut' : this.contrast() < DARK ? 'in a black or white picture' : '';
            // Nobody sees what changes together with the picture, or while the whole picture has one colour.
            const say = (q, what) => this.lists.push([q.type, what === 'ends' ? what : cut ? 'unseen' : what, room, `${what !== 'ends' && cut ? `${what} ${cut}, ` : this.age <= 30 ? `${this.age} frames after a new picture, contrast ${Math.round(this.contrast())}, ` : ''}room ${room} at ${q.x + vx},${q.y + vy}, picture ${vx},${vy}, ${q.x >= P.left && q.x < P.left + 240 && q.y >= P.top && q.y < P.top + 160 ? 'original view' : 'outside'}, health ${q.health}, flags ${q.flags.toString(16)}, ${this.what || ''}`]);
            // Where the tasks run low the game creates nothing earlier than the original does, and marks the room: PORT_HELD.
            const late = c.u8(L + 0x667) === 1;
            for (const [t, q] of there) if (!before.has(t) && shows(q)) say(q, late && !cut ? 'late' : 'comes');
            for (const [t, q] of before) if (!there.has(t) && shows(q)) say(q, q.health > 0 && !(q.flags & DEFEATED) ? 'goes' : 'ends');
        }
        this.there = there;
        const now = [];
        for (const g of list) {
            const cx = (g.x0 + g.x1) / 2, cy = (g.y0 + g.y1) / 2;
            g.cx = cx + vx - shake[0]; g.cy = cy + vy - shake[1];
            // An arrow at the edge points to a Kirby outside the picture. It goes when the Kirby comes into view.
            const hold = (v, a, b) => Math.min(b, Math.max(a, v)), arrow = ([x, y]) => (x < 16 || x > W - 16 || y < 16 || y > H - 16) && Math.abs(cx - hold(x, 20, W - 20)) < 10 && Math.abs(cy - hold(y, 22, H - 32)) < 16;
            g.kirby = kirbys.some(([x, y]) => (Math.abs(cx - x) < 28 && Math.abs(cy - y) < 28) || arrow([x, y]));
            g.inside = g.x1 > P.left && g.x0 < P.left + 240 && g.y1 > P.top && g.y0 < P.top + 160;
            g.whole = g.x0 >= P.left && g.x1 <= P.left + 240 && g.y0 >= P.top && g.y1 <= P.top + 160;
            g.middle = g.x0 >= EDGE && g.x1 <= W - EDGE && g.y0 >= EDGE && g.y1 <= H - EDGE;
            if (g.x1 <= 0 || g.x0 >= W || g.y1 <= 0 || g.y0 >= H) continue;
            // The display stands still in the picture. Its places: the upper left corner and the lowest lines.
            if ((g.y1 <= 26 && g.x0 < 90 && g.y0 >= 0 && !g.ours) || (g.y0 >= 216 && !g.ours)) continue;
            now.push(g);
        }
        if (still) { this.break(); return; }
        this.hidden(all, list, kirbys, P, room, vx, vy);
        // Who is who: first the same picture, then what stands nearest.
        const old = this.tracks, used = new Set();
        for (const pass of [0, 1]) {
            const pairs = [];
            for (const g of now) if (!g.t) for (const t of old) if (!used.has(t)) {
                const d = Math.hypot(t.g.cx - g.cx, t.g.cy - g.cy);
                if (pass ? d < 24 : d < 48 && t.g.hash === g.hash) pairs.push([d, g, t]);
            }
            for (const [, g, t] of pairs.sort((a, b) => a[0] - b[0])) if (!g.t && !used.has(t)) { g.t = t; used.add(t); }
        }
        const text = (g) => `room ${room} at ${Math.round(g.cx)},${Math.round(g.cy)}, picture ${vx},${vy}, ${this.what || ''}`;
        for (const g of now) {
            const r = this.of(g.hash);
            if (!g.kirby) this.seen[g.inside ? 0 : g.ours ? 2 : 1]++;
            if (g.whole && !g.kirby) {
                r.n++;
                for (const [type, x, y] of objects) if (Math.abs(g.cx - vx - x) < 14 && Math.abs(g.cy - vy - y) < 18) { r.types[type] = (r.types[type] || 0) + 1; break; }
            }
            if (!g.t) {
                if (!this.fresh && !g.kirby && g.middle) { if (g.inside) r.starts++; else if ((g.ours || g.y1 <= LOWEST) && this.contrast() >= DARK) this.ends.push([g.hash, 'appears', +g.ours, room, text(g)]); }
                g.t = this.track(g, text(g));
                continue;
            }
            const t = g.t, o = t.g, dx = g.cx - o.cx, dy = g.cy - o.cy, same = g.hash === o.hash, grown = same ? 0 : (Math.abs(g.x1 - g.x0 - o.x1 + o.x0) + Math.abs(g.y1 - g.y0 - o.y1 + o.y0)) / 2;
            const step = Math.max(Math.abs(dx), Math.abs(dy)) - grown, in2 = g.inside && o.inside;
            if (g.kirby) t.kirby = true;
            if (!same) this.pairs.add(o.hash * 4294967296 + g.hash);
            if (!t.kirby) {
                if (in2) r.step = Math.max(r.step, step);
                else if (!g.inside && step > 1 && (g.ours || !this.still(g, at, step))) this.steps.push([g.hash, step, +g.ours, room, text(g)]);
            }
            if (same && g.colour === o.colour && !dx && !dy && in2 === t.in) { t.still++; t.stillOurs += g.ours; } else { this.stood(t, room); t.still = t.stillOurs = 0; }
            if (same && in2 === t.in) { t.held++; t.heldOurs += g.ours; if (step > 0) t.slide = t.held; t.way = Math.max(t.way, Math.hypot(g.cx - t.from[0], g.cy - t.from[1])); } else { this.slid(t, room); t.held = t.heldOurs = t.slide = t.way = 0; t.from = [g.cx, g.cy]; }
            t.in = in2;
            t.g = g; t.text = text(g);
        }
        for (const t of old) if (!used.has(t)) {
            this.stood(t, room); this.slid(t, room);
            if (!t.kirby && t.g.middle) { if (t.g.inside) this.of(t.g.hash).ends++; else if ((t.g.ours || t.g.y1 <= LOWEST) && this.contrast() >= DARK) this.ends.push([t.g.hash, 'vanishes', +t.g.ours, room, t.text]); }
        }
        this.tracks = now.map((g) => g.t);
        this.fresh = false; this.places = at;
    }
    // Objects that are in the game and were drawn, and now are not.
    hidden(all, list, kirbys, P, room, vx, vy) {
        const last = this.objects;
        this.objects = new Map();
        for (const q of all) {
            const inside = q.x >= P.left + 8 && q.x < P.left + 232 && q.y >= P.top + 8 && q.y < P.top + 152;
            const was = last.get(q.o);
            if (was) this.objects.set(q.o, was); // also where it is not looked at
            if (q.x < 24 || q.x > W - 24 || q.y < 32 || q.y > LOWEST - 8 || q.health <= 0 || q.flags & DEFEATED || kirbys.some(([x, y]) => Math.abs(q.x - x) < 40 && Math.abs(q.y - y) < 40)) continue;
            const t = was && was.type === q.type ? was : { type: q.type, inside, drawn: 0, gone: 0 };
            if (t.inside !== inside) { t.inside = inside; t.gone = 0; t.entry = null; }
            if (list.some((g) => q.x >= g.x0 - 4 && q.x <= g.x1 + 4 && q.y >= g.y0 - 4 && q.y <= g.y1 + 4)) { t.drawn++; t.gone = 0; } else if (t.drawn > 2) t.gone++;
            this.objects.set(q.o, t);
            if (t.gone && inside) this.hides.set(q.type, Math.max(this.hides.get(q.type) || 0, t.gone));
            else if (t.gone > 8) {
                if (!t.entry || t.gone === 9) this.hid.push(t.entry = [q.type, 0, room, `room ${room} at ${q.x + vx},${q.y + vy}, picture ${vx},${vy}, ${this.what || ''}`]);
                t.entry[1] = t.gone;
            }
        }
    }
    track(g, text) { return { g, still: 0, stillOurs: 0, held: 0, heldOurs: 0, slide: 0, way: 0, from: [g.cx, g.cy], // way: the furthest from where the picture began; ...Ours: frames of them drawn by the wide view
            in: g.inside, kirby: g.kirby, text }; }
    stood(t, room) {
        if (t.kirby || !t.still) return;
        if (t.in) { const r = this.of(t.g.hash); r.still = Math.max(r.still, t.still); }
        else if (t.still > 20) this.runs.push([t.g.hash, 'frozen', t.still, 0, +(t.stillOurs * 2 > t.still), room, t.text]);
    }
    slid(t, room) {
        if (t.kirby || !t.slide) return;
        if (t.in) { const r = this.of(t.g.hash); r.slide = Math.max(r.slide, t.slide); }
        else if (t.slide > 8 && t.way > 6) this.runs.push([t.g.hash, 'slides', t.slide, Math.round(t.way), +(t.heldOurs * 2 > t.held), room, t.text]);
    }
    write(file, learn) {
        for (const t of this.tracks) { this.stood(t, this.room); this.slid(t, this.room); }
        const pairs = [...this.pairs].map((p) => [Math.floor(p / 4294967296), p % 4294967296]);
        fs.writeFileSync(file, JSON.stringify(learn ? { hides: [...this.hides], ref: [...this.ref], pairs, does: this.lists.filter((e) => e[1] === 'goes' && /original view/.test(e[3])).map((e) => [e[0], e[3]]) } : { hides: [...this.hides], hid: this.hid, frames: this.frames, seen: this.seen, ref: [...this.ref], pairs, runs: this.runs, steps: this.steps, ends: this.ends, lists: this.lists }));
    }
}

// Does the original do the same inside its own view?
async function witness(out, faults, part = 0, parts = 1) {
    const { Wide, doors } = require('./wide.js'), c = await Wide.open(1), watch = new Watch(c), way = new Map(), none = [0, 0, 0, 0], frame = () => c.frame(none, 0, 0);
    c.m._WideTestRule(0);
    for (const d of doors(c)) if (!way.has(d[0])) way.set(d[0], d);
    c.start(1, 0, 1);
    for (let i = 0; i < 60; i++) frame();
    const start = c.save(), begin = c.save();
    let now = -1, k = -1;
    for (const [room, x, y] of JSON.parse(fs.readFileSync(faults))) {
        if (room % parts !== part || !way.has(room)) continue;
        if (room !== now) {
            c.load(start);
            for (let t = 0; c.room() !== room && !c.m._NodeWarp(0, ...way.get(room)) && t < 600; t++) frame();
            for (let i = 0; i < 90; i++) frame();
            if (c.room() !== room || !c.m._WideTestIsRoom()) continue;
            c.save(begin);
            now = room;
        }
        const rw = c.u16(LEVEL + 0xBC), rh = c.u16(LEVEL + 0xBE);
        for (const [dx, dy, go] of [[-75, 0], [75, 0], [-20, -60], [-40, 0], [40, 0], [-105, -20], [105, -20], [0, 60], [-150, -20, 2.5], [150, -20, -2.5], [-150, -50, 1], [150, -50, -1]]) {
            c.load(begin);
            watch.break();
            const to = [Math.min(rw - 20, Math.max(20, x + dx)), Math.min(rh - 40, Math.max(20, y + dy))], home = [0x40, 0x44].map((o) => c.m.HEAP32[KIRBY + o >> 2] >> 8);
            const lead = Math.ceil(Math.max(Math.abs(to[0] - home[0]), Math.abs(to[1] - home[1])) / 4);
            for (let f = -lead; f < (go ? 300 / Math.abs(go) : 3000); f++) {
                const p = to.map((v, i) => v + (f < 0 ? (home[i] - v) * -f / lead : go && !i ? f * go : 0));
                c.m.HEAPU8[KIRBY + 0x100] = 6;
                for (const i of [0, 1]) c.m.HEAP32[KIRBY + 0x40 + i * 4 >> 2] = Math.round(Math.min(i ? rh - 40 : rw - 20, Math.max(20, p[i])) * 256);
                frame();
                if (c.room() !== room) break;
                watch.what = `next to ${x} ${y} frame ${f}`;
                watch.look();
            }
        }
    }
    watch.write(out, true);
}

const places = (size, step) => { const n = Math.max(1, Math.round((size - 80) / step)); return [...Array(n)].map((_, i) => Math.round(40 + (size - 80) * (i + 0.5) / n)); };

async function rooms(learn, out, part = 0, parts = 1, ...only) {
    const { Wide, doors } = require('./wide.js'), c = await Wide.open(1), watch = new Watch(c), way = new Map();
    const none = [0, 0, 0, 0], s32 = (a) => c.m.HEAP32[a >> 2], frame = () => c.frame(none, 0, 0);
    for (const d of doors(c)) if (!way.has(d[0])) way.set(d[0], d);
    c.start(1, 0, 1);
    for (let i = 0; i < 60; i++) frame();
    const start = c.save(), begin = c.save();
    let k = -1;
    for (const [room, d] of way) {
        if (only.length ? !only.includes(room) : ++k % parts !== part) continue;
        c.load(start);
        for (let t = 0; !c.m._NodeWarp(0, ...d) && t < 600; t++) frame();
        for (let i = 0; i < 90; i++) frame();
        if (c.room() !== room || !c.m._WideTestIsRoom()) continue;
        const rw = c.u16(LEVEL + 0xBC), rh = c.u16(LEVEL + 0xBE);
        c.save(begin);
        for (const y of learn ? places(rh, 120) : []) for (const x of places(rw, 200)) {
            c.load(begin);
            watch.break();
            const home = [s32(KIRBY + 0x40) >> 8, s32(KIRBY + 0x44) >> 8], lead = Math.ceil(Math.max(Math.abs(x - home[0]), Math.abs(y - home[1])) / 4);
            for (let f = -lead; f < 600; f++) {
                const p = f < 0 ? [x + (home[0] - x) * -f / lead, y + (home[1] - y) * -f / lead] : [x, y];
                c.m.HEAPU8[KIRBY + 0x100] = 6;
                for (const k of [0, 1]) c.m.HEAP32[KIRBY + 0x40 + k * 4 >> 2] = Math.round(p[k] * 256);
                frame();
                if (c.room() !== room) break;
                watch.what = `standing ${x} ${y} frame ${f}`;
                watch.look();
            }
        }
        for (const dir of learn ? [] : ['right', 'left', 'down', 'up', 'turns', 'stops']) {
            const side = dir !== 'down' && dir !== 'up', far = side ? rw - 40 : rh - 60, across = side ? rh : rw, step = side ? 200 : 300, back = dir === 'left' || dir === 'up';
            for (let lane = Math.min(step / 2, across / 2); lane < Math.max(across - 40, step / 2 + 1); lane += step) {
                const home = [s32(KIRBY + 0x40) >> 8, s32(KIRBY + 0x44) >> 8], from = side ? [back ? far : 24, lane] : [lane, back ? far : 24];
                const lead = Math.ceil(Math.max(Math.abs(from[0] - home[0]), Math.abs(from[1] - home[1])) / 4), way = Math.max(0, far - 24);
                if (way < 100 && dir !== 'right') continue; // nowhere to go
                const frames = dir === 'turns' ? 60 + 2 * way / SPEED : dir === 'stops' ? 60 + way / SPEED + Math.floor(way / 160) * 120 : 60 + way / SPEED;
                c.load(begin);
                watch.break();
                for (let f = -lead; f < Math.max(frames, 300); f++) {
                    c.m.HEAPU8[KIRBY + 0x100] = 6;
                    let p;
                    if (f < 0) p = [0, 1].map((k) => from[k] + (home[k] - from[k]) * -f / lead);
                    else {
                        let go = Math.max(0, f - 60) * SPEED;
                        if (dir === 'turns') go = Math.floor(go / 400) * 200 + Math.min(go % 400, 600 - go % 400);
                        if (dir === 'stops') { const n = 160 / SPEED + 120, t = Math.max(0, f - 60); go = Math.floor(t / n) * 160 + Math.min(t % n * SPEED, 160); } // 160 pixels, 2 seconds
                        const q = Math.min(far, 24 + go), r = back ? far + 24 - q : q;
                        p = side ? [r, lane] : [lane, r];
                    }
                    for (const k of [0, 1]) c.m.HEAP32[KIRBY + 0x40 + k * 4 >> 2] = Math.round(p[k] * 256);
                    frame();
                    if (c.room() !== room) break;
                    watch.what = `${dir} ${lane} frame ${f}`;
                    if (f >= 0) watch.look();
                }
            }
        }
    }
    watch.write(out, learn);
}

async function tour(out, name) {
    const { Wide } = require('./wide.js'), file = fs.readFileSync(name), c = await Wide.open(1), watch = new Watch(c);
    c.start(file.readUInt32LE(12), 0, file.readUInt32LE(8));
    for (let f = 0; f < file.readUInt32LE(4); f++) {
        const at = 16 + f * 172, k = [0, 1, 2, 3].map((i) => file.readUInt16LE(at + i * 2));
        for (let i = 0; i < 4; i++) if (file.readUInt16LE(at + 12 + i * 4) !== 0xffff) c.m._NodeWarp(i, file.readUInt16LE(at + 12 + i * 4), file[at + 14 + i * 4], file[at + 15 + i * 4]);
        for (let i = 0, a; i < 12 && (a = file.readUInt32LE(at + 76 + i * 8)); i++) {
            // With the wide rule other objects are at these places than when this was recorded.
            if (!process.env.ORIGINAL && (a >>> 0 < 0x02020000 || a >>> 24 === 3)) continue;
            c.m.HEAPU32[a >> 2] = file.readUInt32LE(at + 80 + i * 8);
            if (a === KIRBY + 0x40 || a === KIRBY + 0x44) watch.view = [Infinity, 0]; // Kirby is put elsewhere: a cut
        }
        c.frame(k, file[at + 8], 0);
        watch.what = `${path.basename(name)} frame ${f}`;
        watch.look();
    }
    watch.write(out);
}

// What the game does itself and has been looked at, object by object: it is in the game's list with the same place,
// speed and function, and the original does the same in its view.
const NAMED = {
    'frozen SPARKY 730': 'stands and only its animation runs, also with the original\'s rule', 'frozen STAR_PLATFORM 553': 'rests until somebody stands on it',
    'frozen GOLEM_1 614': 'waits', 'vanishes PRANK_FIRE 216': 'one flame turns into the next',
    'slides NODDY 554': 'two next to each other show the same picture', 'slides BANG_BANG 325': 'stands and counts down, only this test moves it when the picture shakes',
    'slides WADDLE_DOO 212': 'beaten, drifts for a fixed time', 'slides FLAMER 408': 'the same', 'slides SOARAR 525': 'glides on at its own speed',
    'slides HALEY 421': 'several of them, this test goes from one to the next with the same picture',
    'appears GOAL_GAME_BONUS 982': 'falls in right beside the display and counts as a part of it until then; wide_presents.js looks at all of them',
    'jumps 1UP': 'thrown in, next to the one before',
    'jumps COOKIN 204': 'trembles', 'jumps GLUNK_BULLET': 'a new shot next to the one before or the flash of it, each moves 6 pixels a frame', 'jumps HOT_HEAD': 'flames while it is defeated',
    'slides SHOOTY 220': 'its shots', 'slides SMALL_BUTTON 209': 'stands, only this test moves it when the picture shakes', 'slides BIG_CHEST 209': 'the same', 'slides BRONTO_BURT 503': 'dives',
    'slides SCARFY 534': 'falls', 'slides GOLEM_3 711': 'trembles before it strikes', 'slides other 421': 'a shot', 'slides SOARAR 136': 'its shots',
    'slides SWORD_KNIGHT 413': 'its leap ends', 'slides MOLEY_BARREL 516': 'rolls to a stop', 'goes BLOCKIN 211': 'breaks into pieces',
    'goes SCARFY_FALLING 222': 'bursts, in the same frame with the original\'s rule', 'slides other 142': 'the small stars that fall when a warp star takes off',
    'jumps LASER_BALL 220': 'two pictures next to each other, no object there moves 9 pixels in a frame',
};

function report(detail, ...files) {
    const ref = new Map(), up = new Map(), does = new Map(), left = new Map(), hides = new Map(), hid = []; // does: kinds that leave the game inside the original view too
    const place = (text) => { const m = /room (\d+) at (-?\d+),(-?\d+)/.exec(text); if (m) left.set([m[1], m[2] >> 5, m[3] >> 5].join(), m.slice(1, 4).map(Number)); };
    const find = (h) => { let r = h; while (up.has(r)) r = up.get(r); while (up.has(h)) { const n = up.get(h); up.set(h, r); h = n; } return r; };
    const all = { frames: 0, seen: [0, 0, 0], runs: [], steps: [], ends: [], lists: [] };
    for (const f of files) {
        const d = JSON.parse(fs.readFileSync(f));
        if (d.frames) {
            all.frames += d.frames;
            d.seen.forEach((n, i) => { all.seen[i] += n; });
            for (const k of ['runs', 'steps', 'ends', 'lists']) for (const e of d[k]) all[k].push(e);
        }
        for (const [type, n] of d.hides || []) hides.set(type, Math.max(hides.get(type) || 0, n));
        for (const e of d.hid || []) hid.push(e);
        for (const [type, text] of d.does || []) if (!does.has(type)) does.set(type, text);
        for (const [h, r] of d.ref) {
            const o = ref.get(h);
            if (!o) { ref.set(h, r); continue; }
            for (const k of ['n', 'starts', 'ends']) o[k] += r[k];
            for (const k of ['still', 'slide', 'step']) o[k] = Math.max(o[k], r[k]);
            for (const t in r.types) o.types[t] = (o.types[t] || 0) + r.types[t];
        }
        for (const [a, b] of d.pairs) { const x = find(a), y = find(b); if (x !== y) up.set(x, y); }
    }
    const names = new Map([...fs.readFileSync(path.resolve(__dirname, '../../../build/web/port-src/include/constants/object_types.h'), 'utf8').matchAll(/^#define\s+OBJ_(\w+)\s+(0x[0-9A-Fa-f]+)/gm)].map((m) => [Number(m[2]), m[1]]));
    // By object: the type that most often stands where the picture is.
    const kind = new Map(), typeOf = (h) => { const r = ref.get(h), best = Object.entries(r ? r.types : {}).sort((a, b) => b[1] - a[1])[0]; return best && best[1] > r.n / 2 ? +best[0] : -1; };
    const keyOf = (h) => { const t = typeOf(h); return t >= 0 ? 'type' + t : 'set' + find(h); };
    for (const [h, r] of ref) {
        const k = keyOf(h), o = kind.get(k) || { step: 0, starts: 0, ends: 0, pictures: 0 };
        o.step = Math.max(o.step, r.step); o.starts += r.starts; o.ends += r.ends; o.pictures += r.n > 0;
        kind.set(k, o);
    }
    const name = (h) => typeOf(h) < 0 ? 'other' : names.get(typeOf(h)) || 'type ' + typeOf(h);
    const total = {}, by = new Map(), roomsOf = new Map(), unknown = { game: 0, ours: 0 };
    const named = new Map(), known = (what, kind, room, n = 1) => { const k = [`${what} ${kind} ${room}`, `${what} ${kind}`].find((k) => NAMED[k]); if (k) named.set(k, (named.get(k) || 0) + n); return NAMED[k]; };
    const add = (what, ours, h, room, amount, text) => {
        if (!ours && known(what, name(h), room)) return;
        const who = ours ? 'ours' : 'game', t = total[what] = total[what] || { ours: 0, game: 0, oursFrames: 0, gameFrames: 0 }, k = `${what} ${who} ${name(h)}`, b = by.get(k) || { n: 0, worst: -1, text: '' };
        place(text);
        t[who]++; t[who + 'Frames'] += amount;
        b.n++; if (amount > b.worst) { b.worst = amount; b.text = text; }
        by.set(k, b);
        if (ours) { const r = roomsOf.get(room) || {}; r[what] = (r[what] || 0) + 1; roomsOf.set(room, r); }
    };
    for (const [h, what, n, way, ours, room, text] of all.runs) {
        const r = ref.get(h), o = kind.get(keyOf(h));
        if (!r || !r.n) { unknown[ours ? 'ours' : 'game']++; continue; }
        const lives = o.pictures > 1 || o.step > 0;
        if (what === 'frozen' ? lives && n > 1.5 * r.still : n > 1.5 * r.slide) add(what, ours, h, room, n, `${n} frames${way ? ', ' + way + ' pixels' : ''} (inside ${what === 'frozen' ? r.still : r.slide}), ${text}`);
    }
    for (const [h, step, ours, room, text] of all.steps) { const o = kind.get(keyOf(h)); if (o && o.pictures && step > o.step + 1.5) add('jumps', ours, h, room, step, `${step.toFixed(1)} pixels (inside ${o.step.toFixed(1)}), ${text}`); }
    for (const [h, what, ours, room, text] of all.ends) { const o = kind.get(keyOf(h)); if (o && !(what === 'appears' ? o.starts : o.ends)) add(what, ours, h, room, 1, text); }
    console.log(`${all.frames} frames; sprites seen inside the original view ${all.seen[0]}, outside drawn by the game ${all.seen[1]}, by the wide view ${all.seen[2]}`);
    let bad = 0;
    for (const what of ['frozen', 'jumps', 'slides', 'appears', 'vanishes']) {
        const t = total[what] || { ours: 0, game: 0, oursFrames: 0, gameFrames: 0 }, long = what === 'frozen' || what === 'slides';
        console.log(`  ${what.padEnd(9)} ${String(t.ours).padStart(7)}${long ? ` (${t.oursFrames} frames)` : ''}; by the game itself ${t.game}${long ? ` (${t.gameFrames} frames)` : ''}`);
        bad += t.ours + t.game;
        for (const [who, most] of [['ours', detail], ['game', detail]])
            for (const [k, b] of [...by].filter(([k]) => k.startsWith(`${what} ${who} `)).sort((a, b) => b[1].n - a[1].n).slice(0, most)) console.log(`      ${who === 'game' ? 'game: ' : ''}${b.n} ${k.split(' ').slice(2).join(' ')}: ${b.text}`);
    }
    const gone = hid.filter(([type, n, room]) => n > 1.5 * (hides.get(type) || 0) && !known('hidden', names.get(type), room));
    console.log(`  hidden    ${String(gone.length).padStart(7)}`);
    for (const e of gone) place(e[3]);
    for (const [type, n, , text] of gone.sort((a, b) => b[1] - a[1]).slice(0, detail)) console.log(`      ${names.get(type) || 'type ' + type}: ${n} frames (inside ${hides.get(type) || 0}), ${text}`);
    bad += gone.length;
    for (const what of ['comes', 'late', 'goes', 'ends', 'unseen']) {
        const kinds = new Map(), found = all.lists.filter((e) => e[1] === what), hits = found.filter((e) => what !== 'goes' || !(does.has(e[0]) || known(what, names.get(e[0]), e[2])));
        if (what === 'comes' || what === 'goes') hits.forEach((e) => place(e[3]));
        const same = found.filter((e) => what === 'goes' && does.has(e[0]));
        if (same.length) console.log(`  the original does it inside its view too: ${same.length} leave the game, ${[...new Set(same.map((e) => names.get(e[0]) || e[0]))].join(' ')}`);
        for (const [type, , , text] of hits) { const k = kinds.get(type) || [0, text]; k[0]++; kinds.set(type, k); }
        console.log(`  objects of the room inside the picture: ${what === 'late' ? 'created only where the original does, for want of tasks' : what === 'unseen' ? 'come or go together with a new picture, or in a black or white one' : what === 'ends' ? 'defeated or used up' : what === 'goes' ? 'leave the game' : 'come into the game'} ${hits.length}`);
        if (what === 'unseen') for (const how of ['comes with the cut', 'goes with the cut', 'comes in a', 'goes in a']) { const n = hits.filter((e) => e[3].startsWith(how)).length; if (n) console.log(`      ${n} ${how}${how.endsWith(' a') ? ' black or white picture' : ''}`); }
        if (what === 'comes' || what === 'goes') { bad += hits.length; for (const [type, [n, text]] of [...kinds].sort((a, b) => b[1][0] - a[1][0]).slice(0, detail)) console.log(`      ${n} ${names.get(type) || 'type ' + type}: ${text}`); }
    }
    console.log(`  pictures never seen inside: ${unknown.ours} runs by the wide view, ${unknown.game} by the game`);
    console.log('  rooms with something wrong:', roomsOf.size, [...roomsOf].map(([r, t]) => [r, Object.values(t).reduce((a, b) => a + b)]).sort((a, b) => b[1] - a[1]).slice(0, 12).map((v) => v.join(':')).join(' '));
    for (const r of [801, 101, 103, 106, 107, 108]) if (roomsOf.has(r)) console.log(`  room ${r}:`, JSON.stringify(roomsOf.get(r)));
    for (const [k, n] of named) console.log(`  known: ${n} ${k}: ${NAMED[k]}`);
    if (process.env.FAULTS) fs.writeFileSync(process.env.FAULTS, JSON.stringify([...left.values()].sort((a, b) => a[0] - b[0])));
    console.log(bad ? 'FAIL' : 'ok', 'alive');
    process.exitCode = bad ? 1 : 0;
}

if (mode === 'rooms' || mode === 'learn') rooms(mode === 'learn', args[0], ...args.slice(1).map(Number)).then(() => process.exit(0));
else if (mode === 'witness') witness(args[0], args[1], ...args.slice(2).map(Number)).then(() => process.exit(0));
else if (mode === 'tour') tour(...args).then(() => process.exit(0));
else report(Number(args[0]), ...args.slice(1));
