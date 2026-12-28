// The sounds of the shell's menus (menu_sound.c) on the host.
//   node menu_sound.js            each sound against the original's mixer playing the same song: every sample, length,
//                                 no jump at the start and the end; the music for two rounds of its loop
//   node menu_sound.js screen     the music against the original program on its way to its own menu
// Needs `make -C port/ctr soundhost`. OUT=folder: writes each sound as a WAV file.
'use strict';
const fs = require('fs'), { ROOT, KEEP } = require('./songs.js');
const { Core } = require(ROOT + '/port/core/tests/core.js'), { Ref, at } = require(ROOT + '/port/core/tests/reference/reference.js');
const NAMES = ['MUSIC', 'CURSOR', 'OK', 'BACK', 'ERROR', 'JOIN', 'START', 'SPRAY'], INFO = at('gSoundInfo'), BLOCK = 548, N = 264, RATE = 32731;
const songs = fs.readFileSync(ROOT + '/third_party/katam/sound/song_table.inc', 'latin1').split('\n').map((l) => /^\s*song (\w+)/.exec(l)).filter(Boolean).map((m) => m[1]);
const SONG = ['mus_menu', 'se_main_menu_cursor', 'se_main_menu_select', 'se_main_menu_back', 'se_main_menu_delete_save', 'se_item_collect', 'se_kirby_mirror_standard', 'se_apply_spray_paint'].map((n) => songs.indexOf(n));
let bad = 0;
const check = (ok, text) => { if (!ok) bad++; console.log(ok ? 'ok  ' : 'FAIL', text); };

// What the original's mixer has made in this frame, or `back` frames before: left, right, with 8 bits.
function theirs(r, back = 0) {
    const period = r.u8(INFO + 11), left = r.u8(INFO + 4) - 1, from = INFO + 0x350 + ((left > 0 ? period - left : 0) + period - back) % period * N, out = [];
    for (let i = 0; i < N; i++) for (const side of [1, 0]) out.push((r.u8(from + side * 0x630 + i) << 24 >> 24) * 256);
    return out;
}
const sampled = (c) => { const p = c.m._SndSampled() >> 2, out = []; for (let i = 0; i < N; i++) for (const side of [0, 1]) out.push(c.m.HEAPU32[p + side * BLOCK + Math.ceil(i * BLOCK / N)] | 0); return out; };
class Alike { // correlation without the zero line, and strength
    constructor() { this.n = this.x = this.y = this.xx = this.yy = this.xy = 0; }
    add(a, b) { a.forEach((v, i) => { const w = b[i]; this.n++; this.x += v; this.y += w; this.xx += v * v; this.yy += w * w; this.xy += v * w; }); }
    get() { const vx = this.xx - this.x ** 2 / this.n, vy = this.yy - this.y ** 2 / this.n; return vx < 1 && vy < 1 ? [1, 1] : [(this.xy - this.x * this.y / this.n) / Math.sqrt(vx * vy), Math.sqrt(vy / vx)]; }
}
function wav(name, blocks) {
    const n = blocks.length * BLOCK * 2, b = Buffer.alloc(44 + 2 * n);
    b.write('RIFF', 0); b.writeUInt32LE(36 + 2 * n, 4); b.write('WAVEfmt ', 8); b.writeUInt32LE(16, 16); b.writeUInt16LE(1, 20); b.writeUInt16LE(2, 22);
    b.writeUInt32LE(RATE, 24); b.writeUInt32LE(RATE * 4, 28); b.writeUInt16LE(4, 32); b.writeUInt16LE(16, 34); b.write('data', 36); b.writeUInt32LE(2 * n, 40);
    blocks.forEach((v, k) => v.forEach((x, i) => b.writeInt16LE(x, 44 + 2 * (k * BLOCK * 2 + i))));
    fs.writeFileSync(name, b);
}
const largestStep = (v) => { let s = 0; for (let i = 2; i < v.length; i++) s = Math.max(s, Math.abs(v[i] - v[i - 2])); return s; };

(async () => {
    const r = await Ref.open(), c = await Core.open(), m = c.m, ptr = m._malloc(4);
    const block = () => { const n = m._app_menu_sound_block(ptr); return n ? [...new Int16Array(m.HEAPU8.buffer, m.HEAPU32[ptr >> 2], 2 * n)] : null; };
    check(!m._app_menu_sound_begin(0, 0x1000000) && !m._app_menu_sound_begin(0x08000000, 5), 'no ROM: refused');
    m._app_menu_sound_play(0);
    check(block() === null, 'not open: no sound');
    m._SndRunning(1);
    check(!m._app_menu_sound_begin(0x08000000, 0x1000000) && block() === null, 'a game runs: refused');
    m._SndRunning(0);
    check(m._app_menu_sound_begin(0x08000000, 0x1000000) && block() === null, 'open, nothing chosen: no sound');
    if (process.argv[2] === 'screen') return screen();
    const tracks = () => [...Array(c.u8(at('gMPlayInfo_0') + 8)).keys()].map((i) => at('gMPlayTrack_0') + i * 0x50).filter((t) => c.u8(t) & 0x80);
    // The original's driver as at power on.
    const fresh = KEEP.map(([a, b]) => Buffer.from(r.m.HEAPU8.slice(r.offset(a), r.offset(a) + b - a)));
    const clear = () => { KEEP.forEach(([a], i) => r.m.HEAPU8.set(fresh[i], r.offset(a))); r.m.HEAPU8.fill(0, r.offset(INFO + 0x350), r.offset(INFO + 0x350) + 0x630 * 2); };
    for (let s = 0; s < NAMES.length; s++) {
        const a = new Alike(), all = [], limit = s ? 600 : 12000;
        let first = 0, loops = [], was = null;
        clear();
        r.call('m4aSongNumStart', SONG[s]);
        m._app_menu_sound_play(s);
        for (let f = 0, b; f < limit && (b = block()); f++) {
            r.call('m4aSoundMain');
            if (!s) { // all tracks jump back in the same block: the loop
                const now = tracks().map((t) => c.u32(t + 0x40) >>> 0);
                if (was && now.every((v, i) => v < was[i])) loops.push(f);
                was = now;
            }
            a.add(theirs(r), sampled(c));
            if (s || f < 3000) all.push(b); else if (f === 3000) all.push(b);
            if (!first && b.some((v) => Math.abs(v) > 100)) first = f + 1;
        }
        const [like, level] = a.get(), flat = all.flat(), peak = flat.reduce((p, v) => Math.max(p, Math.abs(v)), 0);
        const end = flat.slice(-4), blocks = a.n / (2 * N);
        const rms = Math.sqrt(flat.reduce((p, v) => p + v * v, 0) / flat.length);
        check(like > 0.95 && Math.abs(level - 1) < 0.05 && (s ? blocks < 600 && end.every((v) => Math.abs(v) < 40) : blocks === limit && loops.length > 1) && first && Math.abs(flat[0]) < 400,
            `${NAMES[s]} = ${SONG[s]} ${songs[SONG[s]]}: ${blocks} blocks (${(blocks / 59.7275).toFixed(2)} s), alike ${like.toFixed(3)}, level ${level.toFixed(2)}, heard from block ${first}, peak ${peak}, rms ${rms.toFixed(0)}, largest step ${largestStep(flat)}, first ${flat.slice(0, 2)}, last ${end}${s ? '' : ', ' + tracks().length + ' tracks, all back at the loop point in blocks ' + loops.slice(0, 6)}`);
        if (process.env.OUT) wav(process.env.OUT + '/' + NAMES[s].toLowerCase() + '.wav', all);
    }
    // The same again gives the same samples, whatever came before.
    const take = (s, n) => { const v = []; m._app_menu_sound_play(s); for (let f = 0, b; f < n && (b = block()); f++) v.push(...b); return Buffer.from(new Int16Array(v).buffer); };
    const one = NAMES.map((_, s) => take(s, 200)), two = NAMES.map((_, s) => take(NAMES.length - 1 - s, 200)).reverse();
    check(one.every((v, s) => v.equals(two[s])), 'every sound is the same the second time, in another order');
    m._app_menu_sound_end();
    check(block() === null, 'closed: no sound');
    process.exit(bad ? 1 : 0);

    function screen() {
        const player = at('gMPlayInfo_0'), header = r.u32(at('gSongTable') + 8 * SONG[0]) >>> 0;
        // A whole frame of the original ends with the turn of its sound DMA, so the block just made is one or two
        // places back in its buffer. Which one is seen in the first second and has to stay.
        let from = -1, a = [0, 1, 2].map(() => new Alike()), back = -1, n = 0, others = 0;
        for (let f = 0; f < 6000; f++) {
            r.frame([from < 0 && f > 760 && f % 60 < 4 ? 8 : 0]); // START on the title
            const now = r.u32(player) >>> 0 === header && !(r.u32(player + 4) >>> 31);
            if (from < 0 && now) { from = f; m._app_menu_sound_play(0); }
            if (from < 0) continue;
            if (!now) break;
            // Effects of the screen sound on top of the music: those frames do not count.
            const other = [1, 2, 3].some((p) => { const s = r.u32(at('gMPlayInfo_' + p) + 4); return s & 0xFFFF && !(s >>> 31); });
            block();
            if (other || r.u16(player + 0x24)) { others++; continue; }
            const ours = sampled(c);
            a.forEach((x, i) => { if (back < 0 || back === i) x.add(theirs(r, i), ours); });
            if (++n === 60) back = a.map((x) => x.get()[0]).reduce((p, v, i, all) => v > all[p] ? i : p, 0);
        }
        const [like, level] = a[Math.max(back, 0)].get();
        check(n > 100 && like > 0.95 && Math.abs(level - 1) < 0.05, `the original starts its menu music in frame ${from}: ${n} frames alone, alike ${like.toFixed(3)}, level ${level.toFixed(2)}; ${others} frames with effects or fading left out`);
        process.exit(bad ? 1 : 0);
    }
})();
