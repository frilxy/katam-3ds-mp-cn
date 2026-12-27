// The dust of the wind in the wide picture, in all rooms that have some.
//   node wide_wind.js            ORIGINAL=1: by the original's rule, which must fail: no dust outside the original view
// Dust may only appear and disappear at the edges of the wide picture and at the ends of the wind, and there must be some
// outside the original view. A second console goes back 8 frames after wrong buttons before every frame and has to show the same.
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
        const cam = [s32(c, LEVEL + 12) >> 8, s32(c, LEVEL + 16) >> 8], ahead = list.filter((q) => q[0] < cam[0] || q[0] >= cam[0] + 240 || q[1] < cam[1] || q[1] >= cam[1] + 160).length;
        return { ok: p.reason === 'ok', view, end, list, ahead, bytes: list.map(String).sort().join(' ') };
    };
    let bad = 0, frames = 0, seen = 0, most = 0, rooms = 0, different = 0;
    for (const [room, d] of way) {
        all((c) => { c.load(c.first); });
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
            for (const k of [0, 1]) if (q[k] < now.view[k] + FAST || q[k] >= now.end[k] - FAST) return true;
            return winds.some((w) => {
                const k = w.way === 1 || w.way > 2 ? 0 : 1;
                return Math.abs(q[k] - w.from[k]) < STRIP || Math.abs(q[k] - w.to[k]) < STRIP;
            });
        };
        for (let y = 120; y < height; y += 200) for (let x = 130; x < width - 100; x += 300) {
            all((c) => { c.load(c.begin); });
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
                    if (bad++ < 5) console.log(one === now ? 'appears' : 'disappears', 'room', room, 'frame', f, 'at', q.join(), 'picture', now.view.join());
                }
                old = now;
            }
        }
    }
    console.log(bad || different || !seen ? 'FAIL' : 'ok', rooms, 'rooms with wind,', frames, 'frames, outside the original', seen, 'pictures of dust, most at once', most, '- wrong', bad, '- different after going back', different);
    process.exit(bad || different || !seen ? 1 : 0);
})();
