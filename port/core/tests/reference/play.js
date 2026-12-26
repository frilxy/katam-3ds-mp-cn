// Plays the original and our core with the same buttons and compares them after every game frame.
//   node play.js [seed] [frames] [warp every n frames, 0 = never] [tour | sub0 | sub1 | sub2]
// sub0 to sub2 go through the menu into one of the three sub-games and play it.
// With `tour` the warps go through every room a door leads to, bosses longer, and with each one Kirby
// gets the next copy ability and full health, written into both.
'use strict';
const { Core, offline, doors, fn } = require('../core.js');
const { Ref, Compare, ourFrame, tasks, codeAt, at, where } = require('./reference.js');
const [seed = 1, frames = 3600, warp = 0] = process.argv.slice(2, 5).map(Number), touring = process.argv[5] === 'tour';
const sub = /^sub[012]$/.test(process.argv[5] || '') ? +process.argv[5][3] : -1;
const BOSSES = [324, 417, 516, 710, 738, 219, 822, 230, 740, 825, 210, 420, 508, 224, 317, 403, 176, 323, 514, 177, 318, 148, 526, 557, 609, 232, 539];
const ABILITIES = 27, HP = 0x100, MAX_HP = 0x101, LIVES = 0x102, ABILITY = 0x103, ANIMATION = 0xD4, TRANSITIONING = 0xDD, STATE = 0x78;
const GAIN = at('sub_0805C618');
let ourGain = 1;
while (ourGain < 4000 && fn(ourGain) !== 'sub_0805C618') ourGain++;
const hex = (v) => typeof v === 'number' ? '0x' + v.toString(16) : v;

// Choose the file, go down to the sub-games, enter, go down to one of them, start it, play.
let x = seed * 7919 + 1, held = 0, until = 0;
function subgame(f) {
    const r = (n) => { x = (Math.imul(x, 1103515245) + 12345) & 0x7fffffff; return (x >> 8) % n; };
    if (f < 165) return f % 12 < 3 ? (f % 240 < 12 ? 8 : 1) : 0;
    const taps = [[200, 1], [320, 0x80], [380, 1], [440, sub > 0 ? 0x80 : 0], [470, sub > 1 ? 0x80 : 0], [520, 1], [600, 1]]; // the last one: one player
    if (f < 760) return (taps.find(([a]) => f >= a && f < a + 4) || [0, 0])[1];
    if (f >= until) { held = held ? 0 : [1, 1, 1, 1, 0x80, 0x10, 0x20, 0x40][r(8)]; until = f + 4 + r(16); }
    return held;
}

(async () => {
    const r = await Ref.open(), c = await Core.open(), cmp = new Compare(r, c), next = offline(seed), list = doors(c);
    const slow = [], rooms = new Set(), kirby = at('gKirbys');
    // One door per room, in an order that depends on the seed.
    const tour = [...new Map(list.map((d) => [d[0], d])).values()], used = new Set();
    for (let i = tour.length - 1, x = seed; i > 0; i--) { x = Math.imul(x, 1103515245) + 12345 >>> 1; const j = x % (i + 1); [tour[i], tour[j]] = [tour[j], tour[i]]; }
    const both = (values) => { for (const [o, v] of values) r.m.HEAPU8[r.offset(kirby + o)] = c.m.HEAPU8[kirby + o] = v; };
    let due = 0, stop = 0, want = -1;
    const names = new Set(), reads = new Map();
    let outside = r.m._gba_info(4);
    let left = 0, pictures = 0, bad = 0, mirrored = 0;
    let f = 0;
    for (; f < frames; f++) {
        const k = sub < 0 ? next() : [subgame(f), 0, 0, 0];
        if ((k[0] & 15) === 15) k[0] &= ~8;
        if (touring && f > due + 300) k[0] = f % 60 < 4 ? (f % 120 < 60 ? 8 : 1) : 0; // out of menus
        if (warp && f > 2600 && r.u32(at('gGameplayHudTask')) && (touring ? f >= due : f % warp === 0)) {
            const d = touring ? tour[stop % tour.length] : list[(f * 7 + seed * 13) % list.length];
            const x = r.call('sub_080551FC', kirby, ...d) & 1, y = c.m._NodeWarp(0, ...d) & 1;
            if (x !== y) console.log('frame', f, 'warp accepted by one only', x, y);
            if (touring && x) {
                want = (stop + seed) % ABILITIES;
                stop++;
                due = f + (BOSSES.includes(d[0]) ? warp * 5 : warp);
                both([[HP, r.u8(kirby + MAX_HP)], [LIVES, 3]]);
            }
        }
        // From standing still into the state in which the game itself hands out an ability.
        if (want >= 0 && f > due - warp * 0.7 && r.u16(kirby + ANIMATION) === 0 && !(r.u32(kirby + 8) & 0x3800B00)) {
            both([[TRANSITIONING, want], [ANIMATION + 2, 0x16], [ANIMATION + 3, 0]]);
            r.m.HEAPU32[r.offset(kirby + STATE) >> 2] = GAIN | 1;
            c.m.HEAPU32[kirby + STATE >> 2] = ourGain;
            used.add(want);
            want = -1;
        }
        let t;
        try { t = r.frame(k); } catch (e) { console.log(String(e), 'at frame', f, 'room', r.u16(kirby + 0x60), 'ability', r.u8(kirby + ABILITY), 'animation', r.u16(kirby + ANIMATION)); bad++; break; }
        const mine = ourFrame(c, k);
        rooms.add(r.u16(kirby + 0x60));
        if (r.m._gba_info(4) !== outside) { const n = where((r.m._gba_info(6) >>> 0) - 4) + ' (address ' + hex(r.m._gba_info(5) >>> 0) + ', room ' + r.u16(kirby + 0x60) + ')'; reads.set(n, (reads.get(n) || 0) + 1); outside = r.m._gba_info(4); }
        if (t.vblanks > 1) slow.push([f, t.vblanks, r.u16(kirby + 0x60), mine]);
        for (let i = 0; i < 0x668 && !mirrored; i += 4) if (r.u32(0x020096C8 + i)) { mirrored = f; console.log('frame', f, 'room', r.u16(kirby + 0x60), 'gCurLevelInfo[0xFF] is no longer zero, at +0x' + i.toString(16)); }
        const d = cmp.state();
        if (d.length) {
            bad++;
            console.log('frame', f, 'room', r.u16(kirby + 0x60), 'after', t.vblanks, 'VBlanks:', d.length, 'differences');
            for (const e of d.slice(0, 24)) console.log('  ', e.label + ' ' + e.field, 'original', hex(e.ref), 'ours', hex(e.ours));
            if (++left >= 3) break;
        }
        if (sub >= 0) for (const e of tasks(r)) names.add((codeAt.get(e.main - 1) || '?'));
        const p = cmp.picture();
        if (p.length && pictures++ < 5) console.log('picture, frame', f, p.join('; '));
    }
    console.log(bad ? 'FAIL' : 'ok', 'seed', seed, f, 'game frames,', rooms.size, 'rooms,', pictures, 'frames with another picture,', slow.length, 'frames slower than one VBlank');
    if (cmp.reached) console.log('note a task of the original lies in gCurLevelInfo[0xFF] in', cmp.reached, 'frames');
    if (touring) console.log('note', stop, 'warps,', used.size, 'abilities');
    if (sub >= 0) console.log('note tasks', [...names].join(' '));
    console.log('slow [frame, VBlanks, room, our turns]:', slow.sort((a, b) => b[1] - a[1]).slice(0, 80).map((s) => s.join('/')).join(' '));
    if (cmp.alias.size) console.log('merged functions:', [...cmp.alias].map((a) => a.join('=')).join(' '));
    if (cmp.unset.size) console.log('never written since allocated:', [...cmp.unset].slice(0, 40).map((a) => a.join(' x')).join('; '));
    for (const [kind, text] of [[1, 'the original reads allocated but unwritten memory:'], [2, 'the original reads freed memory:']])
        if (r.unsetReads(kind).length) console.log(text, r.unsetReads(kind).join(', '));
    if (cmp.loose.size) console.log('pointers to blocks that never were a pair:', [...cmp.loose].map((a) => a.join(' x')).join('; '));
    if (reads.size) console.log('the original reads outside memory (last one of a frame), frames:', [...reads].map((e) => e.join(' x')).join(', '));
    process.exit(bad ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(2); });
