// A game of several begins from the single-player file of player 1, in any state and in any place: every console must stay
// equal, only that file may change, and the file must go on in single play afterwards.
// The image goes through katam_save_finish_tutorial() first, as in the app; "raw" leaves that out.
//   node save_session.js [frames] [raw]      needs "make -C port/core save"
'use strict';
const { Core, players, offline, tourist, doors } = require('./core.js');
const S = require('./save_format.js');
const frames = Number(process.argv[2] || 5000), raw = process.argv[3] === 'raw';
let bad = 0;
const check = (ok, ...what) => { if (!ok) { bad++; console.log('FAIL', ...what); } };
const sram = (c) => Buffer.from(c.bytes('sram').slice(0, S.SIZE)), room = (c, i) => c.u16(0x02020EE0 + i * 0x1A8 + 0x60);

(async () => {
    const P = await S.program(), won = S.complete(), late = S.visited(200);
    won.writeUInt16LE(10000, 0x30A);
    late.writeUInt16LE(9999, 0x30A);
    const files = { empty: null, 'new game': S.story(0), 'in the tutorial': S.story(100), 'before the first cutscene': S.story(200), 'just begun': S.story(300),
        'some rooms': S.visited(120), 'after the ending': late, '100 percent': S.complete(), '100 percent, seen': won };
    const other = [S.visited(11), S.visited(22), S.visited(33)];
    for (const [name, data] of Object.entries(files)) for (const [place, mask] of [[0, 15], [1, 3], [2, 7]]) {
        const host = S.image(other.map((d, i) => i === place ? data : d), place), im = raw ? host : P.finish(host), c = [], title = name + ', file ' + (place + 1) + ', players ' + mask;
        for (let s = 0; s < 4; s++) if (mask >> s & 1) { const x = await Core.open(im); x.start(mask, s, 77); c.push(x); }
        const next = players(place + 3), tour = tourist(place + 3, doors(c[0]));
        let differ = 0, start;
        for (let f = 1; f <= frames; f++) {
            const k = next();
            tour(c);
            for (const x of c) x.frame(k, 0, 3);
            if (f === 1) start = [0, 1, 2, 3].map((i) => room(c[0], i));
            if (f < 200 || f % 50 === 0) { const h = c[0].hash().total; differ += c.some((x) => x.hash().total !== h); }
        }
        const end = sram(c[0]);
        check(!differ, title, 'consoles differ in', differ, 'looks');
        check(c.every((x) => sram(x).equals(end)), title, 'saves differ');
        check(start.every((r) => r === 801), title, 'begins in', start.join());
        for (let i = 0; i < 3; i++) if (i !== place) check(S.fileOf(end, i).equals(S.fileOf(im, i)) && S.fileOf(end, i, 1).equals(S.fileOf(im, i, 1)), title, 'changed file', i + 1);
        const before = P.files(host).files[place], after = P.files(end), f = after.files[place];
        check(f.valid && f.percent >= before.percent && after.last === place, title, JSON.stringify(after));
        check([-1, place].includes(P.changed(im, end)), title, 'changed', P.changed(im, end));
        // Back into single play, into another place.
        const to = (place + 1) % 3, back = P.copy(S.image(other), to, end, place), one = await Core.open(back), press = offline(4);
        for (let t = 0; t < 4000; t++) one.frame(press(), 0, 3);
        const own = P.files(sram(one)), story = one.u16(0x0203AD2C);
        check(one.u16(0x0203AD48) === to && one.u8(0x0203AD30) === 1 && story >= 300, title, 'single play: file', one.u16(0x0203AD48), 'story', story);
        check(own.files[to].valid && own.files[to].percent >= f.percent, title, 'single play', JSON.stringify(own));
        // With all the rest that can be had after the tutorial the file reaches 100 percent, unless the tutorial is missing.
        const rest = S.complete(), full = Buffer.from(S.fileOf(sram(one), to).subarray(8));
        rest[0x2DE] &= ~1; rest[0x2FA] &= ~1;
        for (let i = 0; i < S.DATA - 2; i++) full[i] |= rest[i];
        full.writeUInt16LE(9999, 0x30A);
        const most = P.files(S.image([full])).files[0].percent, had = data && data[0x2DE] & 1;
        check(most === (raw && !had ? 99 : 100), title, 'can reach', most);
        console.log(bad ? '   ' : 'ok ', title + ':', before.percent, '->', f.percent, '%, single play', own.files[to].percent, '%, story', S.fileOf(end, place).readUInt16LE(8 + 0x30A) + ', can reach ' + most + ' %');
    }
    console.log(bad ? 'FAIL save_session: ' + bad + ' wrong' : 'ok  save_session');
    process.exit(bad ? 1 : 0);
})();
