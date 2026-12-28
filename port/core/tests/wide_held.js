// What waits outside of the original view, see PortHere, PortBegin and PortWaits in ../wide_lists.inc.
//   node wide_held.js [part ...]     hit, begun, blast; without one: all
//   hit     a Laser Ball, a Prank and a Snooter beside food are shot where only the wide picture shows them: they are hurt, fly
//           away and die as inside the original view
//   begun   who has begun to fall, to come down or to fly in, while Kirby runs away, never stands still in the air in sight
//   blast   a Bomber hurts the Kirbys around him outside of the original view at the same distances as inside
// Two consoles play the same; their hashes have to be equal, also after 8 frames that are taken back and played again.
'use strict';
const { Core, fn, offline, tasks } = require('./core.js');
const K = 0x02020EE0, KN = 0x1A8, L = 0x02023530, LN = 0x668, PROPS = 0x089331ac, LISTS = 0x08d637ac;
const LASER = 13, SWALLOWED = 0x16;
const HURT = ['sub_0809B6A8', 'sub_0809B93C', 'sub_0809BBB0', 'sub_0809BEF8', 'sub_0809C180'];
const NAMES = { 7: 'Snooter', 0x15: 'Laser Ball', 0x22: 'Foley', 0x28: 'Bomber', 0x2f: 'Bang-Bang', 0x33: 'Prank', 0x34: 'Mirra', 0x35: 'Shotzo' };

class Pair {
    static async open(mask = 3) {
        const p = new Pair();
        p.c = [];
        for (const slot of mask ? [0, 1] : [0]) { const c = await Core.open(); if (mask) c.start(mask, slot, 1); p.c.push(c); }
        p.cpu = 15 & ~(mask || 1); p.pokes = []; p.past = []; p.bad = 0; p.frames = 0;
        for (let i = 0, k = offline(1); i < (mask ? 400 : 6000); i++) p.frame(mask ? [0] : i < 1500 ? k() : [i % 40 < 4 ? 1 : 0]); // alone: through the title
        p.first = p.c[0]; p.plain = p.c.map((c) => c.save());
        return p;
    }
    reset() { this.c.forEach((c, i) => c.load(this.plain[i])); this.past = []; this.pokes = []; this.taken = null; }
    s16(a) { return this.c[0].u16(a) << 16 >> 16; }
    s32(a) { return this.c[0].u32(a) | 0; }
    put(size, a, v) { this.pokes.push([size, a, v]); }
    one(c, step) {
        for (const [size, a, v] of step.pokes) if (size === 1) c.m.HEAPU8[a] = v; else if (size === 2) c.m.HEAPU16[a >> 1] = v; else c.m.HEAPU32[a >> 2] = v;
        c.frame(step.keys, this.cpu);
    }
    frame(keys) {
        const step = { pokes: this.pokes, keys }, [a, b] = this.c;
        if (b && this.frames % 16 === 0) { this.taken = a.save(this.taken); this.past = []; }
        this.pokes = []; this.past.push(step); this.frames++;
        for (const c of this.c) this.one(c, step);
        if (!b || !this.checks) return;
        if (a.hash().total !== b.hash().total) this.bad++;
        if (this.past.length === 8 && this.taken) {
            const now = a.hash().total;
            a.load(this.taken);
            for (const s of this.past) this.one(a, s);
            if (a.hash().total !== now) this.bad++;
        }
    }
    warp(p, room, x, y) {
        const c = this.c[0];
        this.past = []; this.taken = null; this.checks = false;
        for (let i = 0; i < 300; i++) { let ok; for (const d of this.c) ok = d.m._NodeWarp(p, room, x >> 4, y >> 4); this.frame([0]); if (ok) break; }
        for (let i = 0; i < 400 && (c.u16(K + p * KN + 0x60) !== room || c.u16(L + p * LN + 0x5F8) !== room); i++) this.frame([0]);
        if (c.u16(K + p * KN + 0x60) !== room) throw new Error(`Kirby ${p + 1} did not get into room ${room}`);
        this.checks = true; this.frames = 0;
    }
    hold(p, x, y, hp = 6) {
        const k = K + p * KN;
        this.put(4, k + 0x40, x << 8); this.put(4, k + 0x44, y << 8); this.put(4, k + 0x50, 0);
        if (hp) this.put(1, k + 0x100, hp);
    }
    ability(p, a) {
        const k = K + p * KN;
        let gain = 0;
        for (let i = 1; i < 6000 && !gain; i++) if (fn(i) === 'sub_0805C618') gain = i;
        this.put(1, k + 0xDD, a); this.put(2, k + 0xD4, 0); this.put(1, k + 0xD6, SWALLOWED); this.put(1, k + 0xD7, 0); this.put(4, k + 0x78, gain);
        for (let i = 0; i < 200; i++) this.frame([0]);
        if (this.c[0].u8(k + 0x103) !== a) throw new Error('the ability was not given');
    }
    find(t) {
        const c = this.c[0];
        for (let n = c.u32(L + 0x1F0), i = 0; n && i < 64; n = c.u32(n), i++) {
            const o = c.u32(n + 8) - 0x56, at = c.u32(o + 0xB0);
            if (c.u8(o) === 1 && at === t.at) return o;
        }
        return 0;
    }
    shot() { // a thing of Kirby 1's that hurts
        const c = this.c[0], hurts = ({ p, size }) => size >= 0x78 && c.u8(p) === 2 && c.u32(p + 0x70) >>> 0 === K && c.u8(p + 0x3A) && !(c.u32(p + 8) & 0x241200);
        return (tasks(c).find(hurts) || { p: 0 }).p;
    }
    out(o) { // pixels outside of Kirby 1's original view
        const x = this.s32(o + 0x40) >> 8, y = this.s32(o + 0x44) >> 8, vx = this.s32(L + 0xC) >> 8, vy = this.s32(L + 0x10) >> 8;
        return Math.max(vx - x, x - vx - 240, vy - y, y - vy - 160);
    }
}
function room(c, r) {
    const p = PROPS + r * 0x28, list = [];
    for (let t = c.u32(c.u32(LISTS + 4 * c.u16(p + 0x20)) >>> 0) >>> 0, n = 0; c.u8(t + 1) && n < 200; t += c.u8(t + 1), n++)
        list.push({ at: t, x: c.u16(t + 6) << 16 >> 16, y: c.u16(t + 8) << 16 >> 16, type: c.u8(t + 12) });
    return list;
}
const thing = (p, r, type, x, y) => room(p.first, r).find((t) => t.type === type && t.x === x && t.y === y) || (() => { throw new Error(`room ${r} has no ${NAMES[type]} at ${x},${y}`); })();
const say = (ok, text) => { console.log(ok ? 'ok' : 'FAIL', text); return ok ? 0 : 1; };
module.exports = { Pair, room, thing, K, KN, L, LN, NAMES };

const PARTS = {};
PARTS.hit = async () => {
    const p = await Pair.open();
    let bad = 0;
    p.warp(0, 101, 128, 128); p.ability(0, LASER);
    const ready = p.c.map((c) => c.save());
    for (const [type, r, x, y, side] of [[0x15, 127, 592, 200, -1], [0x15, 208, 392, 152, -1], [0x33, 216, 304, 72, -1], [0x33, 222, 1064, 104, -1], [7, 140, 432, 136, -1]])
        for (const far of [type === 0x33 ? 60 : 100, 185]) {
            const t = thing(p, r, type, x, y);
            p.c.forEach((c, i) => c.load(ready[i])); p.bad = 0; p.taken = null;
            const px = t.x + side * far, py = t.y;
            p.warp(0, r, px, py);
            let o = 0, hp = 0, hit = -1, held = 0, gone = -1, moved = 0, from = 0, hurt = 0, f = 0;
            for (; f < 900 && gone < 0 && (hit < 0 || f - hit < 120); f++) {
                p.hold(0, px, py);
                p.put(4, K + 8, side < 0 ? p.c[0].u32(K + 8) & ~1 : p.c[0].u32(K + 8) | 1);
                const shot = o && hit < 0 && p.shot();
                if (shot) for (const a of [0x40, 0x44]) p.put(4, shot + a, p.s32(o + a)); // no wall in between
                p.frame([hit < 0 && f % 60 > 8 && f % 60 < 12 ? 2 : 0]);
                const e = p.find(t);
                if (!e) { if (o) gone = f; continue; }
                o = e;
                if (hit < 0) { const h = p.s16(e + 0x80); if (hp && h < hp && !(p.c[0].u32(e + 8) & 0x1000)) { hit = f; held = p.out(e); from = p.s32(e + 0x40); } hp = h; }
                else { hurt |= HURT.includes(fn(p.c[0].u32(e + 0x78))); moved = Math.max(moved, Math.abs(p.s32(e + 0x40) - from) >> 8); }
            }
            const dies = hp <= 0;
            bad += say(hit >= 0 && hurt && (dies ? gone > 0 && gone - hit < 90 : moved > 4 || gone > 0) && !p.bad,
                `${NAMES[type]} in room ${r}, ${hit < 0 ? 'never hit' : `hit ${held} pixels ${held > 0 ? 'outside' : 'inside'}, health ${hp}, ${hurt ? 'hurt' : 'NOT hurt'}, moved ${moved}, ${gone < 0 ? 'still there' : `gone after ${gone - hit} frames`}`}${p.bad ? `, ${p.bad} DIFFERENT HASHES` : ''}`);
        }
    return bad;
};

// [type, room, x, y, where Kirby stands from it, pixels, has begun]. Kirby runs away at 3 pixels a frame until it is 65 pixels
// outside of the original view and in sight.
const BEGUN = [
    [0x28, 407, 368, 192, 80, (c, o) => c.u8(o + 0x83) >= 1], [0x28, 407, 640, 288, -80, (c, o) => c.u8(o + 0x83) >= 2],
    [0x28, 325, 120, 144, 90, (c, o) => c.u8(o + 0x83) >= 1],
    [0, 132, 416, 144, -100, () => 1], [0, 720, 1752, 72, -100, () => 1], [0x35, 720, 856, 40, -100, () => 1], [0x35, 543, 328, 56, -100, () => 1],
    [0x22, 827, 576, 16, -100, () => 1],
    [0x2f, 325, 320, 200, 100, (c, o) => c.u8(o + 0x83) >= 2], [0x2f, 421, 1280, 120, -100, (c, o) => c.u8(o + 0x83) >= 2],
    [0x15, 127, 592, 200, -100, () => 1], [0x15, 220, 840, 232, -100, () => 1], [0x33, 133, 256, 296, 80, () => 1], [0x33, 222, 1064, 104, -80, () => 1],
];
PARTS.begun = async () => {
    const p = await Pair.open(), c = p.first;
    let bad = 0;
    for (const [type, r, x, y, from, begun] of BEGUN) {
        const t = room(c, r).find((s) => s.x === x && s.y === y);
        p.reset(); p.bad = 0;
        let px = x + from, on = 0, still = 0, most = 0, was = '', gone = 0, floor = 0, last = '';
        p.warp(0, r, px, y);
        for (let f = 0; f < 900 && !gone; f++) {
            const o = p.find(t);
            if (o && !on && f > 20 && begun(c, o)) on = f;
            if (on && o && p.out(o) < 65) px += 3 * Math.sign(from);
            p.hold(0, px, y); p.frame([0]);
            const e = p.find(t);
            if (!e) { gone = o && f; continue; }
            const now = (type === 0 || type === 0x35 ? '' : c.u32(e + 0x40) + ',') + c.u32(e + 0x44), out = p.out(e); // on a parasol he swings also while he waits
            floor = c.u8(e + 0x62) & 4;
            still = on && out > 48 && out < 80 && !c.u8(e + 0x62) && now === was ? still + 1 : 0;
            if (still > most) { most = still; last = `picture ${c.u8(e + 0x83)}, ${out} pixels outside`; }
            was = now;
        }
        bad += say(on && most < 60 && !p.bad, `${NAMES[type] || 'Waddle Dee'} in room ${r}, ${x},${y}: ${!on ? 'never begun' : `at most ${most} frames still in the air${most ? ', ' + last : ''}, ${gone ? `gone ${gone - on} frames after the beginning` : floor ? 'on the ground' : 'still there'}`}${p.bad ? `, ${p.bad} DIFFERENT HASHES` : ''}`);
    }
    return bad;
};

// The Bomber of room 407 falls and lights his fuse. Then the others are put around him, for 40 frames. Kirby 1 alone in single
// player is the original's rule.
PARTS.blast = async () => {
    const offsets = [], took = {};
    for (const x of [-80, -70, -60, -30, 30, 60, 70, 80]) for (const y of [-90, -70, -20, 30, 60]) offsets.push([x, y]);
    let bad = 0, where = {};
    for (const [name, mask, far] of [['original', 0, 80], ['inside', 3, 80], ['outside', 3, 200]]) {
        const p = await Pair.open(mask), c = p.first, r = 407, t = thing(p, r, 0x28, 368, 192), some = mask ? [1, 2, 3] : [0];
        let px = t.x + 80, o = 0;
        p.warp(0, r, px, t.y);
        if (mask) for (const s of some) p.warp(s, r, px, t.y);
        for (let f = 0; f < 600 && !(o && c.u8(o + 0x83) === 3); f++) {
            if (o && c.u8(o + 0x83) >= 1) px = Math.min(t.x + far, px + 3);
            for (const s of [0, ...some]) p.hold(s, s ? t.x + 80 : px, t.y);
            p.frame([0]); o = p.find(t);
        }
        if (!o || c.u8(o + 0x83) !== 3) { bad += say(false, `${name}: the Bomber did not light his fuse${o ? ', picture ' + c.u8(o + 0x83) : ''}`); continue; }
        const bx = p.s32(o + 0x40) >> 8, by = p.s32(o + 0x44) >> 8, start = p.c.map((d) => d.save());
        where[name] = p.out(o); took[name] = [];
        for (let i = 0; i < offsets.length; i += some.length) {
            const put = offsets.slice(i, i + some.length), lost = put.map(() => 0);
            p.c.forEach((d, n) => d.load(start[n])); p.past = []; p.taken = null; p.frames = 0;
            for (let f = 0; f < 40; f++) {
                if (mask) p.hold(0, px, t.y);
                put.forEach(([x, y], n) => p.hold(some[n], bx + x, by + y, f ? 0 : 6));
                p.frame([0]);
                put.forEach((q, n) => { lost[n] = Math.max(lost[n], 6 - c.u8(K + some[n] * KN + 0x100)); });
            }
            took[name].push(...lost);
        }
        if (p.bad) bad += say(false, `${name}: ${p.bad} different hashes`);
    }
    const hurt = (took.original || []).filter((n) => n).length;
    for (const name of ['inside', 'outside']) {
        const other = took[name] && took.original ? offsets.filter((o, i) => took[name][i] !== took.original[i]) : [[0, 0]];
        bad += say(!other.length && hurt > 5 && hurt < offsets.length && (where[name] > 48) === (name === 'outside'),
            `Bomber ${where[name]} pixels ${where[name] > 0 ? 'outside' : 'inside'}: ${hurt} of ${offsets.length} places hurt as in the original${other.length ? ', other at ' + other.map((o) => `${o}: ${took[name] && took[name][offsets.indexOf(o)]}`).join('; ') : ''}`);
    }
    return bad;
};

if (require.main === module) (async () => {
    let bad = 0;
    const parts = process.argv.slice(2);
    for (const name of parts.length ? parts : Object.keys(PARTS)) bad += await PARTS[name]();
    process.exit(bad ? 1 : 0);
})();
