// The original program on the reference machine (gba.c), and the comparison with our core by variable.
'use strict';
const fs = require('fs'), path = require('path'), { execFileSync } = require('child_process');
const { Core, fn, ROOT } = require('../core.js');
const createGba = require(path.join(ROOT, 'build/reference/gba.js'));
const FIELDS = JSON.parse(fs.readFileSync(path.join(ROOT, 'build/reference/fields.json')));
const NM = (process.env.DEVKITARM || '/opt/devkitpro/devkitARM') + '/bin/arm-none-eabi-nm';

const symbols = execFileSync(NM, ['-n', path.join(ROOT, 'third_party/katam/katam.elf')], { maxBuffer: 1 << 28 })
    .toString().split('\n').map((l) => l.split(' ')).filter((l) => l.length === 3 && !/^[$.]/.test(l[2]));
const address = new Map(symbols.map((l) => [l[2], parseInt(l[0], 16)]));
const code = symbols.filter((l) => /^08/.test(l[0]) && /[tT]/.test(l[1])).map((l) => [parseInt(l[0], 16), l[2]]);
const codeAt = new Map(code.map(([a, n]) => [a, n]));
function where(pc) { // function and offset of a code address
    let lo = 0, hi = code.length;
    while (lo + 1 < hi) { const i = (lo + hi) >> 1; if (code[i][0] <= pc) lo = i; else hi = i; }
    return code[lo][1] + '+0x' + (pc - code[lo][0]).toString(16);
}
const at = (name) => { if (!address.has(name)) throw new Error('no symbol ' + name); return address.get(name); };

const LOOP = at('GameLoop') + 4, EXEC = at('TasksExec'), QUEUE = at('gUnk_030035D4');
const FRAME_CYCLES = 280896;

class Ref {
    static async open(sram, setup) {
        const r = new Ref(), m = r.m = await createGba();
        m.HEAPU8.set(fs.readFileSync(path.join(ROOT, 'third_party/katam/katam.gba')), m._gba_rom());
        r.base = [0, 1, 2, 3, 4, 5, 6].map((i) => m._gba_mem(i));
        m.HEAPU8.fill(0xFF, r.base[6], r.base[6] + 0x10000);
        if (sram) m.HEAPU8.set(sram.subarray(0, 0x10000), r.base[6]);
        if (setup) setup(m);
        m._gba_reset();
        r.breaks = new Map();
        r.run(at('GameLoop'));
        r.stop(LOOP);
        r.stop(EXEC);
        r.trackAllocations();
        // COVER=file: add what this run executed, one byte for every two bytes of the program.
        const file = process.env.COVER;
        if (file) process.on('exit', () => {
            const all = Buffer.from(m.HEAPU8.slice(m._gba_ran(), m._gba_ran() + 0x100000));
            if (fs.existsSync(file)) fs.readFileSync(file).forEach((v, i) => { all[i] |= v; });
            fs.writeFileSync(file, all);
        });
        return r;
    }
    // Our allocations are zeroed, the original's hold what was there before. Such bytes may differ
    // until the program writes them; if it reads them first, gba.c notes where (unsetReads).
    trackAllocations() {
        const m = this.m, run = m._gba_run;
        let pending = null;
        for (const malloc of ['IwramMalloc', 'EwramMalloc'])
            this.on(at(malloc), () => {
                const back = (m._gba_reg(14) & ~1) >>> 0;
                pending = { back, n: m._gba_reg(0) >>> 0 };
                if (!this.breaks.has(back)) this.stop(back);
            });
        // The header before a block holds its size, negative while it is in use.
        this.on(at('IwramFree'), () => { const p = m._gba_reg(0) >>> 0; if (p >>> 24 === 3) m._gba_unset(p, -(this.u16(p - 2) << 16 >> 16) - 4, 2); });
        this.on(at('EwramFree'), () => { const p = m._gba_reg(0) >>> 0; if (p >>> 24 === 2) m._gba_unset(p, -(this.u32(p - 4) | 0) - 8, 2); });
        m._gba_run = (n) => {
            const h = run(n) >>> 0;
            if (pending && h === pending.back) { const p = m._gba_reg(0) >>> 0; if (p) m._gba_unset(p, pending.n, 1); pending = null; }
            return h;
        };
    }
    unsetReads(kind) {
        const out = [];
        for (let i = 0; i < 512 && this.m._gba_unset_read(i, 0); i++) if (this.m._gba_unset_read(i, 3) === kind) out.push(where(this.m._gba_unset_read(i, 1) >>> 0) + ' x' + this.m._gba_unset_read(i, 0));
        return out;
    }
    // Calls `then` whenever the program jumps to this address.
    on(a, then) { this.breaks.set(a, then); this.m._gba_break(a, 1); }
    stop(a) { this.breaks.set(a, null); this.m._gba_break(a, 1); }
    run(until) {
        const m = this.m;
        if (!this.breaks.has(until)) m._gba_break(until, 1);
        for (let idle = 0; ;) {
            const h = m._gba_run(600) >>> 0;
            if (m._gba_info(3)) throw new Error('the reference stopped at ' + where(m._gba_info(3) >>> 0));
            if (!h && ++idle > 2) throw new Error('the original program hangs at ' + where(m._gba_reg(15) >>> 0) + ', called from ' + where(m._gba_reg(14) >>> 0) + ', registers ' + Array.from({ length: 13 }, (_, i) => (m._gba_reg(i) >>> 0).toString(16)).join(' '));
            const then = this.breaks.get(h);
            if (then) then(this);
            if (h === until) break;
            if (h === EXEC) this.executed = true;
        }
        if (!this.breaks.has(until)) m._gba_break(until, 0);
    }
    offset(a) { const k = a >>> 24; return k === 2 ? this.base[0] + (a & 0x3FFFF) : k === 3 ? this.base[1] + (a & 0x7FFF) :
        k === 4 ? this.base[2] + (a & 0x3FF) : k === 5 ? this.base[3] + (a & 0x3FF) : k === 6 ? this.base[4] + (a & 0x1FFFF) :
        k === 7 ? this.base[5] + (a & 0x3FF) : k === 9 ? this.base[6] + (a & 0xFFFF) : this.m._gba_rom() + (a & 0xFFFFFF); }
    u8(a) { return this.m.HEAPU8[this.offset(a)]; }
    u16(a) { return this.m.HEAPU16[this.offset(a) >> 1]; }
    u32(a) { return this.m.HEAPU32[this.offset(a) >> 2]; }
    call(name, ...a) { const f = at(name) | 1; return this.m._gba_call(f, a[0] || 0, a[1] || 0, a[2] || 0, a[3] || 0, a[4] || 0, a[5] || 0) >>> 0; }
    time() { return (this.m._gba_info(8) >>> 0) * 4294967296 + (this.m._gba_info(7) >>> 0); }
    // One game frame: one run of the tasks, and turns of the loop until the video queue is empty.
    // Returns the VBlanks it took and how much of one the program worked before it waited.
    // Places where the original touches memory that the console does not have, with the first frame of each.
    outside() {
        return (this.first || []).map(([frame, room], i) => {
            const e = [0, 1, 2, 3].map((j) => this.m._gba_info(0x1000 + i * 4 + j) >>> 0);
            return (e[3] ? 'write ' : 'read ') + where(e[0] - 4) + ' at 0x' + e[1].toString(16) + ' x' + e[2] + ' from frame ' + frame + ' room ' + room;
        });
    }
    frame(k) {
        const from = this.m._gba_info(0), t = this.time();
        this.m._gba_keys(k[0]);
        this.executed = false;
        let turns = 0;
        do { this.run(LOOP); turns++; } while (!this.executed || this.u8(QUEUE) !== 0xFF);
        this.frames = (this.frames || 0) + 1;
        this.first = this.first || [];
        while (this.first.length < this.m._gba_info(9)) this.first.push([this.frames - 1, this.u16(at('gKirbys') + 0x60)]);
        return { vblanks: this.m._gba_info(0) - from, turns, cycles: this.time() - t };
    }
}
function ourFrame(c, k, cpu, flags) {
    let turns = 0;
    do { c.frame(k, cpu, flags); turns++; } while (c.u8(QUEUE) !== 0xFF && turns < 60);
    return turns;
}

// The smoke of a bomb waits for its bomb's memory to be used again before it removes itself. By then
// it has ended and does nothing, and when that happens depends on where things lie in the heap.
function running(x) {
    const all = tasks(x), left = all.filter((e) => !((x instanceof Core ? fn(e.main) : codeAt.get(e.main - 1)) === 'sub_0809656C' && x.u16(e.p + 6) & 0x1000));
    return [left, all.length - left.length];
}

// Left out of the comparison, and why.
const SKIP = [
    [/^(gSoundInfo|gMPlay|SoundMainRAM_Buffer|sTapeBuffer|gMemAcc|gCgb)/, 'sound driver'],
    [/^(gIntrMainBuf|gMultiSioIntrFuncBuf|gMultiSioRecvFuncBuf)$/, 'machine code copied to RAM'],
    [/^(gMultiSioArea|gMultiSioIntrBkp|gMultiBootParam)$/, 'link cable driver'],
    [/^gNumTasks$/, 'compared below, without the tasks that exist on one console only'],
    [/^gFrameCount$/, 'counts VBlanks; nothing reads it'],
    [/^(gIwramHeap|gEwramHeap|gTasks|gTaskPtrs|gNextTask|gCurTask|gEmptyTask)$/, 'compared task by task'],
    [/^iwram_end$/, 'stack'],
    [/^EWRAM_START$/, 'the heap again: blocks in use are compared task by task, freed ones do not matter'],
    [/^gIntrTable$/, 'interrupt handlers; ours has no interrupts'],
    [/^INTR_CHECK$/, 'the flag the BIOS waits for'],
];
const skipped = (n) => SKIP.some(([re]) => re.test(n));

const HEAPS = ['gIwramHeap', 'gEwramHeap', 'gTasks'].map((n) => FIELDS.variables.find((v) => v[0] === n)).filter(Boolean).map((v) => [v[1], v[1] + v[2]]);
HEAPS.push([0x02000000, 0x02020000]); // EWRAM heap
const inHeap = (a) => HEAPS.some(([b, e]) => a >= b && a < e) || (a >= 0x03006F00 && a < 0x03007E00);

// Name of the field at an offset of a type: "base.sprite.x".
function fieldAt(type, off) {
    const array = /^(.*?)\s*((?:\[\d*\])+)$/.exec(type);
    if (array) {
        const base = array[1], size = sizeOf(base), dims = [...array[2].matchAll(/\[(\d*)\]/g)].map((m) => +m[1] || 1);
        let stride = size, s = '', rest = off;
        const strides = dims.map((_, i) => dims.slice(i + 1).reduce((a, b) => a * b, size));
        if (!size) return { name: '+0x' + off.toString(16), size: 4 };
        for (stride of strides) { s += '[' + Math.floor(rest / stride) + ']'; rest %= stride; }
        const f = fieldAt(base, rest);
        return { ...f, name: s + f.name };
    }
    const st = FIELDS.structs[type.replace(/^volatile /, '')];
    if (!st) return { name: off ? '+0x' + off.toString(16) : '', size: sizeOf(type) || 4 };
    for (const [o, size, name, kind, dims] of st.fields) {
        const total = dims.reduce((a, d) => a * d[0], size);
        if (off < o || off >= o + total) continue;
        let rest = off - o, s = '.' + name;
        for (const [, stride] of dims) { s += '[' + Math.floor(rest / stride) + ']'; rest %= stride; }
        if (FIELDS.structs[kind]) { const f = fieldAt(kind, rest); return { ...f, name: s + f.name }; }
        return { name: s + (rest && size > 4 ? '+' + rest : ''), size, kind };
    }
    return { name: '+0x' + off.toString(16), size: 1 };
}
function sizeOf(type) {
    const t = type.replace(/^(volatile|const) /, '');
    if (FIELDS.structs[t]) return FIELDS.structs[t].size;
    return { u8: 1, s8: 1, bool8: 1, u16: 2, s16: 2, bool16: 2, vu16: 2, u32: 4, s32: 4, bool32: 4, vu32: 4 }[t] || (/\*/.test(t) ? 4 : 0);
}

// gCurLevelInfo[0xFF], for objects in a room without a player: on the GBA it lies in the EWRAM heap, because
// work RAM repeats; the port has a block of its own for it. [there, as the game writes it, here, bytes]
const NO_LEVEL = [0x020096C8, 0x020896C8, 0x0203B590, 0x668];

// Structures that a build lays out in another way than the GBA: task: [there, here, bytes]. None at present.
const LAYOUT = {};

// Copies of memory that the original never wrote: name, from, to. The world map that opens a new door
// and the area map do not set the scroll position of their background; drawing copies it to prevScrollX and prevScrollY.
// Its four pairs of sprites get only part of their fields. What they draw is in the picture.
const GARBAGE = [[/^(WorldMap|AreaMap)/, 0x34, 0x38], [/^WorldMap/, 0x40, 0x190]];

// Tasks in the order they run, with their memory.
function tasks(c) {
    const out = [];
    for (let t = c.u32(at('gTaskPtrs')); t !== 0x03000000 && out.length < 300; t = 0x03000000 + c.u16(t + 4)) {
        const off = c.u16(t + 6), ew = c.u16(t + 18) & 0x10, p = ew ? 0x02000000 + off * 4 : 0x03000000 + off;
        const local = c instanceof Core && t >= 0x03006F00;
        const size = !off ? 0 : local ? 0x58 : ew ? -(c.u32(p - 4) | 0) - 8 : -(c.u16(p - 2) << 16 >> 16) - 4;
        out.push({ t, main: c.u32(t + 8), dtor: c.u32(t + 12), prio: c.u16(t + 16), flags: c.u16(t + 18), p, size, local });
    }
    return out;
}

class Compare {
    constructor(ref, core) { this.r = ref; this.c = core; this.alias = new Map(); this.unset = new Map(); this.map = []; this.old = []; this.loose = new Map(); }
    // The same function? The node build merges functions with equal code, so names may differ,
    // but then always in the same way.
    sameFn(x, y) {
        if (!(x & 1) || x < 0x08000000 || x >= 0x08160000) return false;
        const a = codeAt.get(x - 1), b = fn(y);
        if (!a) return false;
        if (a === b) return true;
        if (!this.alias.has(a)) this.alias.set(a, b);
        return this.alias.get(a) === b;
    }
    samePtr(x, y) {
        if (!inHeap(x) || !inHeap(y)) return false;
        for (const [a, b, n] of this.map) if (x >= a && x < a + n && y === b + (x - a)) return true;
        // A pointer to a block that was freed since: the same one is meant if the blocks were a pair.
        for (const [a, b, n] of this.old) if (x >= a && x < a + n && y === b + (x - a)) return true;
        return false;
    }
    // Both point into the heap, but to blocks that were never a pair at the end of a frame. Left over
    // from a block that came and went within one, or wrong. Not a difference by itself: if the game
    // still used it, the fields that are compared would part. Counted by field, to be read by a person.
    loosePtr(x, y, field) {
        if (!inHeap(x) || !inHeap(y)) return false;
        this.loose.set(field, (this.loose.get(field) || 0) + 1);
        return true;
    }
    // An effect whose parent is gone: the game looks into the freed block whether to forget it, so what it finds
    // there depends on where the blocks lie. Only if no task of the original owns that block any more. Counted too.
    freed(x, label) {
        if (!inHeap(x) || tasks(this.r).some((t) => x === t.p)) return false;
        const field = label.replace(/#\d+/, '') + '.parent of a freed block';
        this.loose.set(field, (this.loose.get(field) || 0) + 1);
        return true;
    }
    // Words that differ between [a, a + n) there and [b, b + n) here.
    words(a, b, n, label, type, out, isTask) {
        const { r, c } = this, H = r.m.HEAPU32, O = c.m.HEAPU32, x0 = r.offset(a) >> 2, y0 = b >> 2;
        for (let i = 0; i < n >> 2; i++) {
            const x = H[x0 + i], y = O[y0 + i];
            if (x === y || this.sameFn(x, y) || this.samePtr(x, y)) continue;
            const at_ = type && fieldAt(type, i * 4);
            // Past the common part of an object the fields have no names here: two aligned heap addresses are a pointer.
            if ((!at_ || at_.size >= 4 || /^\+0x/.test(at_.name) && !(x & 3) && !(y & 3)) && this.loosePtr(x, y, label.replace(/#\d+/, '') + ' +0x' + (i * 4).toString(16))) continue;
            for (let k = 0; k < 4;) {
                const f = type ? fieldAt(type, i * 4 + k) : { name: '+0x' + (i * 4 + k).toString(16), size: 1 };
                const w = f.size === 4 ? 4 : f.size === 2 ? 2 : 1, bits = w === 4 ? 0xFFFFFFFF : (1 << w * 8) - 1;
                const p = (x >>> k * 8 & bits) >>> 0, q = (y >>> k * 8 & bits) >>> 0;
                if (p !== q && !(w === 4 && q === 0 && f.name === '.parent' && this.freed(p, label)) && !(w === 4 && this.loosePtr(p, q, (label + f.name).replace(/#\d+/, '').replace(/\[\d+\]/g, '[]')))) {
                    const e = { label, field: f.name, ref: p, ours: q, at: a + i * 4 + k };
                    if (isTask && r.m._gba_is_unset(e.at)) { const s = label + ' ' + f.name; this.unset.set(s, (this.unset.get(s) || 0) + 1); }
                    else out.push(e);
                }
                k += w;
            }
        }
    }
    // Everything that differs now, as a list of { label, field, ref, ours }.
    // A frame with more graphics than one VBlank can take costs the GBA another turn of its loop; ours takes them all
    // at once (no slowdown). Each turn exchanges the two buffers for effects per line, so ours follow. Counted.
    turn() {
        const { r, c } = this, A = at('gUnk_03002484'), B = at('gUnk_03002EAC'), p = r.u32(A), q = r.u32(B);
        if (p === q || c.u32(A) !== q || c.u32(B) !== p) return;
        c.m.HEAPU32[A >> 2] = p; c.m.HEAPU32[B >> 2] = q;
        this.loose.set('turns that only the GBA needed', (this.loose.get('turns that only the GBA needed') || 0) + 1);
    }
    state() {
        this.turn();
        const { r, c } = this, out = [], [A, ended] = running(r), [B, endedHere] = running(c);
        const before = this.map;
        this.map = [];
        const n = Math.min(A.length, B.length);
        let paired = A.length === B.length;
        for (let i = 0; i < n; i++) {
            const a = A[i], b = B[i];
            if (!(a.main === b.main || this.sameFn(a.main, b.main)) || a.prio !== b.prio) {
                out.push({ label: 'task ' + i, field: 'function', ref: (codeAt.get(a.main - 1) || '?') + ' ' + a.prio.toString(16), ours: fn(b.main) + ' ' + b.prio.toString(16) });
                paired = false;
                break;
            }
            this.map.push([a.t, b.t, 20]);
            if (a.p && a.size) this.map.push([a.p, b.p, a.size]);
        }
        const live = new Set(this.map.map((e) => e.join()));
        for (const e of before) if (!live.has(e.join())) this.old.unshift(e);
        if (this.old.length > 2000) this.old.length = 2000;
        if (A.length !== B.length) out.push({ label: 'tasks', field: 'number', ref: A.length, ours: B.length });
        const own = B.filter((b) => b.local).length, count = [r.u32(at('gNumTasks')) - ended, c.u32(at('gNumTasks')) + own - endedHere];
        if (count[0] !== count[1]) out.push({ label: 'gNumTasks', field: 'with ' + own + ' local ones', ref: count[0], ours: count[1] });
        for (const [name, a, size, type] of FIELDS.variables) if (!skipped(name)) this.words(a, a, size & ~3, name, type, out, false);
        const [nl, wrap, ours, len] = NO_LEVEL;
        for (let k = out.length; k--;) if (out[k].at >= ours && out[k].at < ours + len) out.splice(k, 1);
        if (A.some((e) => e.size && e.p < nl + len && e.p + e.size > nl)) this.reached = (this.reached || 0) + 1; // a task lies there in the original
        else if (!this.reached) {
            const from = out.length, lost = (x) => x >= wrap && x < wrap + len ? x - wrap + ours : x;
            this.words(nl, ours, len, 'gCurLevelInfo[0xFF]', 'struct LevelInfo', out, false);
            for (let k = out.length; k-- > from;) if (lost(out[k].ref) === out[k].ours) out.splice(k, 1);
        }
        if (paired) for (let i = 0; i < n; i++) {
            const a = A[i], b = B[i], name = codeAt.get(a.main - 1) || 'task';
            if (!(a.dtor === b.dtor || this.sameFn(a.dtor, b.dtor)) || (a.flags ^ b.flags) & ~0x10)
                out.push({ label: name, field: 'destructor or flags', ref: a.dtor + ' ' + a.flags, ours: b.dtor + ' ' + b.flags });
            if (!a.size || !b.p) continue;
            if (LAYOUT[name]) {
                for (const [from, to, n] of LAYOUT[name]) for (let k = 0; k < n; k++) {
                    const x = r.u8(a.p + from + k), y = c.u8(b.p + to + k), base = (a.p + from + k) & ~3;
                    if (x !== y && !r.m._gba_is_unset(a.p + from + k) && !this.sameFn(r.u32(base), c.u32(b.p + ((to + k) & ~3))) && !this.samePtr(r.u32(base), c.u32(b.p + ((to + k) & ~3))))
                        out.push({ label: name + '#' + i, field: '+0x' + (from + k).toString(16), ref: x, ours: y });
                }
                continue;
            }
            if (a.size !== b.size && !b.local) this.loose.set('task memory of another size: ' + name + ' ' + a.size + '/' + b.size, 1);
            const kind = r.u8(a.p), size = Math.min(a.size, b.size);
            const type = name === 'ObjectMain' ? 'struct Object' : kind === 3 && size === 0x48 ? 'struct EffectObject' : kind && kind < 5 && size >= 0x78 ? 'struct ObjectBase' : null;
            const from = out.length;
            this.words(a.p, b.p, size, name + '#' + i + (type === 'struct Object' ? ' (type ' + r.u8(a.p + 0x82) + ')' : ''), type, out, true);
            for (const [re, lo, hi] of GARBAGE) if (re.test(name))
                for (let k = out.length; k-- > from;) if (out[k].at >= a.p + lo && out[k].at < a.p + hi) out.splice(k, 1);
            // Bytes the original has not written since it made the task hold whatever was there before.
            for (let k = out.length; k-- > from;) {
                const at_ = out[k].at, theirs = b.p + at_ - a.p;
                let left = at_ >= a.p && at_ + 4 <= a.p + size;
                for (let i = 0; left && i < 4; i++) if (r.u8(at_ + i) !== c.u8(theirs + i) && !r.m._gba_is_unset(at_ + i)) left = false;
                if (left) { this.leftovers = (this.leftovers || 0) + 1; out.splice(k, 1); }
            }
        }
        return out;
    }
    // Bytes of video memory, palettes, sprites and registers that differ: equal means the same picture.
    // A new task's memory still holds what was there before. The game sometimes reads it, ours is
    // cleared. Gives ours the same bytes, so that one run can go on past that; call after state().
    follow() {
        const { r, c } = this, now = new Set();
        for (const [a, b, size] of this.map) {
            const key = a + ',' + b + ',' + size;
            now.add(key);
            if (size === 20 || this.known && this.known.has(key)) continue;
            // Never past the end of our block: node packs one structure tighter. Then not at all.
            const own = b >>> 24 === 2 ? -(c.u32(b - 4) | 0) - 8 : -(c.u16(b - 2) << 16 >> 16) - 4;
            if (own !== size) continue;
            for (let i = 0; i < size; i++) if (r.m._gba_is_unset(a + i)) c.m.HEAPU8[b + i] = r.u8(a + i);
        }
        this.known = now;
    }
    picture() {
        const { r, c } = this, out = [];
        // Tile maps of layers that are switched off. In a room without a second layer the game copies
        // its map from an address without memory, and what arrives there depends on the hardware.
        const on = r.u16(0x04000000) >> 8, off = [], used = [];
        for (let b = 0; b < 4; b++) { const v = r.u16(0x04000008 + b * 2), s = (v >> 8 & 31) * 0x800, n = [1, 2, 2, 4][v >> 14] * 0x800; (on >> b & 1 ? used : off).push([s, s + n]); }
        // Layers that are on, in the text modes: which 32 bytes of video memory the rows on the screen use.
        let tiles = null;
        const inTiles = (a) => {
            if (!tiles) {
                tiles = new Set();
                const mode = r.u16(0x04000000) & 7;
                for (let b = 0; b < 4; b++) if (on >> b & 1) {
                    const v = r.u16(0x04000008 + b * 2), base = (v >> 2 & 3) * 0x4000, wide = v >> 7 & 1, s = (v >> 8 & 31) * 0x800, n = [1, 2, 2, 4][v >> 14] * 0x800, up = r.u16(at('gBgScrollRegs') + b * 4 + 2) >> 3;
                    if (mode && b > 1) { tiles = { has: () => true }; return true; }
                    for (let i = 0; i < n; i += 2) {
                        if (n === 0x800 && ((i >> 6) - up & 31) > 20) continue; // rows below the screen
                        const at_ = base + (r.u16(0x06000000 + s + i) & 0x3FF) * (wide ? 64 : 32); tiles.add(at_ >> 5); if (wide) tiles.add((at_ >> 5) + 1); }
                }
            }
            return tiles.has(a >> 5);
        };
        const inMap = (a) => used.some(([s, e]) => a >= s && a < e);
        // Garbage in a map of a layer that was switched off stays there; nothing shows it later either.
        const LEFT = [0xE800, 0xF000];
        // Faded to one colour completely: every layer and the backdrop, no windows. Nothing in video memory shows.
        const bld = r.u16(0x04000050), plain = (bld & 0xBF) === 0xBF && !(r.u16(0x04000000) & 0xE000) && (r.u16(0x04000054) & 31) >= 16;
        const hidden = (a) => plain || off.some(([s, e]) => a >= s && a < e) && !inMap(a) || a >= LEFT[0] && a < LEFT[1] && !inMap(a) && !inTiles(a);
        const REGS = [[0, 2], [8, 0x40], [0x40, 0x4C], [0x50, 0x56]];
        for (const [name, a, n] of [['vram', 0x06000000, 0x18000], ['palettes', 0x05000000, 0x400], ['sprites', 0x07000000, 0x400]]) {
            const x = r.m.HEAPU32.subarray(r.offset(a) >> 2, (r.offset(a) + n) >> 2), y = c.m.HEAPU32.subarray(a >> 2, (a + n) >> 2);
            let d = 0, first = -1;
            for (let i = 0; i < x.length; i++) if (x[i] !== y[i] && !(name === 'vram' && hidden(i * 4))) { if (!d++) first = i * 4; }
            if (d) out.push(name + ': ' + d + ' words, first at 0x' + first.toString(16));
        }
        // An effect that writes a scroll register before every line leaves the last line's value there.
        // This run does not draw lines, so it has another one.
        const perLine = (r.u16(0x040000BA) & 0xB000) === 0xA000;
        for (const [b, e] of REGS) for (let a = b; a < e; a += 2)
            if (!(perLine && a >= 0x10 && a < 0x20) && r.u16(0x04000000 + a) !== c.u16(0x04000000 + a)) out.push('register ' + a.toString(16) + ': ' + r.u16(0x04000000 + a).toString(16) + ' / ' + c.u16(0x04000000 + a).toString(16));
        return out;
    }
}
module.exports = { Ref, Compare, ourFrame, tasks, at, where, codeAt, code, fieldAt, FIELDS, SKIP, FRAME_CYCLES, LOOP, EXEC };
