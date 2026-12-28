// A Laser Ball that waits outside of the original view hovers in the wide picture, see Hovering() in ppu_wide_game.c.
//   node wide_hover.js [OUT.png]    with a file: also sixteen pictures of it, 4 frames apart
// While it waits it goes 4 pixels up and down, never more than one pixel in a frame. When it begins to fly, that runs out: it
// never jumps, and in the original view it is where the game has it. The one that waits for a switch stands still, as it does in
// the original.
'use strict';
const fs = require('fs'), zlib = require('zlib');
const { Wide } = require('./wide.js');
const { room } = require('../../core/tests/wide_held.js');
const K = 0x02020EE0, L = 0x02023530, W = 400, H = 240, SCALE = 3, CUT = [120, 80];

class Look {
    static async open() {
        const s = new Look(), c = s.c = await Wide.open(1);
        c.start(1, 0, 1);
        for (let i = 0; i < 400; i++) c.frame([0, 0, 0, 0], 14, 1);
        s.info = c.m._malloc(32); s.plain = c.save();
        return s;
    }
    s32(a) { return this.c.u32(a) | 0; }
    go(r, x, y) {
        const { c } = this;
        c.load(this.plain);
        for (let i = 0; i < 300 && !c.m._NodeWarp(0, r, x >> 4, y >> 4); i++) c.frame([0, 0, 0, 0], 14, 1);
        for (let i = 0; i < 400 && (c.u16(K + 0x60) !== r || c.u16(L + 0x5F8) !== r); i++) c.frame([0, 0, 0, 0], 14, 1);
        for (let i = 0; i < 60; i++) this.frame(x, y, 1);
    }
    frame(x, y, flags = 0) {
        const { c } = this;
        c.m.HEAPU8[K + 0x100] = 6; c.m.HEAPU32[K + 0x40 >> 2] = x << 8; c.m.HEAPU32[K + 0x44 >> 2] = y << 8; c.m.HEAPU32[K + 0x50 >> 2] = 0;
        c.frame([0, 0, 0, 0], 14, flags);
    }
    find(t) {
        const { c } = this;
        for (let n = c.u32(L + 0x1F0), i = 0; n && i < 64; n = c.u32(n), i++) { const o = c.u32(n + 8) - 0x56; if (c.u8(o) === 1 && c.u32(o + 0xB0) === t.at) return o; }
        return 0;
    }
    // How far the wide picture has it from its place, where the game has it, and how far outside of the original view.
    at(o) {
        const m = this.c.m, list = m._WideTestDrawn(this.info), n = m.HEAP32[this.info >> 2], view = [m.HEAP32[this.info + 4 >> 2], m.HEAP32[this.info + 8 >> 2]];
        for (let i = 0; i < n; i++) {
            const e = list + i * 12 >> 2;
            if (m.HEAPU32[e] !== o + 0x10) continue;
            const x = this.s32(o + 0x40) >> 8, y = this.s32(o + 0x44) >> 8, cx = this.s32(L + 0xC) >> 8, cy = this.s32(L + 0x10) >> 8;
            const put = (k) => this.c.u16(o + 0x10 + k) << 16 >> 16; // on the screen, with everything that shakes it
            return { dx: m.HEAP32[e + 1] - put(16) - (cx - view[0]), dy: m.HEAP32[e + 2] - put(18) - (cy - view[1]), x, y, out: Math.max(cx - x, x - cx - 240, cy - y, y - cy - 160), left: m.HEAP32[e + 1], top: m.HEAP32[e + 2] };
        }
        return null;
    }
}
function png(rgb, w, h) {
    const rows = Buffer.alloc((w * 3 + 1) * h);
    for (let i = 0; i < h; i++) rgb.copy(rows, i * (w * 3 + 1) + 1, i * w * 3, (i + 1) * w * 3);
    const chunk = (type, data) => {
        const b = Buffer.alloc(data.length + 12);
        b.writeUInt32BE(data.length); b.write(type, 4, 'latin1'); data.copy(b, 8);
        b.writeUInt32BE(zlib.crc32(b.subarray(4, data.length + 8)) >>> 0, data.length + 8);
        return b;
    };
    const head = Buffer.alloc(13);
    head.writeUInt32BE(w); head.writeUInt32BE(h, 4); head[8] = 8; head[9] = 2;
    return Buffer.concat([Buffer.from('\x89PNG\r\n\x1a\n', 'latin1'), chunk('IHDR', head), chunk('IDAT', zlib.deflateSync(rows)), chunk('IEND', Buffer.alloc(0))]);
}

(async () => {
    const s = await Look.open(), { c } = s;
    let bad = 0;
    const say = (ok, text) => { console.log(ok ? 'ok' : 'FAIL', text); bad += !ok; };
    const ball = (r, x, y) => room(c, r).find((t) => t.type === 0x15 && t.x === x && t.y === y);
    for (const [r, x, y, side] of [[127, 592, 200, -1], [208, 392, 152, -1], [220, 840, 232, -1], [422, 120, 40, 1]]) {
        const t = ball(r, x, y), still = r === 422;
        let far = 185, was = null, seen = new Set(), aside = 0, inside = 0, frames = 0, leap = 0, begun = 0;
        s.go(r, x + side * far, y);
        for (let f = 0; f < 420; f++) {
            if (f >= 128 && far > 90) far -= 2; // Kirby comes nearer, and it begins to fly
            s.frame(x + side * far, y);
            const o = s.find(t), a = o && c.picture().reason === 'ok' && s.at(o);
            if (!a) { was = null; continue; }
            const off = a.dy;
            aside |= a.dx;
            if (f < 128) { seen.add(off); frames++; }
            if (was !== null) leap = Math.max(leap, Math.abs(off - was));
            if (a.out <= 0 && off) inside++;
            begun |= f >= 128 && a.x !== x;
            was = off;
        }
        const range = Math.max(...seen) - Math.min(...seen);
        say(frames === 128 && !inside && (still ? range === 0 && !seen.has(1) : range === 4 && begun && !aside && leap <= 1),
            `Laser Ball in room ${r}: ${still ? 'stands' : 'hovers'} over ${range} pixels, at most ${leap} in a frame${begun ? ', then flies' : ''}, ${inside} frames beside its place in the original view`);
    }
    if (process.argv[2]) {
        const t = ball(127, 592, 200), n = 16, cols = 8, [w, h] = CUT, tw = (cols * (w + 4) - 4) * SCALE, th = (Math.ceil(n / cols) * (h + 4) - 4) * SCALE, all = Buffer.alloc(tw * th * 3, 255);
        s.go(127, 592 - 185, 200);
        while (c.u32(0x0203AD40) & 63) s.frame(592 - 185, 200);
        for (let f = 0; f < n * 4; f++) {
            s.frame(592 - 185, 200);
            if (f % 4) continue;
            const p = c.picture(), rgb = c.rgb(p.pixels, W, H, p.stride), k = f / 4, a = s.at(s.find(t));
            const x0 = Math.min(W - w, Math.max(0, a.left - w / 2)), y0 = Math.min(H - h, Math.max(0, a.top - a.dy - h / 2));
            for (let v = 0; v < h * SCALE; v++) for (let u = 0; u < w * SCALE; u++) {
                const from = ((y0 + (v / SCALE | 0)) * W + x0 + (u / SCALE | 0)) * 3, to = (((k / cols | 0) * (h + 4) * SCALE + v) * tw + k % cols * (w + 4) * SCALE + u) * 3;
                if (v === h / 2 * SCALE && u % 12 < 6) all.fill(255, to, to + 3); else rgb.copy(all, to, from, from + 3); // the height at which the game has it
            }
        }
        fs.writeFileSync(process.argv[2], png(all, tw, th));
    }
    process.exit(bad ? 1 : 0);
})();
