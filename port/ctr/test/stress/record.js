// Writes recordings for model.c while a session runs in the node core.
'use strict';
const fs = require('fs'), zlib = require('zlib');
const { fn } = require('../../../core/tests/core.js');
let gainState = 0;
class Recorder {
    // core: port/core/tests/core.js Core, not started yet. mask 0: one player offline
    constructor(core, mask, seed, sram, slot = 0) {
        Object.assign(this, { c: core, mask, seed, sram, rows: [], steps: [] });
        if (mask) core.start(mask, slot, seed);
        else core.m.HEAPU8[core.m._gPortWideView] = 1; // as on the console: outside a session objects live by the picture that is set, in one always by the wide one
    }
    warp(slot, d) { const ok = this.c.m._NodeWarp(slot, ...d); if (ok) this.steps.push(Buffer.from([0, slot, d[0] & 255, d[0] >> 8, d[1], d[2]])); return ok; }
    poke(a, v, bytes = 4) {
        const b = Buffer.alloc(5 + bytes);
        b[0] = bytes; b.writeUInt32LE(a, 1); for (let i = 0; i < bytes; i++) this.c.m.HEAPU8[a + i] = b[5 + i] = v >> 8 * i;
        this.steps.push(b);
    }
    // The game itself hands out the ability, with the Kirby's animations and colours: from standing still into the state
    // for it. Its address differs between the builds, so the recording has a step of its own for this.
    gain(slot, ability) {
        const c = this.c, k = 0x02020EE0 + slot * 0x1A8;
        if (c.u16(k + 0xD4) !== 0 || c.u32(k + 8) & 0x3800B80 || c.u8(k + 0x100) << 24 >> 24 <= 0) return false;
        for (let i = 1; !gainState && i < 4000; i++) if (fn(i) === 'sub_0805C618') gainState = i;
        c.m.HEAPU8[k + 0xDD] = ability; c.m.HEAPU16[k + 0xD6 >> 1] = 0x16; c.m.HEAPU32[k + 0x78 >> 2] = gainState;
        this.steps.push(Buffer.from([3, slot, ability, 0, 0, 0, 0, 0]));
        return true;
    }
    frame(keys, cpu = 0, flags = 1) {
        const h = Buffer.alloc(10);
        for (let i = 0; i < 4; i++) h.writeUInt16LE(keys[i] || 0, i * 2);
        h[8] = cpu;
        const n = this.rows.length;
        this.c.frame(keys, cpu, flags);
        if (n % 60 === 59) { const b = Buffer.alloc(9); b[0] = 8; b.writeBigUInt64LE(BigInt('0x' + this.c.hash().total), 1); this.steps.push(b); }
        h[9] = this.steps.length;
        if (this.steps.length > 255) throw new Error('too many steps in a frame');
        this.rows.push(Buffer.concat([h, ...this.steps]));
        this.steps = [];
    }
    save(file) {
        const h = Buffer.alloc(20), s = this.sram ? Buffer.from(this.sram) : Buffer.alloc(0);
        h.write('KREC'); [this.rows.length, this.seed, this.mask, s.length].forEach((v, i) => h.writeUInt32LE(v >>> 0, 4 + 4 * i));
        fs.writeFileSync(file, zlib.gzipSync(Buffer.concat([h, s, ...this.rows]), { level: 9 }));
    }
}
module.exports = { Recorder };
