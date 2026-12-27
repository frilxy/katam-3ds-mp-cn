// The screens without a room, for the test program's step `screens NAME`: every part of port/ppu/test/screens.js
// with its buttons, what it writes to memory, and the check sum of every drawn wide picture.
//   node screens.js OUTDIR [part ...]            without a part: all, JOBS=4 at a time
// Needs port/locked.sh make -C port/ppu -f test/screens.mk. Writes OUTDIR/scr-NAME.bin and OUTDIR/scr.sav.
// File: "SCR1", frames, seed, player mask, slot, with save; then per frame buttons, CPU mask, drawn, number of
// operations, 12 parts of the desync check, check sum of the picture, and per operation kind and two values:
// 0 write (address, word), 1 warp (slot << 16 | room, x << 8 | y), 2 start screen (number).
'use strict';
const fs = require('fs'), path = require('path'), { spawn } = require('child_process');
process.env.WIDE_BUILD = process.env.WIDE_BUILD || 'build/ppu/screens';
const { PARTS } = require('../../ppu/test/screens.js'), { Wide } = require('../../ppu/test/wide.js');
const RAM = [[0x02000000, 0x40000], [0x03000000, 0x8000]];

function sum(c) {
    const p = c.picture(), m = c.m.HEAPU16;
    let h = (2166136261 ^ (p.width << 16 | p.height)) >>> 0;
    for (let y = 0; y < p.height; y++)
        for (let i = (p.pixels >> 1) + y * p.stride, end = i + p.width; i < end; i++) h = Math.imul(h ^ m[i] & 0x7FFF, 16777619);
    return h >>> 0;
}
// Backgrounds of 512 pixels that are switched on: a bit for each.
function broad(c) {
    const on = c.u16(0x04000000), mode = on & 7;
    let n = 0;
    for (let b = 0; b < (mode === 0 ? 4 : mode === 1 ? 2 : 0); b++) if (on >> 8 + b & 1 && c.u16(0x04000008 + b * 2) & 0x4000) n |= 1 << b;
    return n;
}

async function record(dir, name) {
    const part = PARTS[name], game = { mask: 0, slot: 0, seed: 0, save: null };
    const start = Wide.prototype.start, open = Wide.open;
    Wide.prototype.start = function (mask, slot, seed) { Object.assign(game, { mask, slot, seed }); start.call(this, mask, slot, seed); };
    Wide.open = (on, save) => { game.save = save || null; return open.call(Wide, on, save); };
    const c = await part.open(), out = [], layouts = new Map();
    if (game.save) {
        const file = path.join(dir, 'scr.sav');
        fs.writeFileSync(file + name, game.save.subarray(0, 0x8000)), fs.renameSync(file + name, file);
    }
    let ops = [], old;
    const words = () => RAM.map(([at, n]) => Buffer.from(c.m.HEAPU8.buffer, at, n));
    const keep = () => { old = words().map((b) => Buffer.from(b)); };
    const written = () => words().forEach((b, i) => {
        if (b.equals(old[i])) return;
        for (let k = 0; k < b.length; k += 4) if (b.readUInt32LE(k) !== old[i].readUInt32LE(k)) ops.push([0, RAM[i][0] + k, b.readUInt32LE(k)]);
    });
    const hook = (f, note) => { const call = c.m[f]; c.m[f] = (...a) => { written(); const r = call(...a); ops.push(note(...a)); keep(); return r; }; };
    if (part.before) {
        hook('_NodeWarp', (i, room, x, y) => [1, i << 16 | room, x << 8 | y]);
        hook('_ScreensStart', (n) => [2, n, 0]);
    }
    let drawn = 0, wide = 0, frames512 = 0;
    for (let f = 0; f < part.frames; f++) {
        ops = [];
        if (part.before) keep(), part.before(c, f), written();
        const draw = f >= part.from, keys = part.keys(f);
        c.frame([keys, 0, 0, 0], part.cpu || 0, draw ? 0 : 1);
        const b = Buffer.alloc(8 + 48 + 4 + ops.length * 12);
        b.writeUInt16LE(keys, 0); b[2] = part.cpu || 0; b[3] = draw; b.writeUInt32LE(ops.length, 4);
        c.hash().regions.forEach((v, i) => b.writeUInt32LE(v >>> 0, 8 + i * 4));
        if (draw) {
            b.writeUInt32LE(sum(c), 56);
            drawn++, wide += c.picture().width === 400;
            const room = c.m._WideTestIsRoom(), n = room ? 0 : broad(c), id = room ? 'room' : (c.m._ScreensLayout() >>> 0).toString(16) + (n ? '/' + n : '');
            if (n) frames512++;
            layouts.set(id, (layouts.get(id) || 0) + 1);
        }
        ops.forEach((o, i) => o.forEach((v, k) => b.writeUInt32LE(v >>> 0, 60 + i * 12 + k * 4)));
        out.push(b);
    }
    const head = Buffer.alloc(24);
    head.write('SCR1', 0, 'latin1');
    [part.frames, game.seed, game.mask, game.slot, game.save ? 1 : 0].forEach((v, i) => head.writeUInt32LE(v, 4 + i * 4));
    fs.writeFileSync(path.join(dir, `scr-${name}.bin`), Buffer.concat([head, ...out]));
    console.log(`${name}: ${part.frames} frames, ${drawn} drawn, ${wide} wide, ${frames512} with a 512 pixel background: ` + [...layouts].map(([k, n]) => k + ' ' + n).join(', '));
}

(async () => {
    const [, , dir, ...names] = process.argv;
    if (names.length === 1) return record(dir, names[0]);
    const todo = names.length ? names : Object.keys(PARTS);
    let bad = 0;
    const next = () => { const a = todo.shift(); return a && new Promise((done) => spawn(process.execPath, [__filename, dir, a], { stdio: 'inherit' }).on('exit', (e) => { bad += e ? 1 : 0; done(next()); })); };
    await Promise.all(Array.from({ length: Number(process.env.JOBS || 4) }, next));
    process.exitCode = bad ? 1 : 0;
})();
