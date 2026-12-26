// Which code reads or writes past the end of a task's struct? The original takes effects for whole
// objects in places; what lies behind is the next heap block, which may hold data of the local view.
//   node past.js <seed> [frames] [player mask, 0 = offline]
//   node past.js <file.bin>
'use strict';
const fs = require('fs'), path = require('path');
const { Core, players, offline, tourist, doors, cpuPlan, tasks, fn, OUT } = require('./core.js');
const file = /\.bin$/.test(process.argv[2] || '') && fs.readFileSync(process.argv[2]);
const [seed = 1, frames = 5000, mask = 15] = file ? [8, 4, 12].map((o) => file.readUInt32LE(o)) : process.argv.slice(2).map(Number);
const at = (a) => (a >= 0x02000000 && a < 0x02020080 ? a - 0x02000000 : a >= 0x03000000 && a < 0x03008000 ? a - 0x02FC0000 : -1);
const size = new Uint16Array(0x48000), found = new Map(); // of the struct that starts here
let on = false, frame = 0, c, owner = new Map(), inFrame = [];
function seen(ptr, offset, bytes, how) {
    const i = on ? at(ptr >>> 0) : -1;
    if (i < 0 || !size[i] || offset + bytes <= size[i]) return;
    const w = [...new Error().stack.matchAll(/at (?:\S+\.)?(\w+) \(wasm/g)].map((m) => m[1]).slice(0, 2);
    if (/^(PortSweep|[IE]wram|FindH)/.test(w[0])) return;
    inFrame.push([ptr >>> 0, [how, w.join(' < '), owner.get(ptr >>> 0), offset.toString(16)].join('|')]);
}
const hooks = {
    load_ptr: (id, bytes, offset, ptr) => { seen(ptr, offset, bytes, 'reads'); return ptr; },
    store_ptr: (id, bytes, offset, ptr) => { seen(ptr, offset, bytes, 'writes'); return ptr; },
};
(async () => {
    const wasm = await WebAssembly.compile(fs.readFileSync(path.join(OUT, 'katam-scan.wasm')));
    c = await Core.open(null, null, { instantiateWasm: (imports, done) => {
        for (const { module, name } of WebAssembly.Module.imports(wasm)) {
            if (hooks[name]) imports[module][name] = hooks[name];
            else if (imports[module][name] === undefined) imports[module][name] = (id, v) => v;
        }
        WebAssembly.instantiate(wasm, imports).then((i) => done(i));
        return {};
    } });
    if (mask) c.start(mask, file ? 0 : seed & 3, seed);
    const next = mask ? players(seed) : offline(seed), tour = tourist(seed, doors(c)), cpu = cpuPlan(mask ? seed : 0);
    for (frame = 1; frame <= frames; frame++) {
        let k, away;
        if (file) {
            const n = (file.length - 16) / frames, r = file.subarray(16 + (frame - 1) * n, 16 + frame * n);
            for (let i = 0; i < 4; i++) if (r.readUInt16LE(12 + i * 4) !== 0xFFFF) c.m._NodeWarp(i, r.readUInt16LE(12 + i * 4), r[14 + i * 4], r[15 + i * 4]);
            for (let o = 76; o < n; o += 8) if (r.readUInt32LE(o)) c.m.HEAPU32[r.readUInt32LE(o) >> 2] = r.readUInt32LE(o + 4);
            k = [0, 1, 2, 3].map((i) => r.readUInt16LE(i * 2));
            away = r[8];
        } else {
            k = next();
            away = cpu();
            if (mask || frame > 2600) tour([c]);
        }
        size.fill(0);
        owner = new Map();
        for (const t of tasks(c)) if (t.size && t.t < 0x03006F00) { size[at(t.p)] = t.size; owner.set(t.p, fn(t.main)); }
        on = true;
        inFrame = [];
        c.frame(k, away, 1);
        on = false;
        if (!inFrame.length) continue;
        // A struct that has made room for another one within the frame does not count.
        const still = new Set(tasks(c).filter((t) => owner.get(t.p) === fn(t.main)).map((t) => t.p));
        for (const [p, key] of inFrame) if (still.has(p)) {
            const h = found.get(key) || { n: 0, first: frame };
            h.n++;
            found.set(key, h);
        }
    }
    for (const [k, h] of found) { const [how, w, who, o] = k.split('|'); console.log(`${w} ${how} ${who}+0x${o} x${h.n}, first in frame ${h.first}`); }
    console.log(file ? path.basename(process.argv[2]) : 'seed ' + seed, 'mask', mask, frames, 'frames,', found.size, 'accesses past the end of a struct');
    process.exit(found.size ? 1 : 0);
})();
