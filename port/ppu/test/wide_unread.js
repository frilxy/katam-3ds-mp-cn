// Proves that nobody reads the list of sprites and OAM that a frame without a picture leaves behind (see "The game displays
// a sprite" in ppu_wide_game.c). In front of any test that opens a Wide, for the scenes of that test:
//   WIDE_BUILD=<folder> node -r ./port/ppu/test/wide_unread.js port/core/tests/wide_goal.js
// Beside the test's first console, which always makes the list, runs a second one with a hook on every load and store. Before
// each frame it gets the state of the first, but with random bytes in all places that were not written since they were left
// out; four of five frames it plays without a picture. A load of such a byte is a reader. After the frame both states have to be
// equal but for these bytes, and the checksum that consoles compare has to be the same with random bytes in them.
// MORE=address: a control, this byte counts as left out as well. 0x02020F06 is the picture of the first Kirby.
// LATE=1: the second console counts the sprites in every frame and makes the list at the end, as when a menu opens in that
// frame. Then OAM has to be the same as well.
'use strict';
const fs = require('fs'), path = require('path');
const { Wide, ROOT, LEFT_OUT, OAM, offset } = require('./wide.js');
const BUILD = path.join(ROOT, process.env.WIDE_BUILD || 'build/ppu/wide'), MORE = Number(process.env.MORE || 0), LATE = !!process.env.LATE;
const PLACES = [...LEFT_OUT, OAM];
if (MORE) PLACES.push([MORE, 1]);
// It turns the list upside down in place (DarkMindForm2FlipSprites(), compiled into this one): what it reads goes back to
// where it was, and nowhere else.
const TURNS = /DarkMindForm2FlipSprites|^sub_0811370C$/;
const total = { frames: 0, without: 0, menus: 0, reads: 0, turned: 0, hashes: 0 }, readers = new Map(), wrong = [], old = new Uint8Array(0x8000 + 0x400 + 1);
const slot = (a) => a >= 0x03000000 && a < 0x03008000 ? a - 0x03000000 : MORE && a === MORE ? 0x8400 : a >= 0x07000000 && a < 0x07000400 ? a - 0x07000000 + 0x8000 : -1;
let active = false, seed = 1;
const random = () => (seed = Math.imul(seed, 1103515245) + 12345 & 0x7fffffff) >>> 12;
Error.stackTraceLimit = 20;

function touch(write, bytes, a) {
    const s = slot(a);
    if (!active || s < 0) return;
    for (let i = s; i < s + bytes && i < old.length; i++) if (old[i]) {
        if (write) { old[i] = 0; continue; }
        const names = [...new Error().stack.matchAll(/at (?:\S+\.)?(\w+) \(wasm/g)].map((m) => m[1]);
        if (TURNS.test(names[0])) { total.turned++; continue; }
        total.reads++;
        readers.set(names.slice(0, 4).join(' < '), a.toString(16));
    }
}
let file;
function scanned() {
    if (!file) {
        const made = path.join(BUILD, `katam-unread-${process.pid}.wasm`); // several of these tests run at once
        const plain = ['katam-screens.wasm', 'katam-wide.wasm'].map((n) => path.join(BUILD, n)).find((n) => fs.existsSync(n));
        const emcc = require('child_process').execSync('command -v emcc').toString().trim();
        require('child_process').execFileSync(path.join(path.dirname(fs.realpathSync(emcc)), '../libexec/binaryen/bin/wasm-opt'), ['--llvm-memory-copy-fill-lowering',
            '--instrument-memory', '--enable-bulk-memory', '--enable-nontrapping-float-to-int', '--enable-sign-ext', '--enable-mutable-globals', '-g', plain, '-o', made]);
        file = new WebAssembly.Module(fs.readFileSync(made));
        fs.unlinkSync(made);
    }
    const hooks = { load_ptr: (id, n, o, p) => { touch(false, n, (p >>> 0) + o); return p; }, store_ptr: (id, n, o, p) => { touch(true, n, (p >>> 0) + o); return p; } };
    return { instantiateWasm: (imports, done) => {
        for (const { module, name } of WebAssembly.Module.imports(file)) {
            if (hooks[name]) imports[module][name] = hooks[name];
            else if (imports[module][name] === undefined) imports[module][name] = (id, v) => v;
        }
        WebAssembly.instantiate(file, imports).then((i) => done(i));
        return {};
    } };
}

const open = Wide.open;
let first = true;
Wide.open = async function (...args) {
    const c = await open.apply(this, args);
    if (!first) return c;
    first = false;
    const create = require(path.join(BUILD, 'katam-wide.js')), s = Object.assign(new Wide(), { m: await create({ ...scanned(), log() {} }) });
    s.m.HEAPU8.set(c.m.HEAPU8.subarray(0x08000000, 0x09000000), 0x08000000);
    s.m._WideTestInit(1);
    s.m._WideTestRule(process.env.ORIGINAL ? 0 : 1);
    s.m._NodeBoot(0x1000000, 0, 0);
    s.keys = s.m._malloc(8);
    if (LATE) s.m._WideTestAlwaysList(2);
    c.m._WideTestAlwaysList(1);
    const size = c.m._KatamStateSize(), pc = c.save(), ps = s.save(), frame = c.m._KatamFrame, bytes = (x, p) => x.m.HEAPU8.subarray(p, p + size);
    c.m._KatamFrame = (keys, cpu, flags) => {
        const without = LATE || random() % 5 !== 0;
        c.m._KatamStateSave(pc);
        bytes(s, ps).set(bytes(c, pc));
        for (const [at, n] of PLACES) for (let i = 0; i < n; i++) if (old[slot(at + i)]) s.m.HEAPU8[ps + offset(at + i)] = random();
        s.m._KatamStateLoad(ps);
        s.m.HEAPU8.set(c.m.HEAPU8.subarray(keys, keys + 8), s.keys);
        active = !LATE;
        s.m._KatamFrame(s.keys, cpu, without ? 1 : 0);
        active = false;
        frame(keys, cpu, flags);
        c.m._KatamStateSave(pc);
        s.m._KatamStateSave(ps);
        total.frames++;
        const a = Buffer.from(bytes(c, pc)), b = Buffer.from(bytes(s, ps)), o = offset(0x07000000);
        // Was the list left out? Then all of it is old, not only what happens to differ.
        if (LATE && !a.subarray(o, o + 0x400).equals(b.subarray(o, o + 0x400)) && wrong.length < 5) wrong.push(`frame ${total.frames}, room ${c.room()}: OAM differs`);
        const left = without && !a.subarray(o, o + 0x400).equals(b.subarray(o, o + 0x400));
        total.without += left;
        total.menus += without && !!(c.u32(0x03002440) & 0x400);
        for (const [at, n] of PLACES) for (let i = 0; i < n; i++) {
            const p = offset(at + i), k = slot(at + i);
            if (left || a[p] !== b[p]) old[k] = 1;
            b[p] = a[p];
        }
        if (!a.equals(b) && wrong.length < 5) {
            let p = 0;
            while (a[p] === b[p]) p++;
            wrong.push(`frame ${total.frames}: the state differs at snapshot offset 0x${p.toString(16)}`);
        }
        if (left && total.frames % 8 === 0) {
            for (const [at, n] of PLACES) for (let i = 0; i < n; i++) s.m.HEAPU8[at + i] = random();
            total.hashes++;
            if (c.hash().total !== s.hash().total && wrong.length < 5) wrong.push(`frame ${total.frames}: the checksum covers these bytes`);
        }
    };
    return c;
};
process.on('exit', () => {
    for (const [who, at] of readers) console.log(`  read at ${at} by ${who}`);
    for (const w of wrong) console.log('  ' + w);
    const ok = !readers.size && !wrong.length && (LATE || total.without > 0);
    console.log(ok ? 'ok' : 'FAIL', `unread: ${total.frames} frames, ${total.without} without the list, ${total.menus} with a menu, ${total.reads} reads, ${total.turned} while the list is turned, ${total.hashes} checksums`);
    if (!ok) process.exitCode = 1;
});
