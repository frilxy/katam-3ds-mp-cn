// A film as one picture: twelve pictures of the wide view, 10 frames apart, in rows of four, twice the size.
//   node wide_film.js OUT.png ROOM X Y [WAY]
// Kirby stands at X, Y for 30 frames, then goes WAY pixels sideways. The dashed line is the original view.
'use strict';
const fs = require('fs'), zlib = require('zlib');
const { Wide, doors } = require('./wide.js');
const KIRBY = 0x02020EE0, W = 400, H = 240, COLUMNS = 4, COUNT = 12, EVERY = 10, GAP = 8, SCALE = 2;
const [out, room, x, y, way = 0] = [process.argv[2], ...process.argv.slice(3).map(Number)];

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
    const c = await Wide.open(1), keys = [0, 0, 0, 0], d = doors(c).find((e) => e[0] === room);
    const put = (px, py) => { c.m.HEAPU8[KIRBY + 0x100] = 6; c.m.HEAP32[KIRBY + 0x40 >> 2] = Math.round(px * 256); c.m.HEAP32[KIRBY + 0x44 >> 2] = Math.round(py * 256); c.frame(keys, 0, 0); };
    c.start(1, 0, 1);
    for (let i = 0; i < 60; i++) c.frame(keys, 0, 0);
    for (let i = 0; c.room() !== room && !c.m._NodeWarp(0, ...d) && i < 600; i++) c.frame(keys, 0, 0);
    for (let i = 0; i < 90; i++) c.frame(keys, 0, 0);
    const home = [0x40, 0x44].map((o) => c.m.HEAP32[KIRBY + o >> 2] >> 8), lead = Math.ceil(Math.max(Math.abs(x - home[0]), Math.abs(y - home[1])) / 4);
    for (let f = lead; f > 0; f--) put(x + (home[0] - x) * f / lead, y + (home[1] - y) * f / lead);
    for (let i = 0; i < 60; i++) put(x, y);
    const rows = Math.ceil(COUNT / COLUMNS), tw = (COLUMNS * (W + GAP) - GAP) * SCALE, th = (rows * (H + GAP) - GAP) * SCALE, all = Buffer.alloc(tw * th * 3, 255);
    const frames = (COUNT - 1) * EVERY;
    for (let f = 0; f <= frames; f++) {
        put(x + way * Math.max(0, f - 30) / (frames - 30), y);
        if (f % EVERY) continue;
        const p = c.picture(), n = f / EVERY, ox = (n % COLUMNS) * (W + GAP), oy = Math.floor(n / COLUMNS) * (H + GAP);
        if (c.room() !== room || p.width !== W || p.height !== H) throw new Error(`frame ${f}: room ${c.room()}, ${p.reason} ${p.width}x${p.height}`);
        const rgb = c.rgb(p.pixels, W, H, p.stride);
        for (let v = 0; v < H; v++) for (let u = 0; u < W; u++) {
            const a = u - p.left, b = v - p.top, edge = a >= -1 && a <= 240 && b >= -1 && b <= 160 && (a === -1 || a === 240 || b === -1 || b === 160) && (u + v) % 8 < 4;
            for (let s = 0; s < SCALE * SCALE; s++) {
                const at = (((oy + v) * SCALE + (s >> 1)) * tw + (ox + u) * SCALE + (s & 1)) * 3;
                if (edge) all.fill(255, at, at + 3); else rgb.copy(all, at, (v * W + u) * 3, (v * W + u) * 3 + 3);
            }
        }
    }
    fs.writeFileSync(out, png(all, tw, th));
    process.exit(0);
})();
