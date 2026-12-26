// The finished sound against the original's: what its mixer leaves in the buffer for the sound DMA, every frame.
//   node songs_wave.js songs [first] [last] [frames]    every entry of the song table alone
//   node songs_wave.js over [first] [last] [frames]     every sound effect three times, 10 frames apart, over music
//   node songs_wave.js keys FILE FRAMES                 single play with the buttons in FILE
// Both are cut into quarters of a frame. A quarter counts as lost when the original is loud and ours has less
// than half its strength, as extra the other way round. Tone and noise channels are left out, see psg_test.c.
// 'treble' is the strength of the steps from sample to sample, against the original's. SHOW=1: a line for each entry.
// OUT=name: writes both as name-original.wav and name-ours.wav.
'use strict';
const fs = require('fs'), { Sound, ROOT } = require('./songs.js');
const { Core } = require(ROOT + '/port/core/tests/core.js'), { Ref, at } = require(ROOT + '/port/core/tests/reference/reference.js');
const NAMES = ['m4aSongNumStart', 'm4aSongNumStartOrChange', 'm4aSongNumStop', 'm4aSongNumContinue', 'MPlayStart', 'MPlayStop',
    'm4aMPlayAllStop', 'm4aMPlayFadeIn', 'm4aMPlayFadeOut', 'm4aMPlayVolumeControl'];
const INFO = at('gSoundInfo'), BLOCK = 548, PARTS = 4, LOUD = 300, MUSIC = 5;

class Wave {
    constructor(r, c) { this.r = r; this.c = c; this.original = []; this.ours = []; this.clear(); }
    clear() { this.lost = []; this.extra = []; this.xy = this.xx = this.yy = this.tx = this.ty = 0; this.last = [0, 0]; }
    // After both drivers' turn. The original writes at a place that depends on its DMA counter.
    frame(f) {
        const { r, c } = this, n = r.u32(INFO + 0x10), period = r.u8(INFO + 11), left = r.u8(INFO + 4) - 1;
        const from = INFO + 0x350 + (left > 0 ? (period - left) * n : 0), ours = c.m._SndSampled() >> 2, a = [], b = [];
        for (let i = 0; i < n; i++) for (const side of [1, 0]) a.push((r.u8(from + side * 0x630 + i) << 24 >> 24) * 256);
        for (let i = 0; i < n; i++) for (const side of [0, 1]) // one of ours that lies wholly inside the original's sample
            b.push(c.m.HEAPU32[ours + side * BLOCK + Math.ceil(i * BLOCK / n)] | 0);
        for (let k = 0; k < PARTS; k++) {
            // Without the mean of each side: the original rounds every channel down, which only moves the zero line.
            let x = 0, y = 0, d = 0;
            const p = Math.floor(n * k / PARTS), q = Math.floor(n * (k + 1) / PARTS);
            for (const side of [0, 1]) {
                let ma = 0, mb = 0;
                for (let i = p; i < q; i++) { ma += a[2 * i + side] / (q - p); mb += b[2 * i + side] / (q - p); }
                for (let i = p; i < q; i++) { const u = a[2 * i + side] - ma, v = b[2 * i + side] - mb; x += u * u; y += v * v; d += u * v; }
                for (let i = p + 1; i < q; i++) { this.tx += (a[2 * i + side] - a[2 * i - 2 + side]) ** 2; this.ty += (b[2 * i + side] - b[2 * i - 2 + side]) ** 2; }
            }
            const len = 2 * (q - p), u = Math.sqrt(x / len), v = Math.sqrt(y / len);
            if (u > LOUD && v < u / 2) this.lost.push(f + k / PARTS);
            if (v > LOUD && u < v / 2) this.extra.push(f + k / PARTS);
            this.xx += x; this.yy += y; this.xy += d;
        }
        if (process.env.OUT) { this.original.push(...a); this.ours.push(...b); }
    }
    result() { return { alike: this.xx && this.yy ? this.xy / Math.sqrt(this.xx * this.yy) : 1, level: this.xx ? Math.sqrt(this.yy / this.xx) : 1, treble: this.tx ? Math.sqrt(this.ty / this.tx) : 1, lost: this.lost, extra: this.extra }; }
    write(name, rate) {
        for (const [what, v] of [['original', this.original], ['ours', this.ours]]) {
            const b = Buffer.alloc(44 + 2 * v.length);
            b.write('RIFF', 0); b.writeUInt32LE(36 + 2 * v.length, 4); b.write('WAVEfmt ', 8); b.writeUInt32LE(16, 16); b.writeUInt16LE(1, 20); b.writeUInt16LE(2, 22);
            b.writeUInt32LE(rate, 24); b.writeUInt32LE(rate * 4, 28); b.writeUInt16LE(4, 32); b.writeUInt16LE(16, 34); b.write('data', 36); b.writeUInt32LE(2 * v.length, 40);
            v.forEach((x, i) => b.writeInt16LE(Math.max(-32768, Math.min(32767, Math.round(x))), 44 + 2 * i));
            fs.writeFileSync(name + '-' + what + '.wav', b);
        }
    }
}
const text = (w) => `alike ${w.alike.toFixed(3)}, level ${w.level.toFixed(2)}, treble ${w.treble.toFixed(2)}, quarters lost ${w.lost.length}, extra ${w.extra.length}` +
    (w.lost.length ? ', lost at ' + w.lost.slice(0, 6).join(' ') : '') + (w.extra.length ? ', extra at ' + w.extra.slice(0, 6).join(' ') : '');

(async () => {
    const [, , kind, one, two, three] = process.argv, r = await Ref.open(), c = await Core.open(), s = new Sound(r, c), w = new Wave(r, c);
    if (kind === 'songs' || kind === 'over') {
        const names = fs.readFileSync(ROOT + '/third_party/katam/sound/song_table.inc', 'latin1').split('\n').map((l) => /^\s*song (\w+)/.exec(l)).filter(Boolean).map((m) => m[1]);
        const table = at('gSongTable'); const over = kind === 'over', start = (n) => { r.call('m4aSongNumStart', n); c.m._SndDo(0, n, 0, 0); };
        let bad = 0, played = 0, least = [2, ''];
        for (let n = +(one || 0); n <= +(two || 626) && n < names.length; n++) {
            if (!c.u8(c.u32(table + 8 * n) >>> 0) || over && names[n].startsWith('mus_')) continue;
            s.reset(); w.clear();
            start(over ? MUSIC : n);
            let apart = 0;
            for (let f = 0; f < +(three || (over ? 240 : 600)); f++) {
                if (over && [90, 100, 110].includes(f)) start(n);
                apart += s.turn()[0].length > 0; w.frame(f);
                if (f > 2 && s.idle()) break;
            }
            const x = w.result(); played++;
            if (w.xx && x.alike < least[0]) least = [x.alike, names[n]];
            if (process.env.SHOW) console.log(n, names[n] + ':', text(x));
            if (apart) console.log(n, names[n] + ': the drivers differ in', apart, 'frames');
            if (apart || w.xx && (x.alike < 0.9 || Math.abs(x.level - 1) > 0.1 || Math.abs(x.treble - 1) > 0.1 || x.lost.length > 2 || x.extra.length > 2)) { bad++; console.log(n, names[n] + ':', text(x)); }
        }
        console.log(`${played} entries, ${bad} not like the original, least alike ${least[1]} ${least[0].toFixed(3)}`);
        process.exit(bad ? 1 : 0);
    }
    const list = fs.readFileSync(one, 'utf8').trim().split('\n').map((l) => l.split(' ')).map(([f, k]) => [+f, parseInt(k, 16)]);
    let i = 0, key = 0;
    s.reset(); c.m._SndCount();
    for (let f = 0; f < +two; f++) {
        while (i < list.length && list[i][0] <= f) key = list[i++][1];
        c.frame([key], 0, 1);
        const n = c.m._SndCount(), p = c.m._SndCalls() >> 2;
        for (let q = 0; q < n; q++) { const [id, a, b, d] = c.m.HEAPU32.subarray(p + q * 4, p + q * 4 + 4); if (id < 10) r.call(NAMES[id], a, b, d); else if (id === 14) s.follow(); }
        s.result(); w.frame(f);
    }
    console.log(one.replace(/.*\//, '') + ':', two, 'frames,', text(w.result()));
    if (process.env.OUT) w.write(process.env.OUT, r.u32(INFO + 0x14));
    process.exit(0);
})();
