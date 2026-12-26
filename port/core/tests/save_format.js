// The save format once more, written independently of katam_save.c, and that program itself.
'use strict';
const path = require('path');
const ROOT = path.resolve(__dirname, '../../..');
const PART = 788, DATA = PART - 8, FILES = 24, AREA = FILES + 6 * PART, SIZE = 0x8000;
// What a file holds: [name, address in the game, offset, bytes]. gSaveFileInfo and gWorldProps in save.c.
const FIELDS = [['flags', 0x02028BF0, 0, 0x20], ['world', 0x02028C10, 0x20, 0x80], ['rooms', 0x02028CA0, 0xA0, 0x23E], ['treasures', 0x02038960, 0x2DE, 0x24],
    ['shadow', 0x020229D0, 0x302, 4], ['mirra', 0x020229D8, 0x306, 4], ['story', 0x0203AD2C, 0x30A, 2]];
function part(data) {
    let a = 0;
    for (let i = 0; i < data.length; i += 2) a = (a + data.readUInt16LE(i)) & 0xffff;
    const head = Buffer.alloc(8);
    head.writeUInt16LE(a, 0); head.writeUInt16LE(~a & 0xffff, 2); head.writeUInt16LE(-a & 0xffff, 4);
    return Buffer.concat([head, data]);
}
const fileAt = (i) => FILES + i * 2 * PART;
const fileOf = (image, i, copy = 0) => image.subarray(fileAt(i) + copy * PART, fileAt(i) + (copy + 1) * PART);
function image(files, last = 0) { // the data of three files, or nothing for an empty one
    const out = Buffer.alloc(SIZE, 0xff), h = Buffer.alloc(4);
    h.writeUInt16LE(last, 2);
    for (const c of [0, 1]) { part(h).copy(out, c * 12); for (let i = 0; i < 3; i++) part(files[i] || Buffer.alloc(DATA)).copy(out, fileAt(i) + c * PART); }
    return out;
}
const inGame = (c) => Buffer.concat(FIELDS.map(([, a, , n]) => Buffer.from(c.m.HEAPU8.slice(a, a + n))));
const story = (n, more = {}) => { const d = Buffer.alloc(DATA); d.writeUInt16LE(n, 0x30A); Object.entries(more).forEach(([o, v]) => d.writeUInt16LE(v, Number(o))); return d; };
const visited = (n) => { const d = story(300); for (let i = 8; i < 8 + n; i++) d.writeUInt16LE(0x8000, 0xA0 + 2 * i); return d; };
function complete() { // 100 percent: 84 chests, all rooms, big doors, shards, the ending seen
    const d = visited(272);
    d.writeUInt16LE(9999, 0x30A);
    for (let i = 1; i < 16; i++) d.writeUInt32LE(1, 0x20 + 4 * i);
    for (let i = 0; i < 84; i++) d[0x2DE + (i >> 3)] |= 1 << (i & 7);
    d.writeUInt32LE(0xff, 0x2EE); d.writeUInt32LE(0x3fff, 0x2F2); d.writeUInt32LE(0x7ff, 0x2F6); d.writeUInt32LE(0x3ff, 0x2FA); d.writeUInt16LE(4, 0x2FE);
    return d;
}

async function program() { // katam_save.c
    const m = await require(path.join(ROOT, 'build/core/save/katam-save.js'))(), a = m._malloc(SIZE), b = m._malloc(SIZE), o = m._malloc(16);
    return {
        files(im) {
            m.HEAPU8.set(im, a);
            const kind = ['ok', 'blank', 'bad'][m._katam_save_files(a, o, o + 12)];
            return { kind, last: m.HEAP32[(o + 12) >> 2], files: [0, 1, 2].map((i) => ({ used: !!m.HEAPU8[o + i * 3], valid: !!m.HEAPU8[o + i * 3 + 1], percent: m.HEAPU8[o + i * 3 + 2] })) };
        },
        copy(dst, to, src, from) { // the new image, or null
            m.HEAPU8.set(dst, a); m.HEAPU8.set(src, b);
            const ok = m._katam_save_copy_file(a, to, b, from), out = Buffer.from(m.HEAPU8.slice(a, a + SIZE));
            if (!ok && !out.equals(dst)) throw Error('refused, but changed');
            return ok ? out : null;
        },
        repair(im) { m.HEAPU8.set(im, a); const lost = m._katam_save_repair(a); return { lost, image: Buffer.from(m.HEAPU8.slice(a, a + SIZE)) }; },
        finish(im) { m.HEAPU8.set(im, a); const ok = m._katam_save_finish_tutorial(a), out = Buffer.from(m.HEAPU8.slice(a, a + SIZE)); if (!ok && !out.equals(im)) throw Error('refused, but changed'); return ok ? out : null; },
        changed(before, after) { m.HEAPU8.set(before, a); m.HEAPU8.set(after, b); return m._katam_save_changed(a, b); },
    };
}
module.exports = { PART, DATA, FILES, AREA, SIZE, FIELDS, part, fileAt, fileOf, image, inGame, story, visited, complete, program };
