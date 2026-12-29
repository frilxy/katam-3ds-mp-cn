// Which bytes of the ROM the menu's music and sounds are made from (port/ctr/menu_sound.c).
//   node ranges_sound.js ROM WASM OUT    writes them as lines "offset size". WASM: the core of `make -C port/ctr
//                                        soundhost` after wasm-opt --instrument-memory
//   node ranges_sound.js ROM             with everything else in the ROM overwritten every sample must be the same
'use strict';
const fs = require('fs'), path = require('path'), ROOT = path.resolve(__dirname, '../..');
const [, , file, wasm, out] = process.argv;
process.env.KATAM_ROM = path.resolve(file);
process.env.KATAM_CORE = path.join(ROOT, 'build/game3ds/host');
const { Core } = require(ROOT + '/port/core/tests/core.js');
const ROM = 0x08000000, SIZE = 0x1000000, MUSIC = 12000, OTHER = 600; // blocks; the music goes round in less than half of it

const SOUNDS = /typedef enum \{([^}]*)\} MenuSound;/.exec(fs.readFileSync(path.join(__dirname, '../source/app.h'), 'utf8'))[1].split(',').length - 1; // all of them, without MENU_SOUNDS

function play(c, take) {
    const m = c.m, ptr = m._malloc(4);
    if (!m._app_menu_sound_begin(ROM, SIZE)) throw new Error('the sound does not begin');
    for (let s = 0; s < SOUNDS; s++) {
        m._app_menu_sound_play(s);
        for (let f = 0, n; f < (s ? OTHER : MUSIC) && (n = m._app_menu_sound_block(ptr)); f++) take(s, m.HEAPU8.subarray(m.HEAPU32[ptr >> 2], m.HEAPU32[ptr >> 2] + 4 * n));
    }
}

(async () => {
    if (out) {
        const seen = new Uint8Array(SIZE);
        let on = false;
        const load = (id, bytes, offset, ptr) => {
            const a = (ptr >>> 0) + offset - ROM;
            if (on && a >= 0 && a < SIZE) seen.fill(1, a, a + bytes);
            return ptr;
        };
        const c = await Core.open(null, null, { instantiateWasm: (imports, done) => {
            const w = new WebAssembly.Module(fs.readFileSync(wasm));
            for (const { module, name } of WebAssembly.Module.imports(w))
                if (imports[module][name] === undefined) imports[module][name] = name === 'load_ptr' ? load : /_ptr$/.test(name) ? (id, bytes, offset, ptr) => ptr : (id, v) => v;
            WebAssembly.instantiate(w, imports).then((i) => done(i));
            return {};
        } });
        on = true;
        play(c, () => {});
        const lines = [];
        for (let i = 0; i < SIZE; i++) {
            const from = i;
            while (i < SIZE && seen[i]) i++;
            if (i > from) lines.push(from + ' ' + (i - from));
        }
        fs.writeFileSync(out, lines.join('\n') + '\n');
        process.exit(0);
    }
    const table = fs.readFileSync(path.join(__dirname, '../source/rom_ranges.c'), 'utf8'), keep = [];
    for (const [, body] of table.matchAll(/RomRange \w+\[\] = \{(.*?)\};/gs)) for (const [, a, n] of body.matchAll(/\{(0x\w+), (0x\w+)\}/g)) keep.push([+a, +n]);
    const a = await Core.open(), b = await Core.open(), rom = Buffer.from(b.m.HEAPU8.slice(ROM, ROM + SIZE));
    b.m.HEAPU8.fill(0xA5, ROM, ROM + SIZE);
    for (const [at, n] of keep) b.m.HEAPU8.set(rom.subarray(at, at + n), ROM + at);
    const all = Array.from({ length: SOUNDS }, () => []);
    let i = Array(SOUNDS).fill(0), bad = 0;
    play(a, (s, v) => all[s].push(Buffer.from(v)));
    play(b, (s, v) => { const w = all[s][i[s]++]; bad += !w || !w.equals(Buffer.from(v)); });
    const ok = keep.length > 0 && !bad && all.every((v, s) => v.length && v.length === i[s]);
    console.log(ok ? 'menu sounds: the same without the ROM outside the table,' : 'FAIL menu sounds: not the same without the ROM outside the table,', all.map((v) => v.length).join(' '), 'blocks,', bad, 'differ');
    process.exit(ok ? 0 : 1);
})();
