// Which code reads memory that depends on whose view is drawn? Four views of one session; the
// first runs with a hook on every load. Prints each such field, what it differs by, and the
// functions that read it. Every function here must only draw or make sound, or read the field
// in a way that cannot reach the shared state.
//   node leaks.js [seed] [frames] [cpu] > list
//   node leaks.js <file.bin> > list
'use strict';
const fs = require('fs'), path = require('path');
const { Core, players, tourist, doors, cpuPlan, tasks, fn, symbol, OUT } = require('./core.js');
const file = /\.bin$/.test(process.argv[2] || '') && fs.readFileSync(process.argv[2]);
const [seed = 1, frames = 3000] = file ? [8, 4].map((o) => file.readUInt32LE(o)) : process.argv.slice(2, 4).map(Number), drop = process.argv[4] === 'cpu';
const LOCAL = 0x03006F00, SIZE = 0x48000; // EWRAM, then IWRAM
const at = (a) => a >= 0x02000000 && a < 0x02040000 ? a - 0x02000000 : a >= 0x03000000 && a < 0x03008000 ? a - 0x03000000 + 0x40000 : -1;

const labelOf = new Uint16Array(SIZE), labels = ['?'], ids = new Map(), seen = [0], first = [0], example = [''];
const label = (s) => { let i = ids.get(s); if (i === undefined) { ids.set(s, i = labels.length); labels.push(s); seen.push(0); first.push(0); example.push(''); } return i; };
const reads = new Map(), where = new Map(), io = new Map();
let on = false, frame = 0, scan, owner = new Map();
const heapOf = new Uint32Array(SIZE); // where the task struct around this byte starts, + 1
function caller(id) {
    let w = where.get(id);
    if (!w) {
        const names = [...new Error().stack.matchAll(/at (?:\S+\.)?(\w+) \(wasm/g)].map((m) => m[1]);
        where.set(id, w = names.slice(0, 3).join(' < '));
    }
    return w;
}
const hooks = {
    load_ptr: (id, bytes, offset, ptr) => {
        if (!on) return ptr;
        const a = (ptr >>> 0) + offset, i = at(a);
        if (i >= 0) {
            for (let j = i; j < i + bytes; j++) if (labelOf[j]) {
                // In the struct of the task that is running, or in another one? gCurTask: 0x030035D0.
                const h = scan.m.HEAPU8, t = scan.m.HEAPU32[0x030035D0 >> 2] >>> 0;
                let own = 0;
                if (heapOf[j] && t >= 0x03000000 && t < 0x03008000) {
                    const off = scan.m.HEAPU16[t + 6 >> 1], p = at(h[t + 18] & 0x10 ? 0x02000000 + off * 4 : 0x03000000 + off);
                    own = heapOf[j] - 1 === p ? 1 : 2;
                }
                const key = (id * 4 + own) * 65536 + labelOf[j];
                if (!reads.has(key)) caller(id);
                reads.set(key, (reads.get(key) || 0) + 1);
                break;
            }
        } else if (a >= 0x04000000 && a < 0x08000000) io.set(caller(id) + ' reads 0x0' + (a >>> 24).toString(16), a);
        return ptr;
    },
    store_ptr: (id, bytes, offset, ptr) => {
        const i = on ? at((ptr >>> 0) + offset) : -1;
        if (i >= 0) for (let j = i; j < i + bytes; j++) labelOf[j] = 0;
        return ptr;
    },
};

(async () => {
    Error.stackTraceLimit = 12;
    const wasm = await WebAssembly.compile(fs.readFileSync(path.join(OUT, 'katam-scan.wasm')));
    scan = await Core.open(null, null, { instantiateWasm: (imports, done) => {
        for (const { module, name } of WebAssembly.Module.imports(wasm)) {
            if (hooks[name]) imports[module][name] = hooks[name];
            else if (imports[module][name] === undefined) imports[module][name] = (id, v) => v;
        }
        WebAssembly.instantiate(wasm, imports).then((i) => done(i));
        return {};
    } });
    const c = [scan, await Core.open(), await Core.open(), await Core.open()];
    c.forEach((x, i) => x.start(15, seed + i & 3, seed));
    const next = players(seed), tour = tourist(seed, doors(c[0])), cpu = cpuPlan(drop ? seed : 0), rooms = new Set();
    for (frame = 1; frame <= frames; frame++) {
        let k = next(), away = cpu();
        if (file) {
            const n = (file.length - 16) / frames, r = file.subarray(16 + (frame - 1) * n, 16 + frame * n);
            for (const x of c) {
                for (let i = 0; i < 4; i++) if (r.readUInt16LE(12 + i * 4) !== 0xFFFF) x.m._NodeWarp(i, r.readUInt16LE(12 + i * 4), r[14 + i * 4], r[15 + i * 4]);
                for (let o = 76; o < n; o += 8) if (r.readUInt32LE(o)) x.m.HEAPU32[r.readUInt32LE(o) >> 2] = r.readUInt32LE(o + 4);
            }
            k = [0, 1, 2, 3].map((i) => r.readUInt16LE(i * 2));
            away = r[8];
        } else tour(c);
        on = true;
        c[0].frame(k, away);
        on = false;
        for (const x of c.slice(1)) x.frame(k, away);
        for (let i = 0; i < 4; i++) rooms.add(c[0].u16(0x02020EE0 + i * 0x1A8 + 0x60));
        labelOf.fill(0);
        heapOf.fill(0);
        const heap = new Map();
        for (const t of tasks(c[0])) if (t.size > 0) {
            const name = fn(t.main) + (fn(t.main) === 'ObjectMain' ? ' type ' + c[0].u8(t.p + 0x82).toString(16) : '') + (t.t >= LOCAL ? ' (local task)' : '');
            for (let o = 0; o < t.size; o += 4) heap.set(t.p + o, [name, o, fn(t.main) === 'ObjectMain' && o < 0xB4, at(t.p) + 1]);
        }
        // Structs of ended tasks that the port keeps because something points at them.
        const now = new Map();
        for (const t of tasks(c[0])) now.set(t.p, fn(t.main));
        const kept = (p, s) => {
            if (s >= 0 || !(s & 1)) return;
            now.set(p, owner.get(p) || '?');
            for (let o = 0; o < -(s & ~3); o += 4) heap.set(p + o, ['ended ' + now.get(p), o, false, at(p) + 1]);
        };
        for (let n = 0x02000000; n; n = c[0].u32(n) >>> 0) kept(n + 8, c[0].u32(n + 4) | 0);
        for (let n = 0x03003a20; n !== 0x03000000; n = 0x03000000 + c[0].u16(n)) kept(n + 4, c[0].u16(n + 2) << 16 >> 16);
        owner = now;
        for (const [name, base] of [['ewram', 0], ['iwram', 0x40000]]) {
            const w = c.map((x) => { const b = x.bytes(name); return new Uint32Array(b.buffer, b.byteOffset, b.length >> 2); });
            for (let j = 0; j < w[0].length; j++) {
                const v = w[0][j];
                if (v === w[1][j] && v === w[2][j] && v === w[3][j]) continue;
                const a = (base ? 0x03000000 : 0x02000000) + j * 4;
                for (let b = 0; b < 4; b++) {
                    const other = w.slice(1).find((x) => (x[j] ^ v) >>> 8 * b & 255);
                    if (!other) continue;
                    const h = heap.get(a);
                    const n = label(h ? (h[2] ? 'ObjectMain' : h[0]) + '+0x' + (h[1] + b & ~1).toString(16)
                        : a >= 0x02000000 && a < 0x02020080 || a >= 0x03003a20 && a < 0x03006030 ? 'heap, in no task' : a >= 0x02020EE0 && a < 0x02021580 ? 'gKirbys+0x' + ((a + b - 0x02020EE0) % 0x1A8 & ~1).toString(16) : symbol(a + b).replace(/\+.*/, ''));
                    labelOf[base + j * 4 + b] = n;
                    if (h) heapOf[base + j * 4 + b] = h[3];
                    if (!seen[n]++) { first[n] = frame; example[n] = v.toString(16) + ' / ' + other[j].toString(16) + ' at ' + (a + b).toString(16); }
                }
            }
        }
    }
    const by = new Map();
    for (const [key, n] of reads) {
        const l = key % 65536, k = (key - l) / 65536, w = ['', 'OWN ', 'FOREIGN '][k & 3] + where.get(Math.floor(k / 4));
        if (!by.has(l)) by.set(l, new Map());
        by.get(l).set(w, (by.get(l).get(w) || 0) + n);
    }
    for (let l = 1; l < labels.length; l++) {
        console.log(labels[l], '- from frame', first[l], 'x' + seen[l], example[l]);
        for (const [w, n] of by.get(l) || []) console.log('    read by', w, 'x' + n);
    }
    for (const [w, a] of io) console.log('hardware memory:', w, a.toString(16));
    console.log('seed', seed, frames, 'frames,', rooms.size, 'rooms,', labels.length - 1, 'fields differ,', by.size, 'of them are read');
    process.exit(0);
})();
