// Which code uses the struct of a task that has ended? The original does so in places. What it
// finds there depends on what the heap holds by then, which may differ between the consoles.
// LATER, same frame: the memory was free when it was read. REUSED: a kept pointer to an ended
// task, whose memory belongs to another one now.
//   node freed.js [seed] [frames] [player mask, 0 = offline]
//   node freed.js <file.bin>      a session recorded by port/ctr/test/tour.js
'use strict';
const fs = require('fs'), path = require('path');
const { Core, players, offline, tourist, doors, cpuPlan, tasks, fn, OUT } = require('./core.js');
const file = /\.bin$/.test(process.argv[2] || '') && fs.readFileSync(process.argv[2]);
const [seed = 1, frames = 5000, mask = 15] = file ? [8, 4, 12].map((o) => file.readUInt32LE(o)) : process.argv.slice(2).map(Number);
const IWRAM_HEAP = 0x03003a20, EWRAM_HEAP = 0x02000000; // gIwramHeap, gEwramHeap
const SIZE = 0x48000, at = (a) => (a >= 0x02000000 && a < 0x02040000 ? a - 0x02000000 : a >= 0x03000000 && a < 0x03008000 ? a - 0x02FC0000 : -1);
const dead = new Uint32Array(SIZE), ended = [null], where = new Map(), found = new Map();
// Life of the block that starts here; the block that a kept pointer meant, by where it is kept.
const life = new Uint32Array(SIZE), meant = new Map();
let lives = 0, last = null, stale = null;
let on = false, frame = 0, c, owner = new Map(), store = 0;
const names = (id) => {
    let w = where.get(id);
    if (!w) where.set(id, w = [...new Error().stack.matchAll(/at (?:\S+\.)?(\w+) \(wasm/g)].map((m) => m[1]));
    return w;
};
// Looks for pointers to ended structs and is meant to read them.
const SWEEP = /^(PortSweep|FindHolder|InSprite|LookInTasks|CollectKept|FreeKept|KeepStruct)/;
const running = () => { const t = c.u32(0x030035D0); return t >= 0x03000000 && t < 0x03008000 ? fn(c.u32(t + 8)) : '?'; };

function change(id, a, value, bytes) { // of the size of a heap block: negative while it is used
    const who = names(id)[0], ewram = who.startsWith('Ewram');
    if (who !== 'IwramMalloc' && who !== 'IwramFree' && who !== 'EwramMalloc' && who !== 'EwramFree') return;
    if (bytes === (ewram ? 8 : 4)) { a += bytes / 2; value = ewram ? Number(BigInt.asIntN(32, value >> 32n)) : value >> 16; } // size and link at once
    else if (bytes !== (ewram ? 4 : 2)) return;
    const head = ewram ? 8 : 4, node = a - head / 2, old = ewram ? c.u32(a) | 0 : c.u16(a) << 16 >> 16, now = ewram ? value | 0 : value << 16 >> 16;
    if (/Malloc/.test(who) ? now >= 0 : old >= 0 || now <= 0) return;
    const from = at(node + head), n = Math.abs(/Malloc/.test(who) ? now : old) - head;
    let mark = 0;
    if (/Free/.test(who)) mark = ended.push({ p: node + head, frame, main: owner.get(node + head) || 'new' }) - 1;
    dead.fill(mark, from, from + n);
    life[from] = mark ? 0 : ++lives;
}
// The compiler may write a block's size together with its link, which change() does not see, so ask the heap.
function used(a) {
    if (a >= 0x03000000) {
        for (let n = IWRAM_HEAP; n !== 0x03000000; n = 0x03000000 + c.u16(n)) {
            const s = c.u16(n + 2) << 16 >> 16;
            if (a >= n && a < n + Math.abs(s)) { if (s < 0) dead.fill(0, at(n), at(n) - s); return s < 0; }
        }
    } else for (let n = EWRAM_HEAP; n; n = c.u32(n) >>> 0) {
        const s = c.u32(n + 4) | 0;
        if (a >= n && a < n + Math.abs(s)) { if (s < 0) dead.fill(0, at(n), at(n) - s); return s < 0; }
    }
    return false;
}
function keep(a, v) {
    const i = at(v);
    if (i >= 0 && life[i]) meant.set(a, { v, life: life[i], frame, main: owner.get(v) || 'new' }); else meant.delete(a);
}
function use(id, ptr, offset, how) {
    if (ptr !== stale.v) return;
    const w = names(id);
    if (w[0] !== stale.w || w.some((x) => SWEEP.test(x))) return;
    const key = ['R', w.slice(0, 2).join(), offset, how].join('|');
    let h = found.get(key);
    if (!h) found.set(key, h = { n: 0, first: frame, max: frame - stale.m.frame, main: running(), w: w.slice(0, 3).join(' < '), e: { main: stale.m.main }, off: offset, reused: how, now: owner.get(ptr) || 'new' });
    h.n++;
}
const hooks = {
    load_ptr: (id, bytes, offset, ptr) => {
        const a = (ptr >>> 0) + offset, i = on ? at(a) : -1;
        last = on ? { id, a, bytes } : null;
        if (stale && on) use(id, ptr >>> 0, offset, 'reads');
        if (i >= 0 && dead[i]) {
            const w = names(id);
            if (/^[IE]wram(Malloc|Free)$/.test(w[0]) || w.some((x) => SWEEP.test(x)) || used(a)) return ptr;
            const e = ended[dead[i]], ago = frame - e.frame, key = [w.slice(0, 3).join(' < '), e.main, a - e.p, ago > 0].join('|');
            let h = found.get(key);
            if (!h) found.set(key, h = { n: 0, first: frame, max: 0, main: running(), w: w.slice(0, 3).join(' < '), e, off: a - e.p, later: ago > 0 });
            h.n++;
            h.max = Math.max(h.max, ago);
        }
        return ptr;
    },
    store_ptr: (id, bytes, offset, ptr) => { if (stale && on) use(id, ptr >>> 0, offset, 'writes'); store = on ? { a: (ptr >>> 0) + offset, bytes } : 0; return ptr; },
    store_val_i32: (id, value) => { if (store && at(store.a) >= 0) { change(id, store.a, value, store.bytes); if (store.bytes === 4) keep(store.a, value >>> 0); } return value; },
    store_val_i64: (id, value) => { if (store && at(store.a) >= 0) change(id, store.a, value, store.bytes); return value; },
    load_val_i32: (id, value) => {
        if (last) { const v = value >>> 0, i = last.bytes === 4 ? at(v) : -1;
            if (i >= 0 && meant.has(last.a)) { const m = meant.get(last.a); stale = m.v === v && m.life !== life[i] && !dead[i] ? { v, w: names(id)[0], m, by: last.a } : stale; } last = null; }
        return value;
    },
};

(async () => {
    Error.stackTraceLimit = 12;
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
            const size = (file.length - 16) / frames, r = file.subarray(16 + (frame - 1) * size, 16 + frame * size);
            for (let i = 0; i < 4; i++) if (r.readUInt16LE(12 + i * 4) !== 0xFFFF) c.m._NodeWarp(i, r.readUInt16LE(12 + i * 4), r[14 + i * 4], r[15 + i * 4]);
            for (let o = 76; o < size; o += 8) if (r.readUInt32LE(o)) c.m.HEAPU32[r.readUInt32LE(o) >> 2] = r.readUInt32LE(o + 4);
            k = [0, 1, 2, 3].map((i) => r.readUInt16LE(i * 2));
            away = r[8];
        } else {
            k = next();
            away = cpu();
            if (mask || frame > 2600) tour([c]);
        }
        owner = new Map(tasks(c).map((t) => [t.p, fn(t.main) + (fn(t.main) === 'ObjectMain' ? ' type ' + c.u8(t.p + 0x82).toString(16) : '')]));
        on = true;
        stale = null;
        c.frame(k, away, 1);
        on = false;
    }
    const list = [...found.values()].sort((a, b) => b.later - a.later || a.first - b.first);
    for (const h of list.filter((x) => x.reused)) console.log(`REUSED ${h.w} (task ${h.main}) ${h.reused} ${h.e.main}+0x${h.off.toString(16)} x${h.n}, first in frame ${h.first}, kept for ${h.max} frames, now ${h.now}`);
    for (const h of list.filter((x) => !x.reused)) console.log(`${h.later ? 'LATER' : 'same frame'} ${h.w} (task ${h.main}) reads ${h.e.main}+0x${h.off.toString(16)} x${h.n}, first in frame ${h.first}, up to ${h.max} frames after its end`);
    console.log(file ? path.basename(process.argv[2]) : 'seed ' + seed, 'mask', mask, frames, 'frames,', ended.length - 1, 'blocks freed,', list.filter((h) => h.later).length, 'reads of an ended task in a later frame,', list.filter((h) => h.reused).length, 'uses of a reused struct');
    process.exit(list.some((h) => h.later || h.reused) ? 1 : 0);
})();
