// A console's log of a game (tools/diag.py) as a recording for model.c, with the hashes of the game played again here.
//   node log2rec.js LOG.kdg OUT.rec
// Says from which frame on somebody has Magic and when Meta Knight comes. The recording holds the player's save, so it must not
// get into the repository.
'use strict';
const path = require('path'), { execFileSync } = require('child_process');
const { Core, tasks, fn, ROOT } = require('../../../core/tests/core.js'), { Recorder } = require('./record.js');
const READ = `
import base64, json, sys
sys.path.insert(0, 'tools')
import diag
log = diag.load(sys.argv[1])
save = log.find_blob(diag.BLOB_SAVE)
got = log.final_inputs()
rows = []
while len(rows) in got: rows.append([*got[len(rows)][0], got[len(rows)][1]])
print(json.dumps({'save': base64.b64encode(save.data).decode() if save else '', 'seed': log.number('seed'), 'mask': log.number('player_mask'),
    'slot': log.number('local_slot'), 'rows': rows, 'inputs': len(got)}))`;
(async () => {
    const [file, out] = process.argv.slice(2);
    const g = JSON.parse(execFileSync('python3', ['-c', READ, path.resolve(file)], { cwd: ROOT, maxBuffer: 1 << 28 }));
    const sram = g.save ? Buffer.from(g.save, 'base64') : null, c = await Core.open(sram), several = g.mask & (g.mask - 1);
    const r = new Recorder(c, several ? g.mask : 0, g.seed, sram, g.slot), last = ['', '', '', ''];
    let knight = 0;
    g.rows.forEach((row, f) => {
        r.frame(row.slice(0, 4), row[4]);
        for (let i = 0; i < 4; i++) {
            const k = 0x02020EE0 + i * 0x1A8, now = g.mask >> i & 1 && c.u8(k + 0x103) === 21 ? 'has Magic in room ' + c.u16(k + 0x60) : '';
            if (now !== last[i]) console.log(`frame ${f}: player ${i + 1} ${now || 'has no Magic any more'}`);
            last[i] = now;
        }
        const n = tasks(c).filter((t) => fn(t.main) === 'sub_08083B04').length;
        if (n && !knight) console.log(`frame ${f}: Meta Knight comes`);
        knight = n;
    });
    r.save(out);
    console.log(`${out}: ${r.rows.length} of ${g.inputs} frames, view of player ${g.slot + 1}`);
    process.exit(0);
})();
