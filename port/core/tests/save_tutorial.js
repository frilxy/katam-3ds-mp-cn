// katam_save_finish_tutorial() against the tutorial as the game writes it: tutorial_keys.txt plays it with buttons only, from
// a new cartridge to the hub (a line: frame, buttons from there on, hex). Needs "make -C port/core save".
//   node save_tutorial.js
'use strict';
const fs = require('fs'), path = require('path');
const { Core } = require('./core.js'), S = require('./save_format.js');
const keys = fs.readFileSync(path.join(__dirname, 'tutorial_keys.txt'), 'utf8').trim().split('\n').map((l) => l.split(' ')).map(([f, k]) => [Number(f), parseInt(k, 16)]);
let bad = 0;
const check = (ok, ...what) => { if (!ok) { bad++; console.log('FAIL', ...what); } };
const sram = (c) => Buffer.from(c.bytes('sram').slice(0, S.SIZE)), AREA = (im) => im.subarray(0, S.AREA), START = 384;

(async () => {
    const P = await S.program(), blank = Buffer.alloc(S.SIZE, 0xff);
    for (let place = 0; place < 3; place++) {
        const empty = S.image([], place), seen = new Set(), rooms = new Set(), states = [];
        const c = await Core.open(place ? empty : blank);
        for (let f = 0, i = 0, k = 0; f < 13850; f++) {
            while (i < keys.length && keys[i][0] === f) k = keys[i++][1];
            c.frame([k], 0, 3);
            rooms.add(c.u16(0x02020EE0 + 0x60));
            const im = sram(c), id = S.fileOf(im, place).toString('hex');
            if (f > START && !seen.has(id)) { seen.add(id); states.push(im); }
        }
        const played = sram(c), full = P.finish(played);
        check([803, 804, 805, 801].every((r) => rooms.has(r)) && c.u16(0x0203AD2C) === 300, 'the tutorial was not played to its end', [...rooms].join(), c.u16(0x0203AD2C));
        check(full && full.equals(played), 'a tutorial that was played changes');
        // From every save that the game made on the way, and from nothing, to the same bytes.
        for (const [i, im] of [...states, empty, ...place ? [] : [blank]].entries()) check(AREA(P.finish(im)).equals(AREA(played)), 'not what the game wrote, place', place, 'from save', i);
        console.log(bad ? '   ' : 'ok ', 'place', place + 1 + ':', states.length, 'saves on the way, rooms', [...rooms].filter((r) => r > 0 && r < 0xffff).join());
        if (place) continue;
        const plain = [];
        for (let i = 0; i < S.DATA; i += 2) { const v = S.fileOf(played, 0).readUInt16LE(8 + i); if (v) plain.push(i.toString(16) + '=' + v.toString(16)); }
        console.log('   the file:', plain.join(' '));
    }
    // A file with the gap: healed, and nothing else changes. One without it: untouched, also with a bad second copy.
    const gap = S.complete(), done = S.complete();
    gap[0x2DE] &= ~1; gap[0x2FA] &= ~1;
    for (let place = 0; place < 3; place++) {
        const im = S.image([0, 1, 2].map((i) => i === place ? gap : S.visited(9 + i)), place), out = P.finish(im);
        const want = Buffer.from(gap);
        for (const [o, v] of [[0xA0, 0x8000], [0xA2, 1], [0xA4, 0x8001], [0xA6, 0x8001], [0x2DE, 1], [0x2FA, 1]]) want.writeUInt16LE(want.readUInt16LE(o) | v, o);
        check(P.files(im).files[place].percent === 99 && P.files(out).files[place].percent === 100, 'percent of the gap', P.files(im).files[place].percent, P.files(out).files[place].percent);
        check(out.equals(S.image([0, 1, 2].map((i) => i === place ? want : S.visited(9 + i)), place)), 'the healed file is another');
        check(P.finish(out).equals(out), 'a second time changes something');
        for (const d of [done, want]) {
            const good = S.image([d, d, d], place);
            check(P.finish(good).equals(good), 'a complete file changes');
            good[S.fileAt(place) + S.PART + 50] ^= 1;
            check(P.finish(good).equals(good), 'a complete file with a bad second copy changes');
        }
        const first = S.image([gap, gap, gap], place);
        first[S.fileAt(place) + 50] ^= 1;
        check(S.fileOf(P.finish(first), place).equals(S.fileOf(out, place)), 'a bad first copy');
        first[S.fileAt(place) + S.PART + 50] ^= 1;
        check(P.finish(first) === null, 'a damaged file was accepted');
        const c = await Core.open(out); // the game's own number
        for (let f = 0; f < 300; f++) c.frame([f % 40 < 4 ? f % 80 < 40 ? 8 : 1 : 0], 0, 3);
        check(c.u16(0x0203ACB0 + 2 * place) === 100, 'the file select shows', c.u16(0x0203ACB0 + 2 * place));
    }
    const head = S.image([gap]); head[9] ^= 1; head[21] ^= 1;
    check(P.finish(head) === null, 'an image without a last file was accepted');
    console.log(bad ? 'FAIL' : 'ok ', 'save_tutorial');
    process.exit(bad ? 1 : 0);
})();
