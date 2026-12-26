// Finds how the landscape behind the menu goes on above and beside the picture in the ROM, and writes
// source/ui/ui_sky.h. Each pixel gets a place in the same picture, chosen so that no join, no repetition and no
// mirror image can be seen (the search is that of the wide view, ../port/ppu/test/screens_fill.cc); the cloud that
// the picture's upper edge cuts off is drawn to its end. The table has numbers only: the picture stays in the ROM.
//   node ctr/tools/sky.js ROM [PICTURE.png]     about half a minute; works in tmp/sky and empties it
'use strict';
const fs = require('fs'), path = require('path'), zlib = require('zlib'), { execFileSync } = require('child_process');
const ROOT = path.join(__dirname, '../..'), DIR = path.join(ROOT, 'tmp/sky'), PPU = path.join(ROOT, 'port/ppu/test');
const { Paint } = require(path.join(PPU, 'screens_paint.js'));
const W = 400, H = 184, UP = 48, ART_W = 360, ART_H = 160, USED = 136; // UP rows above the picture, of which USED rows are seen
const rom = fs.readFileSync(process.argv[2]), r32 = (a) => rom.readUInt32LE(a - 0x08000000), r16 = (a) => rom.readUInt16LE(a - 0x08000000);

function lz(a) {
    a -= 0x08000000;
    const n = rom[a + 1] | rom[a + 2] << 8 | rom[a + 3] << 16, o = Buffer.alloc(n);
    for (let i = a + 4, k = 0; k < n;) for (let f = rom[i++], j = 7; j >= 0 && k < n; j--) {
        if (!(f >> j & 1)) { o[k++] = rom[i++]; continue; }
        const v = rom[i] << 8 | rom[i + 1]; i += 2;
        for (let l = (v >> 12) + 3, d = (v & 0xfff) + 1; l-- && k < n; k++) o[k] = o[k - d];
    }
    return o;
}
// The picture as colour numbers, as art_scene() reads it
const b = r32(0x08D64A24 + 4 * 0x1C), map = r32(b + 0x18), first = r16(b + 0x14), tiles = lz(r32(b + 8)), px = Buffer.alloc(ART_W * ART_H);
const pal = Array.from({ length: 256 }, (_, i) => i < 128 ? r16(r32(b + 0x10) + 2 * i) & 0x7fff : 0);
for (let y = 0; y < ART_H; y++) for (let x = 0; x < ART_W; x++) {
    const e = r16(map + 2 * ((y >> 3) * 45 + (x >> 3))), u = e & 0x400 ? 7 - (x & 7) : x & 7, v = e & 0x800 ? 7 - (y & 7) : y & 7;
    const c = tiles[(e & 0x3ff) * 32 + v * 4 + (u >> 1)] >> (u & 1) * 4 & 15;
    px[y * ART_W + x] = Math.max(0, (c ? c | e >> 12 << 4 : 0) - first);
}

// The search. The words are explained in screens_fill.cc.
const KEEP = 345; // columns; the last ones have a dark corner and a steep mountain
const job = `flips 1\nfold 40\nmany 40\nsegment 16\nextra 500\nrepeat 8\ncalm 0.02\nstrip 0 0\nseed 4\ncanvas ${W} ${H} 0 ${UP}\nfixed 0 ${UP} ${KEEP} ${USED}
source sky.src\nflat 5\nleast 110\ndy -50 6 0.3\nplain 100 0 220 2 5\nlevel 0 0 14 3 2\nlevel 0 14 60 6 4\nlevel 0 60 160 0 0\nborder 12\nnever 0 183 98 222 160\n`; // never: the tall tree
fs.mkdirSync(DIR, { recursive: true });
const file = (n) => path.join(DIR, n), head = Buffer.alloc(520);
head.writeInt32LE(ART_W, 0); head.writeInt32LE(ART_H, 4); pal.forEach((c, i) => head.writeUInt16LE(c, 8 + i * 2));
fs.writeFileSync(file('sky.src'), Buffer.concat([head, px, Buffer.from(Array.from({ length: ART_W * ART_H }, (_, i) => +(i < ART_W * (USED + 2))))]));
fs.writeFileSync(file('sky.job'), job);
execFileSync('clang++', ['-O2', '-std=c++17', path.join(PPU, 'screens_fill.cc'), '-o', file('fill')], { stdio: 'inherit' });
execFileSync(file('fill'), [file('sky.job'), file('sky.bin')], { stdio: 'inherit' });
const bin = fs.readFileSync(file('sky.bin')), label = Uint16Array.from({ length: W * H }, (_, i) => bin.readUInt16LE(i * 2));
const p = new Paint({ w: ART_W, h: ART_H, px, pal }, W, H, 0, UP, [0, UP, KEEP, USED], label, fs.readFileSync(file('sky.bin.txt'), 'utf8').trim().split('\n').map((l) => l.split(' ').map(Number)));
fs.rmSync(DIR, { recursive: true });

// Each row of the sky has one shade; near the upper right corner the picture's own is too dark.
const sum = (i) => p.pal[i][0] + p.pal[i][1] + p.pal[i][2], clear = (x) => 196 + (x + 280) % 28; // columns without clouds
p.hole(100, 24, 200, 100, false);
p.each((x, y) => {
    if (y < 0) { p.place(x, y, x - clear(x), y); return; }
    if (y >= 24 || x < 95) return;
    const d = sum(p.show(x, y)) - sum(p.art(clear(x), y));
    if ((d < 14 || y < 5) && (x >= 285 || d < 0)) p.place(x, y, x - clear(x), 0);
});
// The cloud at the upper left: [x, y, radius], the second list has its lit side.
const heap = (l, x, y) => Math.max(...l.map(([a, c, r]) => r - Math.hypot(x - a, y - c)));
const all = [[-7, 3, 11], [3, -2, 10], [14, -3, 11], [18, -10, 6], [27, -8, 11], [36, -10, 13.5], [47, -9, 11], [53, -13, 6], [59, -3, 12], [67, 1, 8.5], [71, 5, 8], [30, 2, 14], [50, 2, 14]];
const lit = [[-9, -5, 5.5], [1, -9, 6], [12, -11, 7], [19, -13, 5], [27, -15, 6.5], [37, -17, 9], [48, -13, 9], [55, -15, 6], [61, -6, 11], [70, -2, 9], [40, -2, 8], [52, 0, 12], [74, 3, 8], [33, 3, 3.5]];
const white = [255, 255, 255], pale = [222, 247, 255];
p.cloud(all, (d, x, y) => { const t = Math.min(1, Math.max(0, (heap(lit, x + 0.5, y + 0.5) + 2.5) / 5)); return pale.map((v, i) => v + (white[i] - v) * t); }, 1.9, (x, y) => y < 0);
p.hole(0, 0, 1, 1, false); // from here on every pixel has its place
p.put(0, 0, [0, 0, 0, UP, 0]);
p.pack();

// ---- The table ----
const run = [], piece = p.piece.map(([, flip, dx, dy, edge]) => {
    if (edge && edge !== 254) throw new Error('a kind of piece that art_scene() does not know');
    return edge ? `{2,${dx},0}` : `{${flip},${dx},${dy}}`;
}), cell = p.label;
cell[UP * W] = cell[UP * W + 1];
for (let i = 0; i < W * H;) {
    let up = 0, on = 1;
    while (i >= W && i + up < W * H && up < 0x7fff && cell[i + up] === cell[i + up - W]) up++;
    while (i + on < W * H && on < 32 && cell[i + on] === cell[i]) on++;
    if (up >= on) { run.push(0x8000 | up); i += up; } else { run.push(cell[i] << 5 | on - 1); i += on; }
}
if (piece.length > 1024) throw new Error('too many pieces');
const rows = (a, n) => { const o = []; for (let i = 0; i < a.length; i += n) o.push('    ' + a.slice(i, i + n).join(',') + ','); return o.join('\n'); };
fs.writeFileSync(path.join(__dirname, '../source/ui/ui_sky.h'), `// Made by tools/sky.js: where each pixel of the landscape behind the menu comes from. Do not edit.
#pragma once
#include <stdint.h>
enum { SKY_W = ${W}, SKY_H = ${H}, SKY_UP = ${UP} }; // the picture in the ROM begins SKY_UP rows below the upper edge
// {how, dx, dy}: pixel x, y shows x - dx, y - dy of the picture in the ROM; how 1: of its mirror image; 2: colour dx
static const int16_t sky_piece[][3] = {
${rows(piece, 14)}
};
// Row by row: 0x8000 + n: n pixels with the same piece as above them; otherwise piece * 32 + n - 1
static const uint16_t sky_run[] = {
${rows(run, 26)}
};
`);
console.log(piece.length, 'pieces,', run.length, 'runs,', piece.length * 6 + run.length * 2, 'bytes');

if (process.argv[3]) {
    const K = 3, raw = Buffer.alloc((W * K * 3 + 1) * H * K), chunk = (t, d) => { const n = Buffer.alloc(4), c = Buffer.alloc(4), all = Buffer.concat([Buffer.from(t), d]); n.writeUInt32BE(d.length); c.writeUInt32BE(zlib.crc32(all) >>> 0); return Buffer.concat([n, all, c]); };
    for (let y = 0; y < H * K; y++) for (let x = 0; x < W * K; x++) { const c = pal[p.show(x / K | 0, (y / K | 0) - UP)]; for (let i = 0; i < 3; i++) { const v = c >> i * 5 & 31; raw[y * (W * K * 3 + 1) + 1 + x * 3 + i] = v << 3 | v >> 2; } }
    const size = Buffer.alloc(13); size.writeUInt32BE(W * K, 0); size.writeUInt32BE(H * K, 4); size[8] = 8; size[9] = 2;
    fs.writeFileSync(process.argv[3], Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', size), chunk('IDAT', zlib.deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]));
}
