// The rooms of the game straight from the ROM, for around_table.js: maps, tiles, colours and what is solid.
'use strict';
const fs = require('fs'), path = require('path'), zlib = require('zlib');
const ROOT = path.resolve(__dirname, '../../..');
const rom = fs.readFileSync(process.env.KATAM_ROM || path.join(ROOT, 'third_party/katam/baserom.gba'));
const PROPS = 0x089331AC, INFO = 0x08D6499C, PALS = 0x08D63288, MAPS = 0x08D64520, KINDS = 0x08D63330, LAYERS = 0x08D63C28, ATTR = 0x082D88B8;
const u8 = (a) => rom[a - 0x08000000], u16 = (a) => rom.readUInt16LE(a - 0x08000000), u32 = (a) => rom.readUInt32LE(a - 0x08000000);
const inRom = (a) => a >= 0x08000000 && a < 0x08000000 + rom.length;

function lz77(a) {
    const size = u32(a) >>> 8, out = Buffer.alloc(size);
    let p = a - 0x08000000 + 4, o = 0;
    if (u8(a) !== 0x10) throw new Error('not LZ77 at ' + a.toString(16));
    while (o < size) for (let f = rom[p++], i = 0; i < 8 && o < size; i++, f <<= 1) {
        if (f & 0x80) {
            const v = rom[p++] << 8 | rom[p++];
            for (let n = (v >> 12) + 3, from = o - (v & 0xFFF) - 1; n-- && o < size;) out[o++] = out[from++];
        } else out[o++] = rom[p++];
    }
    return out;
}
function rle(a) {
    const size = u32(a) >>> 8, out = Buffer.alloc(size);
    let p = a - 0x08000000 + 4, o = 0;
    if (u8(a) !== 0x30) throw new Error('not RLE at ' + a.toString(16));
    while (o < size) {
        const f = rom[p++];
        if (f & 0x80) { out.fill(rom[p++], o, o + (f & 0x7F) + 3); o += (f & 0x7F) + 3; }
        else for (let n = (f & 0x7F) + 1; n--;) out[o++] = rom[p++];
    }
    return out;
}
const kept = new Map(), once = (key, make) => { if (!kept.has(key)) kept.set(key, make()); return kept.get(key); };

function room(id) {
    return once('room' + id, () => {
        const p = PROPS + id * 0x28, r = { id };
        r.flags = u16(p + 0x12); r.tileset = u16(p + 0x14); r.palette = u16(p + 0x16); r.map = u16(p + 0x18); r.kinds = u16(p + 0x1A);
        r.front = u16(p + 0x1C); r.back = u16(p + 0x1E); r.objects = u16(p + 0x20); r.layer = u16(p + 0x22);
        const info = u32(INFO + r.tileset * 4), pal = u32(PALS + r.palette * 4), map = u32(MAPS + r.map * 4), kind = u32(KINDS + r.kinds * 4);
        r.tilesAt = u32(info); r.palAt = u32(pal);
        r.w = u16(map); r.h = u16(map + 2); r.mapAt = u32(map + 0x18);
        r.bw = r.w >> 1; r.bh = r.h >> 1;
        r.raw = lz77(r.mapAt); r.cells = new Uint16Array(r.raw.buffer, r.raw.byteOffset, r.raw.length >> 1);
        r.kind = rle(u32(kind));
        r.over = rle(u32(u32(LAYERS + r.layer * 4) + 0x10));
        r.pixels = once('tiles' + r.tilesAt, () => lz77(r.tilesAt));
        r.colours = Array.from({ length: 256 }, (x, i) => u16(r.palAt + i * 2) & 0x7FFF);
        return r;
    });
}
// The blocks of a room that can go (stars, metal, bombs, ...), with the four tiles that the game puts there then
// (sub_08001408). [{x, y, kind, tiles}], in blocks.
function under(r) {
    const out = [];
    let a = u32(u32(KINDS + r.kinds * 4) + 4);
    if (!inRom(a)) return out;
    for (let size; (size = u16(a + 4)) && out.length < 4000; a += size) {
        const x = u8(a + 2), y = u8(a + 3), kind = u8(a + 1);
        if (u8(a) === 1 && size === 18 && r.kind[y * r.bw + x] === kind) out.push({ x, y, kind, tiles: [0, 1, 2, 3].map((i) => u16(a + 8 + i * 2)) });
    }
    return out;
}
const attr = (kind) => u32(ATTR + kind * 4);
// One colour: -1 where the tile is empty.
function pixel(r, cell, x, y) {
    if (cell & 0x400) x ^= 7;
    if (cell & 0x800) y ^= 7;
    const v = r.pixels[(cell & 0x3FF) * 32 + y * 4 + (x >> 1)] >> (x & 1) * 4 & 15;
    return v ? r.colours[(cell >> 12) * 16 + v] : -1;
}
// ---- pictures
class Picture {
    constructor(w, h, c = 0x5AAAC8) { this.w = w; this.h = h; this.d = Buffer.alloc(w * h * 3); for (let i = 0; i < w * h; i++) this.d.writeUIntBE(c, i * 3, 3); }
    set(x, y, c) { if (x >= 0 && y >= 0 && x < this.w && y < this.h) this.d.writeUIntBE(c, (y * this.w + x) * 3, 3); }
    rect(x, y, w, h, c) { for (let i = 0; i < w; i++) this.set(x + i, y, c), this.set(x + i, y + h - 1, c); for (let i = 0; i < h; i++) this.set(x, y + i, c), this.set(x + w - 1, y + i, c); }
    cell(r, cell, x, y) { for (let j = 0; j < 8; j++) for (let i = 0; i < 8; i++) { const c = pixel(r, cell, i, j); if (c >= 0) this.set(x + i, y + j, rgb(c)); } }
    text(x, y, s, c = 0xFFFFFF) { for (const ch of String(s)) { const g = FONT[ch] || 0; for (let i = 0; i < 15; i++) if (g >> 14 - i & 1) this.set(x + i % 3, y + (i / 3 | 0), c); x += 4; } }
    paste(p, x, y, s = 1) { for (let j = 0; j < p.h * s; j++) for (let i = 0; i < p.w * s; i++) this.set(x + i, y + j, p.d.readUIntBE(((j / s | 0) * p.w + (i / s | 0)) * 3, 3)); }
    write(file) {
        const raw = Buffer.alloc((this.w * 3 + 1) * this.h), out = [Buffer.from('89504e470d0a1a0a', 'hex')];
        for (let y = 0; y < this.h; y++) this.d.copy(raw, y * (this.w * 3 + 1) + 1, y * this.w * 3, (y + 1) * this.w * 3);
        const part = (t, b) => { const l = Buffer.alloc(4), c = Buffer.alloc(4), d = Buffer.concat([Buffer.from(t), b]); l.writeUInt32BE(b.length); c.writeUInt32BE(zlib.crc32(d)); out.push(l, d, c); };
        const head = Buffer.alloc(13); head.writeUInt32BE(this.w, 0); head.writeUInt32BE(this.h, 4); head[8] = 8; head[9] = 2;
        part('IHDR', head); part('IDAT', zlib.deflateSync(raw)); part('IEND', Buffer.alloc(0));
        fs.writeFileSync(file, Buffer.concat(out));
    }
}
const FONT = { 0: 0x7B6F, 1: 0x2C97, 2: 0x73E7, 3: 0x73CF, 4: 0x5BC9, 5: 0x79CF, 6: 0x79EF, 7: 0x7249, 8: 0x7BEF, 9: 0x7BCF, x: 0x0AA8, r: 0x0BA4, ':': 0x0410, '.': 0x0002, '-': 0x01C0 };
const rgb = (c) => { const e = (v) => v << 3 | v >> 2; return e(c & 31) << 16 | e(c >> 5 & 31) << 8 | e(c >> 10 & 31); };
module.exports = { ROOT, rom, u8, u16, u32, inRom, lz77, rle, room, under, attr, pixel, rgb, Picture };
