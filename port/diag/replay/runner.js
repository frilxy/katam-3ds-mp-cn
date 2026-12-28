// Runs a recorded session in a game module, for tools/diag.py replay.
//
//   node runner.js GAME.js < operations > results
//
// Input, one JSON value per line. First {"init": {...}}, then:
//   ["run", k0, k1, k2, k3, cpu_mask, is_replay]   one frame
//   ["wide", 0 | 1]                                the picture was changed (single play)
//   ["hash", frame, expected | null, regions]      prints the hash; stops if it is not the expected one
//   ["save", id] / ["load", id]                    snapshots for rollbacks
//   ["picture", file] / ["state", file]            also done after a stop
//
// GAME.js exports create(init), sync or async, returning an object with
//   run(keys, cpuMask, isReplay, draw)   keys: 4 numbers, GBA order, 1 = pressed
//   save() -> any, load(any)       whole simulation state
//   hash() -> {total: 16 hex digits, regions: [uint32...]}   exactly what the console passes to diag_hash
//   state() -> Uint8Array
//   wide(on)                       optional: rooms entered from now on go by the wide picture, or no longer
//   picture() -> {width, height, bgr555: Uint16Array}        optional
'use strict';
const fs = require('fs');
const path = require('path');

async function main() {
  const lines = fs.readFileSync(0, 'utf8').split('\n').filter(Boolean);
  const init = JSON.parse(lines[0]).init;
  init.save = init.save ? new Uint8Array(Buffer.from(init.save, 'base64')) : null;
  const game = await require(path.resolve(process.argv[2])).create(init);
  const kept = new Map();
  let stopped = false;
  const ops = lines.map((l) => JSON.parse(l));
  const pictures = ops.some((op) => op[0] === 'picture');
  const out = [];
  for (let i = 1; i < lines.length; i++) {
    const op = ops[i];
    if (stopped && op[0] !== 'picture' && op[0] !== 'state') continue;
    switch (op[0]) {
      case 'run': game.run([op[1], op[2], op[3], op[4]], op[5], !!op[6],
        pictures && i + 1 < ops.length && ops[i + 1][0] !== 'run'); break;
      case 'wide': if (game.wide) game.wide(op[1]); break;
      case 'hash': {
        const h = game.hash();
        out.push(JSON.stringify({ hash: op[1], total: h.total, regions: h.regions }));
        if (op[2] && op[2] !== h.total) stopped = true;
        break;
      }
      case 'save':
        kept.set(op[1], game.save());
        for (const k of kept.keys()) if (k + 64 < op[1]) kept.delete(k);
        break;
      case 'load':
        if (!kept.has(op[1])) throw new Error('no snapshot of frame ' + op[1]);
        game.load(kept.get(op[1]));
        break;
      case 'picture': {
        const p = game.picture && game.picture();
        if (!p) break;
        const rgb = Buffer.alloc(p.width * p.height * 3);
        for (let n = 0; n < p.width * p.height; n++) {
          const v = p.bgr555[n];
          for (let c = 0; c < 3; c++) rgb[3 * n + c] = ((v >> (5 * c)) & 31) * 255 / 31;
        }
        fs.writeFileSync(op[1], Buffer.concat([Buffer.from(`P6\n${p.width} ${p.height}\n255\n`), rgb]));
        break;
      }
      case 'state': fs.writeFileSync(op[1], game.state()); break;
      default: throw new Error('unknown operation ' + op[0]);
    }
  }
  fs.writeFileSync(1, out.join('\n') + '\n');
}
main().catch((e) => { process.stderr.write(String(e && e.message || e) + '\n'); process.exit(1); });
