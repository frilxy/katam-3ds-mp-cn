// Plays every entry of the game's song table on its own, on the original program and on the 3DS
// build's sound under node, and compares the sound driver after every frame.
//   node port/ctr/test/songs.js [first] [last] [frames of a sound] [frames of music]
// Needs `make -C port/ctr soundhost` and port/core/tests/reference. SHOW=1: a line for each entry.
'use strict';
const path = require('path'), fs = require('fs'), ROOT = path.resolve(__dirname, '../../..');
process.env.KATAM_CORE = path.join(ROOT, 'build/game3ds/host');
const { Core } = require(ROOT + '/port/core/tests/core.js');
const { Ref, at } = require(ROOT + '/port/core/tests/reference/reference.js');

// Everything the driver keeps: tracks, channels, players.
const PLAYERS = [0, 1, 2, 3].map((i) => at('gMPlayInfo_' + i)), INFO = at('gSoundInfo'), CGB = at('gCgbChans');
const TRACKS = [at('gMPlayTrack_0'), at('gMPlayTrack_3') + 0x320], CHANS = INFO + 0x50;
const KEEP = [TRACKS, [INFO, INFO + 0x350], [CGB, CGB + 0x100], [PLAYERS[0], PLAYERS[3] + 0x40], [0x04000060, 0x040000A0]];
const START = [0x04000065, 0x0400006D, 0x04000075, 0x0400007D];

class Sound {
    constructor(r, c) {
        this.r = r; this.c = c;
        this.r0 = KEEP.map(([a, b]) => Buffer.from(r.m.HEAPU8.slice(r.offset(a), r.offset(a) + b - a)));
        this.c0 = KEEP.map(([a, b]) => Buffer.from(c.m.HEAPU8.slice(a, b)));
    }
    reset() {
        KEEP.forEach(([a], i) => { this.r.m.HEAPU8.set(this.r0[i], this.r.offset(a)); this.c.m.HEAPU8.set(this.c0[i], a); });
        this.r.m.HEAPU8[this.r.offset(INFO + 10)] = this.c.u8(INFO + 10); // counts driver turns since power on
        this.c.m._SndDo(15, 0, 0, 0);
        this.starts = [0, 0, 0, 0];
        this.apart = new Map();
    }
    // One turn of both drivers. Returns [differences, sound of this frame].
    turn() {
        this.follow();
        this.c.m._SndDo(14, 0, 0, 0);
        return this.result();
    }
    follow() { // the original's turn alone
        const { r } = this, mark = START.map((a) => r.u8(a));
        for (const a of START) r.m.HEAPU8[r.offset(a)] = 0x38;
        r.call('m4aSoundMain');
        this.theirs = START.map((a, i) => { const v = r.u8(a); if (v === 0x38) r.m.HEAPU8[r.offset(a)] = mark[i]; return v !== 0x38 && v >> 7; });
    }
    result() {
        const { r, c } = this, out = [], begun = this.theirs || [0, 0, 0, 0];
        this.theirs = null;
        const p = c.m._SndStarts() >> 2;
        this.begun = [0, 1, 2, 3].map((i) => { const v = c.m.HEAPU32[p + i], n = v !== this.starts[i]; this.starts[i] = v; return +n; });
        begun.forEach((v, i) => { if (!!v !== !!this.begun[i]) out.push('start of tone channel ' + (i + 1) + ': ' + (v ? 'original' : 'ours') + ' only'); });
        this.compare(out);
        return [out, c.m._SndTake() >> 1];
    }
    compare(out) {
        const { r, c } = this;
        const range = (name, a, n, skip) => {
            for (let i = 0; i < n; i++) {
                const x = r.m.HEAPU8[r.offset(a) + i], y = c.m.HEAPU8[a + i];
                if (x !== y && !(skip && skip(i))) out.push(name + ' +0x' + i.toString(16) + ': ' + x + ' / ' + y);
            }
        };
        range('track', TRACKS[0], TRACKS[1] - TRACKS[0]);
        // Position in the sample: counted in another rate. One that ends may do so a frame earlier or later.
        for (let i = 0; i < 12; i++) {
            const a = CHANS + 0x40 * i, x = r.u8(a) & 0xC7, y = c.u8(a) & 0xC7;
            if (!x !== !y) {
                const n = (this.apart.get(i) || 0) + 1;
                this.apart.set(i, n);
                if (n > 2) out.push('sample channel ' + i + ' ' + (x ? 'original' : 'ours') + ' sounds ' + n + ' frames longer');
                continue;
            }
            this.apart.delete(i);
            range('sample channel ' + i, a, 0x40, (k) => k >= 0x18 && k < 0x20 || k >= 0x28 && k < 0x2C || !x);
        }
        range('tone channel', CGB, 0x100);
        // The original keeps a rest of the tempo counter when a player stops; the next start clears it.
        for (const p of PLAYERS) range('player', p, 0x38, (k) => (k & ~1) === 0x22 && c.u32(p + 4) >>> 31);
        range('driver', INFO + 5, 6);
        range('register', 0x04000060, 0x40, (k) => k > 0x22 && k < 0x30);
    }
    idle() { for (let i = 0; i < 12; i++) if (this.c.u8(CHANS + 0x40 * i) & 0xC7) return false; return PLAYERS.every((p) => !(this.c.u32(p + 4) & 0xFFFF) || this.c.u32(p + 4) >>> 31) && [0, 1, 2, 3].every((i) => !(this.c.u8(CGB + 0x40 * i) & 0xC7)); }
}
module.exports = { Sound, PLAYERS, CHANS, CGB, KEEP, START, ROOT };
if (require.main !== module) return;

(async () => {
    const [first = 0, last = 626, short = 900, long = 3600] = process.argv.slice(2).map(Number);
    const names = fs.readFileSync(ROOT + '/third_party/katam/sound/song_table.inc', 'latin1').split('\n').map((l) => /^\s*song (\w+)/.exec(l)).filter(Boolean).map((m) => m[1]);
    const r = await Ref.open(), c = await Core.open(), s = new Sound(r, c), table = at('gSongTable');
    const sum = { entries: 0, empty: 0, silent: [], silentThere: [], before: [], tone: 0, toneMusic: 0, differ: [], types: new Map(), running: 0, frames: 0 };
    for (let n = first; n <= last && n < names.length; n++) {
        const header = c.u32(table + 8 * n) >>> 0, tracks = c.u8(header), music = names[n].startsWith('mus_');
        sum.entries++;
        s.reset();
        r.call('m4aSongNumStart', n);
        c.m._SndDo(0, n, 0, 0);
        let peak = 0, sampled = false, there = false, tone = [0, 0, 0, 0], bad = null, count = 0, f = 0;
        for (; f < (music ? long : short); f++) {
            const [d, pcm] = s.turn();
            for (let i = 0; i < 1096; i++) { const v = Math.abs(c.m.HEAP16 ? c.m.HEAP16[pcm + i] : c.m.HEAPU16[pcm + i] << 16 >> 16); if (v > peak) peak = v; }
            for (let i = 0; i < 12; i++) {
                const a = CHANS + 0x40 * i;
                if (c.u8(a) & 0xC7 && c.u16(a + 0xA)) { sampled = true; const t = c.u8(a + 1); sum.types.set(t, (sum.types.get(t) || 0) + 1); }
                if (r.u8(a) & 0xC7 && r.u16(a + 0xA)) there = true;
            }
            for (let i = 0; i < 4; i++) {
                if (s.begun[i] && c.u8(CGB + 0x40 * i) & 0xC7) tone[i]++;
                if (r.u8(CGB + 0x40 * i) & 0xC7 && r.u8(CGB + 0x40 * i + 9)) there = true;
            }
            if (d.length) { count++; if (!bad) bad = 'frame ' + f + ': ' + d.slice(0, 4).join('; '); }
            if (f > 2 && s.idle()) break;
        }
        sum.frames += f;
        const uses = tone.some(Boolean);
        if (!tracks) sum.empty++;
        else {
            if (!there) sum.silentThere.push(n + ' ' + names[n]);
            if (!peak && there) sum.silent.push(n + ' ' + names[n]);
            if (!sampled && there) sum.before.push(n + ' ' + names[n]);
            if (uses) sum[music ? 'toneMusic' : 'tone']++;
            if (f >= (music ? long : short)) sum.running++;
        }
        if (bad) sum.differ.push(n + ' ' + names[n] + ': ' + count + ' frames, first ' + bad);
        if (process.env.SHOW) console.log(n, names[n], 'tracks', tracks, 'frames', f, 'peak', peak, sampled ? 'sampled' : '', 'tone', tone.join());
    }
    console.log(JSON.stringify({ ...sum, types: [...sum.types] }, null, 1));
    process.exit(0);
})();
