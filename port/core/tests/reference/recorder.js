// Writes a session as port/ctr/test/tour.js does: buttons, warps, writes to memory and the parts of the
// state hash of every frame. "TOU2" has room for 12 writes in a frame, "TOU3" for 28.
// Plans that hand out abilities write the address of a function, which only fits the build that recorded them.
'use strict';
const fs = require('fs');

module.exports = class Recorder {
    constructor(view) {
        this.view = view;
        this.all = [];
        this.next();
        const warp = view.m._NodeWarp;
        view.m._NodeWarp = (i, ...d) => { const ok = warp(i, ...d); if (ok & 1) this.warps[i] = d; return ok; };
    }
    next() { this.warps = []; this.words = new Set(); }
    wrote(a, bytes) { for (let w = a & ~3; w < a + bytes; w += 4) this.words.add(w); }
    // before() reads what was written just before the frame runs, frame() keeps the frame after it.
    before() { this.writes = [...this.words].map((a) => [a, this.view.u32(a) >>> 0]); }
    frame(k) { this.all.push({ k: k.slice(), warps: this.warps, writes: this.writes, parts: this.view.hash().regions }); }
    close(file, seed, mask) {
        const most = Math.max(...this.all.map((e) => e.writes.length)), room = most > 12 ? 28 : 12, size = 76 + room * 8;
        if (most > 28) throw new Error('too many writes in one frame: ' + most);
        const out = Buffer.alloc(16 + this.all.length * size);
        out.write(room === 12 ? 'TOU2' : 'TOU3');
        [this.all.length, seed, mask].forEach((v, i) => out.writeUInt32LE(v, 4 + 4 * i));
        this.all.forEach((e, n) => {
            const at = out.subarray(16 + n * size);
            for (let i = 0; i < 4; i++) {
                const w = e.warps[i];
                at.writeUInt16LE(e.k[i] || 0, i * 2);
                at.writeUInt16LE(w ? w[0] : 0xFFFF, 12 + i * 4);
                if (w) { at[14 + i * 4] = w[1]; at[15 + i * 4] = w[2]; }
            }
            e.parts.forEach((v, i) => at.writeUInt32LE(v >>> 0, 28 + i * 4));
            e.writes.forEach(([a, v], i) => { at.writeUInt32LE(a, 76 + i * 8); at.writeUInt32LE(v, 80 + i * 8); });
        });
        fs.writeFileSync(file, out);
        console.log('recorded', this.all.length, 'frames, at most', most, 'writes in one');
    }
};
