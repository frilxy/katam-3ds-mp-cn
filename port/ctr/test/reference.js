// Runs the node core with the same buttons as "compare" in test/main.c and writes the same trace.
//   node reference.js <keys.txt> <out dir> <frames> [dump frames, comma separated] [save in] [save out]
const fs = require('fs'), path = require('path');
const { Core } = require('../../core/tests/core.js');
const [, , keysPath, out, framesArg, dumpArg, saveIn, saveOut] = process.argv;
const dumps = (dumpArg || '').split(',').filter(Boolean).map(Number);
const keys = fs.readFileSync(keysPath, 'utf8').split('\n').map((l) => l.trim().split(/\s+/))
    .filter((p) => p.length === 2).map(([f, m]) => [Number(f), parseInt(m, 16)]);
const keyAt = (f) => { let m = 0; for (const [at, k] of keys) { if (at > f) break; m = k; } return m; };
const hex = (n) => (n >>> 0).toString(16).toUpperCase().padStart(8, '0');
const fnv = (bytes) => { let x = 2166136261; for (const b of bytes) x = Math.imul(x ^ b, 16777619); return hex(x); };
(async () => {
    const c = await Core.open(saveIn && saveIn !== '-' ? fs.readFileSync(saveIn) : undefined), lines = [], picture = Buffer.alloc(240 * 160 * 2);
    for (let f = 0; f < Number(framesArg); f++) {
        c.frame([keyAt(f), 0, 0, 0], 0, 0);
        lines.push([f, ...['vram', 'pltt', 'oam'].map((r) => fnv(c.bytes(r))), hex(c.u32(0x030068D8))].join(' '));
        const p = c.m._NodeFramebuffer(), m = c.m.HEAPU8;
        for (let i = 0; i < 240 * 160; i++)
            picture.writeUInt16LE(m[p + i * 4] >> 3 | (m[p + i * 4 + 1] >> 3) << 5 | (m[p + i * 4 + 2] >> 3) << 10, i * 2);
        lines.push(`p${f} ${fnv(picture)}`);
        if (dumps.includes(f))
            fs.writeFileSync(path.join(out, `ref-dump-${f}.bin`), Buffer.concat([Buffer.from(c.bytes('ewram')), Buffer.from(c.bytes('iwram'))]));
    }
    fs.writeFileSync(path.join(out, 'ref-trace.txt'), lines.join('\n') + '\n');
    if (saveOut) fs.writeFileSync(saveOut, c.bytes('sram').subarray(0, 0x8000));
    process.exit(0);
})();
