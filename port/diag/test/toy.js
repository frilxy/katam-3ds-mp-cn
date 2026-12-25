// The same game as toy.h, as a module for replay/runner.js.
'use strict';
exports.create = (init) => {
  // rng, px[4], py[4], ex[4], ehit[4], frame
  let m = new Int32Array(18);
  const rand = () => { m[0] = (Math.imul(m[0], 1103515245) + 12345) | 0; return m[0] >>> 16; };
  m[0] = init.seed | 0;
  for (const b of init.save || []) m[0] = (Math.imul(m[0], 31) + b) | 0;
  for (let i = 0; i < 4; i++) m[9 + i] = rand() % 240;
  const fnv = (from, words) => {
    const b = new Uint8Array(m.buffer, from * 4, words * 4);
    let h = 2166136261;
    for (const x of b) h = Math.imul(h ^ x, 16777619);
    return h >>> 0;
  };
  const hex = (v) => (v >>> 0).toString(16).padStart(8, '0');
  return {
    run(keys, cpu) {
      for (let i = 0; i < 4; i++) {
        const k = (cpu >> i) & 1 ? rand() & 0xf1 : keys[i];
        m[1 + i] += ((k >> 4) & 1) - ((k >> 5) & 1);
        m[5 + i] += ((k >> 7) & 1) - ((k >> 6) & 1);
        if (k & 1) { const e = rand() & 3; m[13 + e] += i + 1; m[9 + e] += m[1 + i] & 7; }
      }
      for (let i = 0; i < 4; i++) m[9 + i] += (rand() % 3) - 1;
      m[17]++;
    },
    save: () => m.slice(),
    load: (s) => { m = s.slice(); },
    hash() {
      const r = [fnv(0, 1), fnv(1, 8), fnv(9, 8)];
      return { total: hex(r[0] ^ Math.imul(r[1], 3)) + hex(r[2] ^ m[17]), regions: r };
    },
    state: () => new Uint8Array(m.buffer.slice(0)),
    picture: () => ({ width: 2, height: 1, bgr555: new Uint16Array([0x1f, 0x7c00]) }),
  };
};
