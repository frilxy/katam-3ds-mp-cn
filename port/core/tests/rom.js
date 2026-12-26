// The ROM image after boot against the cartridge. Only pointers to functions may differ, and each
// must have become this build's version of the same function. Also looks for any left behind.
//   node rom.js
'use strict';
const fs = require('fs'), path = require('path');
const { Core, fn, ROOT } = require('./core.js');
const katam = path.join(ROOT, 'third_party/katam');

// Functions and data objects of the original program, by address.
function symbols() {
    const d = fs.readFileSync(path.join(katam, 'katam.elf')), out = { fns: new Map(), data: [] };
    const sh = (i) => d.readUInt32LE(0x20) + i * d.readUInt16LE(0x2E);
    for (let i = 0; i < d.readUInt16LE(0x30); i++) {
        if (d.readUInt32LE(sh(i) + 4) !== 2) continue;
        const off = d.readUInt32LE(sh(i) + 16), size = d.readUInt32LE(sh(i) + 20), str = d.readUInt32LE(sh(d.readUInt32LE(sh(i) + 24)) + 16);
        for (let at = off; at < off + size; at += 16) {
            const n = str + d.readUInt32LE(at), name = d.toString('latin1', n, d.indexOf(0, n)), value = d.readUInt32LE(at + 4), type = d[at + 12] & 15;
            if (value < 0x08000000 || value >= 0x09000000 || /^[$.]/.test(name) || !name) continue;
            if (type === 2) out.fns.set(value & ~1, [...(out.fns.get(value & ~1) || []), name]);
            else if (value >= 0x082D0000) out.data.push([value, name]);
        }
    }
    out.data.sort((a, b) => a[0] - b[0]);
    return out;
}

// The linker keeps one of several functions that are equal, so another name can be right:
// the code of both must be the same.
const source = fs.readdirSync(path.join(ROOT, 'build/web/port-src/src')).filter((f) => f.endsWith('.c'))
    .map((f) => fs.readFileSync(path.join(ROOT, 'build/web/port-src/src', f), 'utf8')).join('\n');
function body(name) {
    const m = new RegExp('^[a-z][^;{}=]*\\b' + name + '\\([^;{}]*\\)\\s*\\{([^]*?)\\}\\s*$', 'm').exec(source);
    return m && m[1].replace(/\/\*[^]*?\*\/|\/\/.*/g, '').replace(/\s+/g, '');
}
// Equal once compiled, though not as text. sub_08018374 also calls a function that does nothing
// for NULL (tools/gba_reads.py); sbSaveFileInfoClear only calls an empty one.
const EQUAL = { sub_08018374: 'sub_0801836C', sub_08149A5C: 'sub_08149AC4', sbSaveFileInfoClear: 'PortSramMarkDirty' };
const same = (a, b) => EQUAL[a] === b || body(a) !== null && (/^Port/.test(b) ? body(a) === '' : body(a) === body(b));

(async () => {
    const { fns, data } = symbols(), rom = fs.readFileSync(path.join(katam, 'baserom.gba')), c = await Core.open();
    const owner = (a) => { let lo = 0, hi = data.length; while (lo + 1 < hi) { const m = (lo + hi) >> 1; if (data[m][0] <= a) lo = m; else hi = m; } return data[lo]; };
    let patched = 0, equal = 0;
    const bad = [], left = new Map();
    for (let o = 0; o < rom.length; o += 4) {
        const was = rom.readUInt32LE(o), now = c.u32(0x08000000 + o) >>> 0, a = 0x08000000 + o;
        const names = was & 1 && fns.get(was & ~1);
        if (now !== was) {
            patched++;
            const to = fn(now);
            if (names && !names.includes(to) && names.some((n) => same(n, to))) equal++;
            // Two object types without a function: the port gives them an empty one.
            else if (!was && /^PortRomStructFn_/.test(to)) equal++;
            // The interrupt handler that the game copies to RAM; platform/main.c knows it by this address.
            else if (owner(a)[1] === 'gIntrTableTemplate' && was === 0x030068E0) equal++;
            else if (!names || !names.includes(to)) bad.push(`${a.toString(16)} in ${owner(a)[1]}: ${was.toString(16)} ${names || 'is no function'} -> ${fn(now)}`);
        } else if (names && a >= 0x082D0000) {
            const [at, name] = owner(a);
            left.set(name, [...(left.get(name) || []), '+0x' + (a - at).toString(16) + ' ' + names[0]]);
        }
    }
    for (const b of bad.slice(0, 40)) console.log('  wrong:', b);
    for (const [name, l] of [...left].slice(0, 40)) console.log('  looks like a function, not patched:', name, l.length, l.slice(0, 3).join(', '));
    console.log(bad.length ? 'FAIL' : 'ok', patched, 'words patched,', equal, 'of them to an equal function or a known stand-in,', bad.length, 'wrong;', left.size, 'objects with words that look like functions');
    process.exit(bad.length ? 1 : 0);
})();
