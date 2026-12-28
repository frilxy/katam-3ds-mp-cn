// Loads build/core/katam-core.js and wraps it. One Core is one console.
'use strict';
const fs = require('fs'), path = require('path');
const watchdog = require('./watchdog.js');
const ROOT = path.resolve(__dirname, '../../..');
const OUT = path.resolve(process.env.KATAM_CORE || path.join(ROOT, 'build/core')); // the build to test
const LEAN = process.env.SNAP === 'lean';
const create = require(path.join(OUT, 'katam-core.js'));
const REGION = { ewram: [0x02000000, 0x40000], iwram: [0x03000000, 0x8000], io: [0x04000000, 0x400],
    pltt: [0x05000000, 0x400], vram: [0x06000000, 0x18000], oam: [0x07000000, 0x400], sram: [0x09000000, 0x10000] };

// EDGES=<folder>, with the build of "make cover": keeps which edges of the game's code ran. See ../tools/cover.py.
const covered = [];
if (process.env.EDGES) process.on('exit', () => {
    const all = Buffer.alloc(0x80000);
    for (const c of covered) for (let i = 0, p = c.m._CoverMap(); i < all.length; i++) all[i] |= c.m.HEAPU8[p + i];
    if (covered.length) fs.writeFileSync(path.join(process.env.EDGES, process.pid + '.bin'), all);
});

let rom;
class Core {
    static async open(sram, log, options) {
        const c = new Core();
        c.log = [];
        c.m = await create({ ...options, log: (s) => { c.log.push(s); if (log) log(s); } });
        rom = rom || fs.readFileSync(process.env.KATAM_ROM || path.join(ROOT, 'third_party/katam/baserom.gba'));
        c.m.HEAPU8.set(rom, 0x08000000);
        const p = sram ? c.m._malloc(sram.length) : 0;
        if (sram) c.m.HEAPU8.set(sram, p);
        c.m._NodeBoot(rom.length, p, sram ? sram.length : 0);
        c.keys = c.m._malloc(8);
        if (process.env.EDGES && c.m._CoverMap) covered.push(c);
        return c;
    }
    // colours: of the Kirbys in the four slots, 0xFF = the slot's own. COLOURS=13,3,255,3 for all sessions that say nothing about it.
    start(mask, slot, seed, colours = process.env.COLOURS && process.env.COLOURS.split(',').map(Number)) {
        const p = colours ? this.m._malloc(4) : 0;
        if (p) this.m.HEAPU8.set(colours, p);
        this.m._KatamStartSession(mask, slot, seed, p);
    }
    frame(k, cpu = 0, flags = 1) {
        const h = this.m.HEAPU16, p = this.keys >> 1;
        for (let i = 0; i < 4; i++) h[p + i] = k[i] || 0;
        watchdog(this.calls = (this.calls || 0) + 1);
        this.m._KatamFrame(this.keys, cpu, flags);
    }
    hash() {
        const n = this.m._KatamHashRegionCount();
        this.hp = this.hp || this.m._malloc(8 + 4 * n);
        this.m._NodeHash(this.hp);
        const w = this.m.HEAPU32.subarray(this.hp >> 2, (this.hp >> 2) + 2 + n);
        return { total: (BigInt(w[1]) << 32n | BigInt(w[0])).toString(16).padStart(16, '0'), regions: [...w.subarray(2)] };
    }
    // SNAP=lean, with a LEAN=1 build: by katam_lean.c. Not for tests that compare the bytes of two snapshots.
    save(p) {
        if (LEAN) { p = p || this.m._calloc(1, this.m._KatamStateSize() + 64); this.m._NodeLeanSave(p); return p; }
        p = p || this.m._malloc(this.m._KatamStateSize()); this.m._KatamStateSave(p); return p;
    }
    load(p) { if (LEAN) this.m._NodeLeanLoad(p); else this.m._KatamStateLoad(p); }
    bytes(name) { const [a, n] = REGION[name]; return this.m.HEAPU8.subarray(a, a + n); }
    u8(a) { return this.m.HEAPU8[a]; }
    u16(a) { return this.m.HEAPU16[a >> 1]; }
    u32(a) { return this.m.HEAPU32[a >> 2]; }
    ppm(file) {
        const p = this.m._NodeFramebuffer(), s = this.m.HEAPU8, d = Buffer.alloc(240 * 160 * 3);
        for (let i = 0; i < 240 * 160; i++) for (let j = 0; j < 3; j++) d[i * 3 + j] = s[p + i * 4 + j];
        fs.writeFileSync(file, Buffer.concat([Buffer.from('P6\n240 160\n255\n'), d]));
    }
}

// Random but plausible play for one slot: mostly walking right or left, jumping, inhaling, doors.
function player(seed) {
    let x = (seed * 2654435761 + 12345) >>> 0 || 1, left = 0, k = 0;
    const r = (n) => { x ^= x << 13; x >>>= 0; x ^= x >>> 17; x ^= x << 5; x >>>= 0; return x % n; };
    return () => {
        if (left-- <= 0) {
            const d = [0x10, 0x10, 0x10, 0x20, 0x20, 0x40, 0x80, 0][r(8)];
            k = d | [0, 1, 1, 2, 2, 3][r(6)] | (r(5) === 0 ? 0x10 : 0);
            if (r(400) === 0) k = 8; // Start: pause
            if (r(300) === 0) k = 4; // Select: phone
            left = k & 1 && r(2) ? r(8) + 2 : r(40) + 2;
        }
        return k;
    };
}
function players(seed) { const p = [0, 1, 2, 3].map((i) => player(seed * 16 + i + 1)); return () => p.map((f) => f()); }

// Buttons for one person from the title screen on: Start and A often, then play.
function offline(seed) {
    const p = player(seed * 16 + 1); let f = 0;
    return () => { const k = p(); f++; return [f < 1500 ? (f % 40 < 4 ? (f % 80 < 40 ? 8 : 1) : 0) : k, 0, 0, 0]; };
}
// Which slots the CPU plays: changes now and then. Seed 0: never.
function cpuPlan(seed) {
    let x = seed * 6007 + 5, m = 0, f = 0;
    return () => {
        if (seed && f++ % 900 === 899) { x = (Math.imul(x, 1103515245) + 12345) & 0x7fffffff; m = x >> 12 & 15; }
        return m;
    };
}
// Static memory of the program itself (not the GBA's) that differs, by variable.
function staticDiff(a, b) {
    const out = new Map(), map = fs.readFileSync(path.join(OUT, 'katam-core.map'), 'latin1').split('\n');
    for (const l of map) {
        const m = /^\s*([0-9a-f]+)\s+[0-9a-f]+\s+([0-9a-f]+)\s+(\S.*)$/.exec(l);
        if (!m) continue;
        const at = parseInt(m[1], 16), n = parseInt(m[2], 16);
        if (at < 0x0A000000 || !n || !/\.o:\(/.test(m[3])) continue;
        let d = 0;
        for (let i = at; i < at + n; i++) d += a.m.HEAPU8[i] !== b.m.HEAPU8[i];
        if (d) out.set(m[3].replace(/.*\//, ''), d);
    }
    return [...out].map(([k, d]) => k + ' ' + d + ' bytes');
}

// Every place a door leads to: [room, x, y].
function doors(c) {
    const out = new Map(), PROPS = 0x089331ac, MAPS = 0x08d63330;
    for (let r = 0; r < 0x400; r++) {
        const map = c.u32(MAPS + 4 * c.u16(PROPS + r * 0x28 + 0x1a)) >>> 0;
        if (map < 0x08000000 || map >= 0x09000000) continue;
        let p = c.u32(map + 4);
        for (let n = 0; n < 500 && p >= 0x08000000 && p < 0x09000000; n++) {
            const t = c.u8(p), len = c.u16(p + 4);
            if (t < 1 || t > 3 || !len) break;
            if (t === 3) out.set([c.u16(p + 8), c.u8(p + 10), c.u8(p + 11)].join(), [c.u16(p + 8), c.u8(p + 10), c.u8(p + 11)]);
            p += len;
        }
    }
    return [...out.values()].sort((a, b) => a[0] - b[0] || a[1] - b[1] || a[2] - b[2]);
}
// Sends Kirbys through random doors so that a short run sees much of the game.
function tourist(seed, list) {
    let x = seed * 7919 + 1, want = [], f = 0;
    const r = (n) => { x = (Math.imul(x, 1103515245) + 12345) & 0x7fffffff; return (x >> 8) % n; };
    return (cores) => {
        if (f++ % 600 === 0) {
            const all = r(3) > 0, d = list[r(list.length)];
            want = [0, 1, 2, 3].map(() => all ? d : list[r(list.length)]);
        }
        want.forEach((d, i) => { if (d) { let ok; for (const c of cores) ok = c.m._NodeWarp(i, ...d); if (ok) want[i] = null; } });
    };
}

// Name of the variable at an address, from the game's symbol table.
let syms;
function symbol(a) {
    if (!syms) {
        syms = require('child_process').execFileSync('/usr/bin/env', ['arm-none-eabi-nm', '-n',
            path.join(ROOT, 'third_party/katam/katam.elf')], { maxBuffer: 1 << 26,
            env: { ...process.env, PATH: process.env.PATH + ':/opt/devkitpro/devkitARM/bin' } }).toString().split('\n')
            .map((l) => l.split(' ')).filter((l) => /^0[23]/.test(l[0]) && !/^\$|^\./.test(l[2] || '$'))
            .map((l) => [parseInt(l[0], 16), l[2]]);
    }
    let lo = 0, hi = syms.length;
    while (lo + 1 < hi) { const m = (lo + hi) >> 1; if (syms[m][0] <= a) lo = m; else hi = m; }
    return syms[lo][1] + '+0x' + (a - syms[lo][0]).toString(16);
}
// Name of the function a task runs, from the function table of the build. Every build numbers them in its own way:
// whoever opens another one (ppu/test/wide.js) calls fnTable() with the text of its table.
let fns;
function fnTable(text) { fns = null; fnText = text; }
let fnText;
function fn(i) {
    if (!fns) {
        fns = new Map();
        for (const l of (fnText ? fnText() : fs.readFileSync(path.join(OUT, 'table.txt'), 'latin1')).split('\n')) {
            const m = /^\s*(\d+)\s+-> (\w+)/.exec(l);
            if (m) fns.set(+m[1], m[2]);
        }
    }
    return fns.get(i) || 'fn' + i;
}
// Every task in the order it runs: address, function, priority, and its struct.
function tasks(c) {
    const out = [];
    for (let t = c.u32(0x03002560); t !== 0x03000000 && out.length < 200; t = 0x03000000 + c.u16(t + 4)) {
        const off = c.u16(t + 6), ew = c.u16(t + 18) & 0x10, p = ew ? 0x02000000 + off * 4 : 0x03000000 + off;
        const size = !off ? 0 : t >= 0x03006F00 ? 0x58 : ew ? -(c.u32(p - 4) | 0) - 8 : -(c.u16(p - 2) << 16 >> 16) - 4;
        out.push({ t, main: c.u32(t + 8), prio: c.u16(t + 16), p, size });
    }
    return out;
}
// The program with a hook on every memory access is made from the other one. An older one is an older game.
function scanFile(scan = path.join(OUT, 'katam-scan.wasm'), of = path.join(OUT, 'katam-core.wasm')) {
    if (fs.statSync(scan).mtimeMs < fs.statSync(of).mtimeMs) throw new Error(`${scan} is older than ${path.basename(of)}: build it again`);
    return fs.readFileSync(scan);
}
module.exports = { offline, cpuPlan, staticDiff, tasks, fn, fnTable, doors, tourist, Core, players, player, symbol, scanFile, REGION, ROOT, OUT };
