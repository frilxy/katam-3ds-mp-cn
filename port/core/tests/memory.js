// Every load and store of the game must hit memory that the console has. A GBA answers reads
// outside it (mirrors, the BIOS at 0), a 3DS stops the program. Runs build/core/katam-scan.wasm,
// the core with a hook on every access.
//   node memory.js [seed] [frames] [player mask, 0 = offline]
//   node memory.js <file.bin>      a session recorded by port/ctr/test/tour.js
//   node memory.js <keys.txt> [frames] [save]    offline from power-on; a line: frame, buttons from there on (hex)
// With KATAM_WAT=<text of katam-scan.wasm, from wasm-dis> it looks for misaligned accesses instead.
// There a GBA rotates what it loads and rounds the address of a store down. The text tells which
// alignment the compiler relies on; two halfwords that it joined into a word need only that of one.
'use strict';
const fs = require('fs'), path = require('path');
const { Core, players, tourist, doors, offline, cpuPlan, OUT } = require('./core.js');
const file = /\.bin$/.test(process.argv[2] || '') && fs.readFileSync(process.argv[2]);
const script = /\.txt$/.test(process.argv[2] || '') && fs.readFileSync(process.argv[2], 'utf8').trim().split('\n').map((l) => l.trim().split(/\s+/)).map(([f, k]) => [Number(f), parseInt(k, 16)]);
const [seed = 1, frames = 5000, mask = 15] = file ? [file.readUInt32LE(8), file.readUInt32LE(4), file.readUInt32LE(12)] : script ? [0, Number(process.argv[3] || 6000), 0] : process.argv.slice(2).map(Number);
const TOP = [0, 0, 0x02040000, 0x03008000, 0x04001000, 0x05001000, 0x06018000, 0x07001000, 0x09000000, 0x09020000];
// Stands in for gCurLevelInfo[0xFF], see the port's tools/gba_reads.py: always zero.
const NO_LEVEL = [0x0203B590, 0x0203BBF8];

const need = [];
if (process.env.KATAM_WAT) {
    let align = 0;
    for (const l of fs.readFileSync(process.env.KATAM_WAT, 'latin1').split('\n')) {
        const op = /\((?:i32|i64|f32|f64)\.(?:load|store)\S*/.exec(l), id = align && /\(i32\.const (\d+)\)/.exec(l);
        if (op) { const a = /align=(\d+)/.exec(l); align = a ? Number(a[1]) : -1; } else if (id) { need[id[1]] = align; align = 0; }
    }
}
const hits = new Map();
let frame = -1, c;
function check(id, bytes, offset, ptr, write) {
    const a = (ptr >>> 0) + offset;
    if (a >= 0x0A000000 || frame < 0) return;
    const r = a >>> 24, n = need.length && need[id];
    if (need.length && !n) throw new Error('KATAM_WAT is of another build');
    const readOnly = r === 8 || a >= NO_LEVEL[0] && a < NO_LEVEL[1];
    if (n ? !(a % (n < 0 ? bytes : n)) : r > 1 && a + bytes <= TOP[r] && !(write && readOnly)) return;
    let h = hits.get(id);
    if (!h) {
        const at = [...new Error().stack.matchAll(/at (?:\S+\.)?(\w+) \(wasm/g)].map((m) => m[1]);
        h = { n: 0, first: frame, text: (write ? 'write' : 'read') + ' of ' + bytes + ' at 0x' + a.toString(16) + ' in ' + at.slice(0, 5).join(' < ') };
        hits.set(id, h);
    }
    h.n++;
}
const hooks = {
    load_ptr: (id, bytes, offset, ptr) => { check(id, bytes, offset, ptr, false); return ptr; },
    store_ptr: (id, bytes, offset, ptr) => { check(id, bytes, offset, ptr, true); return ptr; },
};

(async () => {
    Error.stackTraceLimit = 20;
    const wasm = await WebAssembly.compile(fs.readFileSync(path.join(OUT, 'katam-scan.wasm')));
    c = await Core.open(script && process.argv[4] ? fs.readFileSync(process.argv[4]) : null, null, { instantiateWasm: (imports, done) => {
        for (const { module, name } of WebAssembly.Module.imports(wasm)) {
            if (hooks[name]) imports[module][name] = hooks[name];
            else if (imports[module][name] === undefined) imports[module][name] = (id, v) => v;
        }
        WebAssembly.instantiate(wasm, imports).then((i) => done(i));
        return {};
    } });
    if (mask) c.start(mask, file ? 0 : seed & 3, seed);
    const next = mask ? players(seed) : offline(seed), cpu = cpuPlan(mask ? seed : 0);
    const tour = tourist(seed, doors(c)), rooms = new Set();
    for (frame = 1; frame <= frames; frame++) {
        if (file) {
            const size = (file.length - 16) / frames, at = file.subarray(16 + (frame - 1) * size, 16 + frame * size);
            for (let i = 0; i < 4; i++) if (at.readUInt16LE(12 + i * 4) !== 0xFFFF) c.m._NodeWarp(i, at.readUInt16LE(12 + i * 4), at[14 + i * 4], at[15 + i * 4]);
            for (let o = 76; o < size; o += 8) if (at.readUInt32LE(o)) c.m.HEAPU32[at.readUInt32LE(o) >> 2] = at.readUInt32LE(o + 4);
            c.frame([0, 1, 2, 3].map((i) => at.readUInt16LE(i * 2)), at[8], frame % 64 ? 1 : 0);
        } else if (script) {
            c.frame([script.reduce((k, l) => (l[0] < frame ? l[1] : k), 0), 0, 0, 0], 0, frame % 64 ? 1 : 0);
        } else {
            const k = next();
            if (mask || frame > 2600) tour([c]);
            c.frame(k, cpu(), frame % 64 ? 1 : 0);
        }
        for (let i = 0; i < 4; i++) rooms.add(c.u16(0x02020EE0 + i * 0x1A8 + 0x60));
    }
    for (const h of [...hits.values()].sort((a, b) => a.first - b.first)) console.log('  frame', h.first, 'x' + h.n, h.text);
    console.log(hits.size ? 'FAIL' : 'ok', file || script ? path.basename(process.argv[2]) : '', 'seed', seed, 'mask', mask, frames, 'frames,', rooms.size, 'rooms,', hits.size, need.length ? 'misaligned places' : 'places outside memory');
    process.exit(hits.size ? 1 : 0);
})();
