// The real game for runner.js: the node build of port/core (make -C port/core).
'use strict';
const crypto = require('crypto');
const fs = require('fs');
const path = require('path');
const ROOT = path.resolve(__dirname, '../../..');
const NO_VIDEO = 1, REPLAY = 2;

// The ROM named by --rom, or the one in rom/ whose SHA-1 is in the recording.
function findRom(init) {
  const dir = path.join(ROOT, 'rom');
  const files = init.rom ? [init.rom] : fs.existsSync(dir)
    ? fs.readdirSync(dir).filter((f) => /\.gba$/i.test(f)).map((f) => path.join(dir, f)) : [];
  for (const f of files) {
    const rom = fs.readFileSync(f);
    if (crypto.createHash('sha1').update(rom).digest('hex') === init.rom_sha1) return rom;
  }
  throw new Error(init.rom ? 'that is not the ROM of the recording' : 'no ROM in rom/ matches the recording');
}

exports.create = async (init) => {
  // Single play by the wide picture needs a switch that only the build with the sound has.
  const wide = (init.wide || init.changes) && !init.online;
  const file = path.join(process.env.KATAM_CORE || path.join(ROOT, wide ? 'build/game3ds/host' : 'build/core'), 'katam-core.js');
  if (!fs.existsSync(file)) throw new Error(path.relative(ROOT, file) + ' is missing: make -C port/' + (wide ? 'ctr soundhost' : 'core'));
  const rom = findRom(init);
  const m = await require(file)({ log: () => {} });
  m.HEAPU8.set(rom, 0x08000000);
  const sram = init.save ? m._malloc(init.save.length) : 0;
  if (sram) m.HEAPU8.set(init.save, sram);
  m._NodeBoot(rom.length, sram, init.save ? init.save.length : 0);
  if (wide) m.HEAPU8[m._gPortWideView] = init.wide ? 1 : 0;
  if (init.online) {
    const colour = m._malloc(4);
    m.HEAPU8.set(init.colours, colour);
    m._KatamStartSession(init.player_mask, init.local_slot, init.seed, colour);
  }
  else if (init.one_file) m._KatamStartMenu();
  const pad = m._malloc(8), size = m._KatamStateSize(), snap = m._malloc(size);
  const count = m._KatamHashRegionCount(), sum = m._malloc(8 + 4 * count);
  const take = () => { m._KatamStateSave(snap); return m.HEAPU8.slice(snap, snap + size); };
  return {
    run(keys, cpu, isReplay, draw) {
      m.HEAPU16.set(keys, pad >> 1);
      m._KatamFrame(pad, cpu, (draw ? 0 : NO_VIDEO) | (isReplay ? REPLAY : 0));
    },
    wide(on) { if (wide) m.HEAPU8[m._gPortWideView] = on; },
    save: take,
    state: take,
    load(s) { m.HEAPU8.set(s, snap); m._KatamStateLoad(snap); },
    hash() {
      m._NodeHash(sum);
      const w = m.HEAPU32.subarray(sum >> 2, (sum >> 2) + 2 + count);
      const hex = (v) => v.toString(16).padStart(8, '0');
      return { total: hex(w[1]) + hex(w[0]), regions: [...w.subarray(2)] };
    },
    picture() {
      const p = m._NodeFramebuffer(), bgr555 = new Uint16Array(240 * 160);
      for (let i = 0; i < bgr555.length; i++) {
        const [r, g, b] = m.HEAPU8.subarray(p + 4 * i, p + 4 * i + 3);
        bgr555[i] = r >> 3 | (g >> 3) << 5 | (b >> 3) << 10;
      }
      return { width: 240, height: 160, bgr555 };
    },
  };
};
