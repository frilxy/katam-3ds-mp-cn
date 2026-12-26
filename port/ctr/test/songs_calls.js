// Does the port start the same sounds as the original game? Plays both with the same buttons and
// compares the calls to the sound driver in every game frame.
//   node songs_calls.js keys FILE FRAMES
//   node songs_calls.js seed N FRAMES WARP     random play, through a door every WARP frames
'use strict';
const fs = require('fs'), { ROOT } = require('./songs.js');
const { Core, offline, doors } = require(ROOT + '/port/core/tests/core.js');
const { Ref, at, ourFrame, where } = require(ROOT + '/port/core/tests/reference/reference.js');
const NAMES = ['m4aSongNumStart', 'm4aSongNumStartOrChange', 'm4aSongNumStop', 'm4aSongNumContinue', 'MPlayStart', 'MPlayStop',
    'm4aMPlayAllStop', 'm4aMPlayFadeIn', 'm4aMPlayFadeOut', 'm4aMPlayVolumeControl'], ARGS = [1, 1, 1, 1, 2, 1, 0, 2, 2, 3];
const [, , kind, arg, framesArg, warpArg] = process.argv, frames = +framesArg, warp = +warpArg || 0;

(async () => {
    const r = await Ref.open(), c = await Core.open(), next = kind === 'seed' ? offline(+arg) : null, list = doors(c), kirby = at('gKirbys');
    const keys = next ? [] : fs.readFileSync(arg, 'utf8').trim().split('\n').map((l) => l.split(' ')).map(([f, k]) => [+f, parseInt(k, 16)]);
    let theirs = [], i = 0, key = 0, bad = 0, total = 0;
    NAMES.forEach((name, id) => r.on(at(name), () => {
        if (/^(m4a|MPlay)/.test(where((r.m._gba_reg(14) & ~1) >>> 0))) return; // the driver calling itself
        theirs.push([id, ...[0, 1, 2].slice(0, ARGS[id]).map((n) => (id < 4 ? r.m._gba_reg(n) & 0xFFFF : r.m._gba_reg(n) >>> 0))].join());
    }));
    c.m._SndCount();
    for (let f = 0; f < frames; f++) {
        while (i < keys.length && keys[i][0] <= f) key = keys[i++][1];
        const k = next ? next() : [key];
        if ((k[0] & 15) === 15) k[0] &= ~8; // soft reset
        if (warp && f > 2600 && f % warp === 0 && r.u32(at('gGameplayHudTask'))) {
            const d = list[(f * 7 + +arg * 13) % list.length];
            r.call('sub_080551FC', kirby, ...d);
            c.m._NodeWarp(0, ...d);
        }
        theirs = [];
        c.m._SndCount(); // not what the warp above played
        r.frame(k);
        ourFrame(c, k);
        const n = c.m._SndCount(), p = c.m._SndCalls() >> 2, ours = [];
        for (let q = 0; q < n; q++) {
            const e = [...c.m.HEAPU32.subarray(p + q * 4, p + q * 4 + 4)];
            if (e[0] < 10) ours.push(e.slice(0, 1 + ARGS[e[0]]).join());
        }
        total += theirs.length;
        if (theirs.join(' ') !== ours.join(' ') && bad++ < 5) console.log('frame', f, 'room', r.u16(kirby + 0x60), 'original:', theirs.join(' ') || '-', 'ours:', ours.join(' ') || '-');
    }
    console.log(`${kind} ${arg.replace(/.*\//, '')}: ${frames} frames, ${total} calls in the original, ${bad} frames differ`);
    process.exit(0);
})();
