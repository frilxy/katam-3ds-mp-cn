// One console with the wide view under node, on top of port/core/tests/core.js.
// With SCAN=1 every load and store is checked: a 3DS stops the program when it reads outside the
// memory that the GBA has, where a GBA just answers. See port/core/tests/memory.js.
'use strict';
const fs = require('fs'), path = require('path');
const ROOT = path.resolve(__dirname, '../../..');
const core = require(path.join(ROOT, 'port/core/tests/core.js'));
const BUILD = path.join(ROOT, process.env.WIDE_BUILD || 'build/ppu/wide');
const create = require(path.join(BUILD, 'katam-wide.js'));
// Its function numbers are not those of build/core. The table is made when the first name is asked for.
core.fnTable(() => {
    const wasm = fs.readdirSync(BUILD).filter((f) => /^katam-(wide|screens)\.wasm$/.test(f)).map((f) => path.join(BUILD, f))[0], tool = path.join(ROOT, 'third_party/katam-port/tools/resolve_fnptr.py');
    return require('child_process').execFileSync('python3', [tool, wasm, ...Array.from({ length: 4000 }, (_, i) => i + 1)], { encoding: 'latin1', maxBuffer: 1 << 26 });
});
const REASON = ['ok', 'off', 'room', 'screen', 'trouble'];

const TOP = [0, 0, 0x02040000, 0x03008000, 0x04001000, 0x05001000, 0x06018000, 0x07001000, 0x09000000, 0x09020000];
const NO_LEVEL = [0x0203B590, 0x0203BBF8]; // see memory.js
let calls = 0;
function scan(c) {
    const hits = new Map();
    let ready = false;
    Error.stackTraceLimit = 20;
    const check = (write) => (id, bytes, offset, ptr) => {
        const a = (ptr >>> 0) + offset, r = a >>> 24;
        if (++calls && (a >= 0x0A000000 || !ready)) return ptr;
        const readOnly = r === 8 || a >= NO_LEVEL[0] && a < NO_LEVEL[1];
        if (r > 1 && a + bytes <= TOP[r] && !(write && readOnly)) return ptr;
        if (write && a < 0x4000 && (c.calls || 0) < 300 && / RunTransfer |\.RunTransfer /.test(new Error().stack)) return ptr;
        if (!hits.has(id)) hits.set(id, (write ? 'write' : 'read') + ' of ' + bytes + ' at 0x' + a.toString(16) + ' in ' +
            [...new Set([...new Error().stack.matchAll(/at (?:\S+\.)?(\w+) \(wasm/g)].map((m) => m[1]))].slice(0, 5).join(' < ') + ', room ' + c.room());
        return ptr;
    };
    const hooks = { load_ptr: check(false), store_ptr: check(true) };
    process.on('exit', () => {
        for (const h of hits.values()) console.log('  ' + h);
        console.log(hits.size ? 'FAIL' : 'ok', 'memory:', calls, 'accesses,', hits.size, 'places outside');
        if (hits.size) process.exitCode = 1;
    });
    const wasm = new WebAssembly.Module(core.scanFile(path.join(BUILD, 'katam-wide-scan.wasm'), path.join(BUILD, 'katam-wide.wasm')));
    return { begin: () => { ready = true; }, options: { instantiateWasm: (imports, done) => {
        for (const { module, name } of WebAssembly.Module.imports(wasm)) {
            if (hooks[name]) imports[module][name] = hooks[name];
            else if (imports[module][name] === undefined) imports[module][name] = (id, v) => v;
        }
        WebAssembly.instantiate(wasm, imports).then((i) => done(i));
        return {};
    } } };
}

class Wide extends core.Core {
    static async open(on = 1, save = null) {
        const c = new Wide(), s = process.env.SCAN ? scan(c) : null;
        c.m = await create({ ...(s && s.options), log: (t) => { if (process.env.LOG) console.log(t); } });
        const rom = fs.readFileSync(process.env.KATAM_ROM || path.join(ROOT, 'third_party/katam/baserom.gba'));
        c.m.HEAPU8.set(rom, 0x08000000);
        c.m._WideTestInit(on);
        c.m._WideTestRule(process.env.ORIGINAL ? 0 : 1); // ORIGINAL=1: the game creates and removes objects by the original view
        const at = save ? c.m._malloc(save.length) : 0;
        if (save) c.m.HEAPU8.set(save, at);
        c.m._NodeBoot(rom.length, at, save ? save.length : 0);
        c.keys = c.m._malloc(8);
        c.at = c.m._malloc(4);
        if (s) s.begin();
        return c;
    }
    picture() {
        const p = this.m._WideTestPicture() >> 2, w = this.m.HEAP32;
        return { pixels: w[p], width: w[p + 1], height: w[p + 2], stride: w[p + 3], left: w[p + 4], top: w[p + 5], reason: REASON[w[p + 6]] };
    }
    stats() {
        const p = this.m._WideTestStats() >> 2, w = [...this.m.HEAP32.subarray(p, p + 26)];
        return { wide: w[0], classic: w[1], why: w.slice(2, 10), sprites: w[12], culled: w[13], fromRom: w[14],
            wrong: w.slice(15, 23).map((v) => (v >>> 0).toString(16)).join(' '), tiles: w.slice(23, 26) };
    }
    // Differing pixels of the original view, without background and display; -1: not wide.
    compare() { const n = this.m._WideTestCompare(this.at), v = this.m.HEAP32[this.at >> 2]; return { n, x: v & 0xffff, y: v >> 16 }; }
    room() { return this.u16(0x02023530 + this.u8(0x0203AD3C) * 0x668 + 0x5F8); }
    rgb(pixels, w, h, stride = w) { // BGR555 to 24 bit
        const d = Buffer.alloc(w * h * 3), s = this.m.HEAPU16;
        for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
            const c = s[(pixels >> 1) + y * stride + x];
            for (let k = 0; k < 3; k++) { const v = c >> 5 * k & 31; d[(y * w + x) * 3 + k] = v << 3 | v >> 2; }
        }
        return d;
    }
    write(file, pixels, w, h, s = w) { fs.writeFileSync(file, Buffer.concat([Buffer.from(`P6\n${w} ${h}\n255\n`), this.rgb(pixels, w, h, s)])); }
}
// A frame without a picture leaves out the list of sprites for OAM ("The game displays a sprite" in ppu_wide_game.c): the list,
// the places in it, and OAM itself until the next frame with a picture. wide_unread.js proves that nothing reads them.
const LEFT_OUT = [[0x030031C0, 0x400], [0x030035F0, 0x80]], OAM = [0x07000000, 0x400];
function offset(at) { // in a snapshot
    let o = 0;
    for (const [base, size] of Object.values(core.REGION)) { if (at >= base && at < base + size) return o + at - base; o += size; }
}
// Whether two snapshots (Buffers) are equal but for that: the place of the first difference, or -1. drawn: the last frame had a picture, so OAM counts.
// SPOIL=address: a control for any test, this byte of the second one is wrong.
function differs(a, b, drawn = true) {
    const spoil = Number(process.env.SPOIL || 0), skip = (drawn ? LEFT_OUT : [...LEFT_OUT, OAM]).map(([at, n]) => [offset(at), n]);
    if (spoil) (b = Buffer.from(b))[offset(spoil)] ^= 1;
    let from = 0;
    for (const [at, n] of [...skip, [a.length, 0]]) {
        if (a.compare(b, from, at, from, at)) { while (a[from] === b[from]) from++; return from; }
        from = at + n;
    }
    return -1;
}
module.exports = { ...core, Wide, ROOT, LEFT_OUT, OAM, offset, differs };
