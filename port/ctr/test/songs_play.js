// Sound in play: runs the 3DS build's sound with the game under node, gives every call the game makes
// to the sound driver to the original driver too, and compares both after every frame.
//   node songs_play.js keys FILE FRAMES [out.wav]    single play with the buttons in FILE
// SUMS=file: the check sum after every frame, as `sound` in main.c writes it.
//   node songs_play.js tour FILE [slot] [out.wav]    a session recorded by tour.js
'use strict';
const fs = require('fs'), { Sound, CHANS, CGB, START, ROOT } = require('./songs.js');
const { Core } = require(ROOT + '/port/core/tests/core.js'), { Ref, at } = require(ROOT + '/port/core/tests/reference/reference.js');
const NAMES = ['m4aSongNumStart', 'm4aSongNumStartOrChange', 'm4aSongNumStop', 'm4aSongNumContinue', 'MPlayStart', 'MPlayStop',
    'm4aMPlayAllStop', 'm4aMPlayFadeIn', 'm4aMPlayFadeOut', 'm4aMPlayVolumeControl'];
const [, , kind, file, third, fourth] = process.argv;
const wav = fourth, data = fs.readFileSync(file), RATE = 32731;

(async () => {
    const r = await Ref.open(), c = await Core.open(), s = new Sound(r, c), slot = kind === 'tour' ? +(third || 0) : 0;
    const tour = kind === 'tour', frames = tour ? data.readUInt32LE(4) : +third, pcm = [], songs = new Map(), table = at('gSongTable');
    const list = tour ? [] : data.toString().trim().split('\n').map((l) => l.split(' ')).map(([f, k]) => [+f, parseInt(k, 16)]);
    if (process.env.WIDE) c.m.HEAPU8[c.m._gPortWideView] = 1;
    s.reset();
    c.m._SndCount();
    if (tour) c.start(data.readUInt32LE(12), slot, data.readUInt32LE(8));
    let i = 0, key = 0, bad = 0, starts = 0, tones = 0, parts = 0, turns = 0, odd = new Set(), most = 0, sum = 2166136261;
    const sums = [];
    for (let f = 0; f < frames; f++) {
        let k = [0], cpu = 0;
        const o = 16 + f * 172;
        if (tour) {
            k = [0, 2, 4, 6].map((b) => data.readUInt16LE(o + b));
            cpu = data[o + 8];
            for (let w = 0; w < 4; w++) if (data.readUInt16LE(o + 12 + w * 4) !== 0xFFFF) c.m._NodeWarp(w, data.readUInt16LE(o + 12 + w * 4), data[o + 14 + w * 4], data[o + 15 + w * 4]);
            for (let w = 0; w < 12 && data.readUInt32LE(o + 76 + w * 8); w++) c.m.HEAPU32[data.readUInt32LE(o + 76 + w * 8) >> 2] = data.readUInt32LE(o + 80 + w * 8);
        } else {
            while (i < list.length && list[i][0] <= f) key = list[i++][1];
            k = [key];
        }
        c.frame(k, cpu, 1);
        if (tour) { const h = c.hash().regions; if (h.some((v, n) => n !== 9 && v >>> 0 !== data.readUInt32LE(o + 28 + n * 4)) && !parts++) console.log('game state differs from the recording at frame', f); }
        const n = c.m._SndCount(), p = c.m._SndCalls() >> 2;
        for (let q = 0; q < n; q++) {
            const [id, a, b, d] = c.m.HEAPU32.subarray(p + q * 4, p + q * 4 + 4);
            if (id < 10) {
                r.call(NAMES[id], a, b, d);
                if (id < 2 || id === 4) { starts++; const h = id === 4 ? b : c.u32(table + 8 * a); songs.set(h, (songs.get(h) || 0) + 1); }
            } else if (id === 14) {
                turns++;
                s.follow();
            } else odd.add(id);
        }
        const [d, out] = s.result();
        tones += s.begun.filter(Boolean).length;
        let busy = 0;
        for (let q = 0; q < 12; q++) busy += c.u8(CHANS + 0x40 * q) & 0xC7 ? 1 : 0;
        most = Math.max(most, busy);
        for (let q = 0; q < 1096; q++) sum = Math.imul(sum ^ c.m.HEAPU16[out + q], 16777619);
        if (process.env.SUMS) sums.push(f + ' ' + (sum >>> 0).toString(16).toUpperCase().padStart(8, '0'));
        if (wav) pcm.push(Buffer.from(c.m.HEAPU8.slice(out * 2, out * 2 + 2192)));
        if (d.length && bad++ < 5) console.log('frame', f, d.slice(0, 6).join('; '));
    }
    console.log(`${file.replace(/.*\//, '')}: ${frames} frames, ${turns} driver turns, ${starts} starts of ${songs.size} songs, ${tones} tone notes, ` +
        `up to ${most} sample channels, ${bad} frames differ from the original${odd.size ? ', calls not repeated: ' + [...odd] : ''}`);
    console.log('sound: ' + (sum >>> 0).toString(16).toUpperCase().padStart(8, '0') + ', state ' + c.hash().total);
    if (process.env.SUMS) fs.writeFileSync(process.env.SUMS, sums.join('\n') + '\n');
    if (wav) {
        const body = Buffer.concat(pcm), head = Buffer.alloc(44);
        head.write('RIFF', 0); head.writeUInt32LE(36 + body.length, 4); head.write('WAVEfmt ', 8); head.writeUInt32LE(16, 16); head.writeUInt16LE(1, 20);
        head.writeUInt16LE(2, 22); head.writeUInt32LE(RATE, 24); head.writeUInt32LE(RATE * 4, 28); head.writeUInt16LE(4, 32); head.writeUInt16LE(16, 34);
        head.write('data', 36); head.writeUInt32LE(body.length, 40);
        fs.writeFileSync(wav, Buffer.concat([head, body]));
    }
    process.exit(0);
})();
