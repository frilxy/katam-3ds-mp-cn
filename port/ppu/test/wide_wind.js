// The dust of the wind outside the original view, in all rooms that have some.
//   WIDE_BUILD=build/ppu/ahead node wide_wind.js
// Dust may only appear and disappear at the edges of the wide picture, at the ends of the wind, and in a strip
// outside the original view where the game starts its own. What starts there must have been on its way: across the
// wind it may be at another place, because that depends on random numbers. A second console goes back 8 frames after wrong
// buttons before every frame and has to show the same.
'use strict';
const { Wide, doors } = require('./wide.js');
const KIRBY = 0x02020EE0, LEVEL = 0x02023530, WIND = 0x90, DUST = 0x2C2, STRIP = 48, FAST = 14, BACK = 8;

(async () => {
    const pair = [await Wide.open(1), await Wide.open(1)], a = pair[0], way = new Map();
    const s16 = (c, p) => c.u16(p) << 16 >> 16, s32 = (c, p) => c.m.HEAP32[p >> 2];
    const all = (f) => pair.forEach(f), idle = (n) => { for (let i = 0; i < n; i++) all((c) => c.frame([0, 0, 0, 0], 0, 0)); };
    for (const d of doors(a)) if (!way.has(d[0])) way.set(d[0], d);
    all((c) => { c.start(1, 0, 1); c.info = c.m._malloc(32); });
    idle(60);
    all((c) => { c.first = c.save(); c.begin = c.save(); c.at0 = c.save(); });
    const picture = (c) => {
        const p = c.picture(), at = c.m._WideTestDrawn(c.info) >> 2, h = c.m.HEAP32, i0 = c.info >> 2, list = [];
        const view = [h[i0 + 1], h[i0 + 2]], end = [view[0] + p.width, view[1] + p.height];
        for (let i = 0; i < h[i0]; i++) {
            const s = h[at + i * 3] >>> 0;
            if (s && c.u16(s + 12) === DUST) list.push([h[at + i * 3 + 1] + view[0], h[at + i * 3 + 2] + view[1]]);
        }
        const real = list.length, n = c.m._AheadList(...view, ...end), size = c.m._AheadSize();
        for (let i = 0; i < n; i++) { const s = c.m._AheadAt(i); if (c.u16(s + 12) === DUST) list.push([s16(c, s + 16), s16(c, s + 18)]); }
        const bytes = n ? Buffer.from(c.m.HEAPU8.slice(c.m._AheadAt(0), c.m._AheadAt(0) + n * size)).toString('hex') : '';
        return { ok: p.reason === 'ok', view, end, cam: [s32(c, LEVEL + 12) >> 8, s32(c, LEVEL + 16) >> 8], list, ahead: list.length - real, bytes };
    };
    let bad = 0, frames = 0, seen = 0, most = 0, rooms = 0, different = 0, started = 0, prepared = 0;
    for (const [room, d] of way) {
        all((c) => { c.load(c.first); c.m._AheadMode(3); c.m._AheadForget(); });
        for (let t = 0; all((c) => { c.there = c.m._NodeWarp(0, ...d); }), !a.there && t < 600; t++) idle(1);
        idle(60);
        if (a.room() !== room) continue;
        const winds = [];
        for (let p = a.u32(a.u32(LEVEL + 0x1E4)); a.u8(p + 1); p += a.u8(p + 1)) if (a.u8(p + 12) === WIND) {
            const x = s16(a, p + 6) + s16(a, p + 0x1A), y = s16(a, p + 8) + s16(a, p + 0x1C);
            winds.push({ way: a.u8(p + 14), from: [x, y], to: [x + a.u16(p + 0x1E), y + a.u16(p + 0x20)] });
        }
        if (!winds.length) continue;
        rooms++;
        all((c) => c.save(c.begin));
        const width = a.u16(LEVEL + 0xBC), height = a.u16(LEVEL + 0xBE);
        const allowed = (q, now) => {
            if ([240, 160].every((n, k) => q[k] >= now.cam[k] - 16 && q[k] < now.cam[k] + n + 16)) return true; // the game's own
            for (const k of [0, 1]) if (q[k] < now.view[k] + FAST || q[k] >= now.end[k] - FAST) return true;
            return winds.some((w) => {
                const k = w.way === 1 || w.way > 2 ? 0 : 1, edge = [now.cam[0], now.cam[1] + 160, now.cam[0], now.cam[1], now.cam[0] + 240][w.way === 0 ? 1 : w.way === 1 ? 2 : w.way === 2 ? 3 : 4];
                const out = w.way === 0 || w.way > 2 ? q[k] - edge : edge - q[k];
                return Math.abs(q[k] - w.from[k]) < STRIP || Math.abs(q[k] - w.to[k]) < STRIP || (out > -FAST && out < STRIP);
            });
        };
        for (let y = 120; y < height; y += 200) for (let x = 130; x < width - 100; x += 300) {
            all((c) => { c.load(c.begin); c.m._AheadForget(); });
            let old = null;
            for (let f = 0; f < 150; f++) {
                if (!a.u8(KIRBY + 0x100) || a.u8(KIRBY + 0x100) > 6) break;
                all((c) => {
                    c.m.HEAPU8[KIRBY + 0x100] = 6;
                    c.m.HEAP32[KIRBY + 0x40 >> 2] = Math.min(width - 30, x + 2 * f) * 256;
                    c.m.HEAP32[KIRBY + 0x44 >> 2] = y * 256;
                });
                const b = pair[1];
                b.save(b.at0);
                for (let i = 0; i < BACK; i++) b.frame([[0x10, 0x20, 0x42][(f + i) % 3], 0, 0, 0], 0, 3);
                b.load(b.at0);
                // The host simulates the frames before again; here one is enough to see whether it is corrected.
                all((c) => c.frame([0, 0, 0, 0], 0, 0));
                if (a.room() !== room) break;
                const now = picture(a), other = picture(b);
                if (!now.ok) { old = null; continue; }
                frames++;
                if (now.bytes !== other.bytes) different++;
                seen += now.ahead;
                most = Math.max(most, now.ahead);
                const same = (q, l) => l.some((o) => Math.abs(q[0] - o[0]) <= FAST && Math.abs(q[1] - o[1]) <= FAST);
                if (old && f > 70) for (const [one, two] of [[now, old], [old, now]]) for (const q of one.list) if (!same(q, two.list) && !allowed(q, now)) {
                    if (bad++ < 5) console.log(one === now ? 'appears' : 'disappears', 'room', room, 'frame', f, 'at', q.join(), 'view', now.cam.join());
                }
                if (old && f > 70) for (const q of now.list) if (allowed(q, now) && !same(q, old.list)) for (const w of winds) {
                    const k = w.way === 1 || w.way > 2 ? 0 : 1, edge = w.way === 0 ? now.cam[1] + 160 : w.way > 2 ? now.cam[0] + 240 : now.cam[k];
                    const out = w.way === 0 || w.way > 2 ? q[k] - edge : edge - q[k];
                    if (out < 0 || out > 28 || Math.abs(q[k] - w.from[k]) < STRIP || Math.abs(q[k] - w.to[k]) < STRIP) continue;
                    started++;
                    prepared += old.list.some((o) => Math.abs(o[k] - q[k]) <= FAST);
                    break;
                }
                old = now;
            }
        }
    }
    console.log(bad || different || !seen || prepared < started * 0.95 ? 'FAIL' : 'ok', rooms, 'rooms with wind,', frames, 'frames,', prepared, 'of', started, 'starts prepared, outside the original', seen, 'pictures of dust, most at once', most, '- wrong', bad, '- different after going back', different);
    process.exit(bad || different || !seen || prepared < started * 0.95 ? 1 : 0);
})();
