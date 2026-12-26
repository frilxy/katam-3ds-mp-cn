// katam_save.c against the game: every state of a file is copied into every place, then the game itself starts
// from the image, shows its file select, loads the file, is played and saves again.
// Next to it the same with the file in place 1, where the game reads it as well. Needs "make -C port/core save".
//   node save_copy.js [frames of play]
'use strict';
const fs = require('fs'), path = require('path');
const { Core, offline, tourist, doors, OUT } = require('./core.js');
const S = require('./save_format.js');
const frames = Number(process.argv[2] || 4000), READY = 1500, NAMES = ['1', '2', '3'];
let bad = 0, checks = 0;
const check = (ok, ...what) => { checks++; if (!ok) { bad++; console.log('FAIL', ...what); } };
const sram = (c) => Buffer.from(c.bytes('sram').slice(0, S.SIZE));

// The save memory after some play of one person, from an image or from nothing. A tour opens rooms.
async function play(im, n, seed, seen) {
    const c = await Core.open(im), press = offline(seed), tour = tourist(seed, doors(c));
    for (let f = 1; f <= READY + n; f++) {
        if (f > READY + 100) tour([c]);
        c.frame(press(), 0, 3);
        if (!seen) continue;
        if (f === 300) seen.percent = [0, 1, 2].map((i) => c.u16(0x0203ACB0 + 2 * i));
        if (f === READY) Object.assign(seen, { file: c.u16(0x0203AD48), data: S.inGame(c), room: c.u16(0x02020EE0 + 0x60), hash: c.hash().total });
        if (f === READY + n) seen.end = { hash: c.hash().total, data: S.inGame(c) };
    }
    return sram(c);
}

// The save memory after the game has started from an image. If a part is damaged it says so and waits for the
// beam of the screen and for a button, so both are moved here with each look at them (katam-scan.wasm).
let scan;
async function boot(im) {
    scan = scan || new WebAssembly.Module(fs.readFileSync(path.join(OUT, 'katam-scan.wasm')));
    let line = 0, mem;
    const load = (id, bytes, offset, ptr) => {
        const a = (ptr >>> 0) + offset, m = mem;
        if (a === 0x04000006) new Uint16Array(m.buffer)[a >> 1] = line = (line + 1) % 227;
        else if (a === 0x04000130) new Uint16Array(m.buffer)[a >> 1] ^= 1;
        return ptr;
    };
    const c = await Core.open(im, null, { instantiateWasm: (imports, done) => {
        for (const { module, name } of WebAssembly.Module.imports(scan)) {
            if (name === 'load_ptr') imports[module][name] = load;
            else if (name === 'store_ptr') imports[module][name] = (id, bytes, offset, ptr) => ptr;
            else if (imports[module][name] === undefined) imports[module][name] = (id, v) => v;
        }
        WebAssembly.instantiate(scan, imports).then((i) => { mem = Object.values(i.exports).find((e) => e instanceof WebAssembly.Memory); done(i); });
        return {};
    } });
    return sram(c);
}

(async () => {
    const P = await S.program(), states = [];
    const empty = S.image([]), blank = Buffer.alloc(S.SIZE, 0xff);
    const file = (im, i = 0) => Buffer.from(S.fileOf(im, i).subarray(8));
    states.push(['tutorial, by the game', file(await play(blank, 300, 1))]);
    for (const [seed, n] of [[1, 3000], [2, 12000], [3, 30000], [4, 60000]]) states.push(['tour of ' + n + ' frames, by the game', file(await play(S.image([S.story(300)]), n, seed))]);
    states.push(['before the first cutscene', S.story(200)], ['100 percent', S.complete()]);

    const own = [S.story(300, { [0xA0 + 40]: 0x8000 }), S.story(100), file(await play(S.image([S.story(300)]), 5000, 9))];
    for (const [name, data] of states) for (let to = 0; to < 3; to++) {
        const src = S.image([null, data, null]), dst = S.image(own, 0);
        dst.fill(0xA5, S.AREA + 100, S.AREA + 200); // not the game's
        const got = P.copy(dst, to, src, 1), title = name + ' -> ' + NAMES[to];
        if (!got) { check(false, title, 'refused'); continue; }
        // Bytes: exactly what an image made for this looks like.
        const want = S.image(own.map((d, i) => i === to ? data : d), to);
        dst.copy(want, S.AREA, S.AREA);
        check(got.equals(want), title, 'other bytes than expected');
        const says = P.files(got), a = {}, b = {};
        check(says.kind === 'ok' && says.last === to && says.files.every((f) => f.valid && f.used), title, JSON.stringify(says));
        // The game with the copy, and with the same file in place 1.
        const after = await play(got, frames, 5, a), other = await play(S.image([data]), frames, 5, b);
        check(says.files.every((f, i) => f.percent === a.percent[i]), title, 'percent', JSON.stringify(says.files), a.percent);
        check(a.file === to && b.file === 0, title, 'file', a.file, b.file);
        check(a.data.equals(b.data) && a.room === b.room && a.hash === b.hash, title, 'not the same game after loading');
        check(a.end.data.equals(b.end.data) && a.end.hash === b.end.hash, title, 'not the same game after', frames, 'frames');
        for (const copy of [0, 1]) for (let i = 0; i < 3; i++) check(S.fileOf(after, i, copy).equals(i === to ? S.fileOf(other, 0, copy) : S.fileOf(got, i, copy)), title, 'file', NAMES[i], 'copy', copy, 'afterwards');
        check(P.changed(got, after) === (S.fileOf(got, to).equals(S.fileOf(after, to)) ? -1 : to), title, 'changed file', P.changed(got, after));
        console.log('ok ', title + ':', says.files[to].percent, '%, room', a.room);
    }
    // The game writes the same file into each place as into the first.
    const natural = [];
    for (let to = 0; to < 3; to++) {
        const before = S.image([], to), after = await play(before, 6000, 6);
        natural.push(S.fileOf(after, to));
        check(P.changed(before, after) === to, 'the changed file is not', to, 'but', P.changed(before, after));
    }
    check(natural.every((n) => n.equals(natural[0])), 'the game writes different files into its places');

    // Blank, damaged and foreign images. The game's own repair is the measure.
    const data = states[2][1], src = S.image([data]);
    for (const fill of [0xff, 0]) {
        const b = Buffer.alloc(S.SIZE, fill), game = await boot(b), got = P.copy(b, 1, src, 0), formatted = P.copy(game, 1, src, 0);
        check(P.files(b).kind === 'blank' && P.files(b).files.every((f) => !f.used && !f.valid), 'blank', fill, JSON.stringify(P.files(b)));
        check(got && got.subarray(0, S.AREA).equals(formatted.subarray(0, S.AREA)), 'a blank image is not formatted as by the game', fill);
        check(P.repair(b).lost === 0 && P.repair(b).image.equals(game), 'blank image, repair', fill);
        check(P.changed(b, game) === -1 && P.changed(b, got) === 1, 'formatting counts as a change', fill);
    }
    let seed = 1;
    const r = (n) => { seed = (Math.imul(seed, 1103515245) + 12345) & 0x7fffffff; return (seed >> 8) % n; };
    const kinds = {};
    let lost = 0;
    for (let t = 0; t < 300; t++) {
        const im = S.image([0, 1, 2].map(() => states[r(states.length)][1]), r(3)), hits = 1 + r(8);
        for (let h = 0; h < hits; h++) { const at = r(S.AREA), n = 1 + r(t % 3 ? 4 : 1600); for (let i = at; i < Math.min(S.AREA, at + n); i++) im[i] = r(256); }
        const says = P.files(im), fixed = await boot(im), again = P.files(fixed);
        kinds[says.kind] = (kinds[says.kind] || 0) + 1;
        const mine = P.repair(im), plain = await Core.open(mine.image); // must not wait for a button
        check(mine.image.equals(fixed) && sram(plain).equals(fixed), 'repaired in another way than by the game', t);
        check(mine.lost === says.files.reduce((l, f, i) => l | !f.valid << i, 0), 'lost files', mine.lost, JSON.stringify(says));
        check(P.changed(im, fixed) === -1, 'a repair counts as a change', t);
        check(says.last < 0 ? again.last === 0 : again.last === says.last, 'last file', says.last, again.last);
        says.files.forEach((f, i) => {
            const after = S.fileOf(fixed, i), was = [0, 1].some((k) => S.fileOf(im, i, k).equals(after));
            lost += !f.valid;
            // Sound: the game keeps a copy as it was. Not sound: it clears the file.
            check(f.valid ? was : after.subarray(8).every((b) => b === 0), 'damaged image', t, 'file', NAMES[i], JSON.stringify(f));
            if (f.valid) check(f.percent === again.files[i].percent, 'percent of the copy that the game takes');
            const copied = P.copy(S.image(own), 0, im, i);
            check(f.valid === !!copied, 'copy of a damaged file', t, i);
            if (copied) check(S.fileOf(copied, 0).equals(after), 'copied another copy than the game takes', t, i);
        });
    }
    for (let t = 0; t < 200; t++) { const im = Buffer.alloc(S.SIZE); for (let i = 0; i < S.SIZE; i++) im[i] = r(256); check(P.files(im).kind === 'bad' && !P.copy(im, 0, src, 0) && !P.copy(empty, 0, im, 0), 'foreign image'); }
    check(!P.copy(empty, 0, empty, 0), 'an empty file was copied');
    for (const [to, from] of [[-1, 0], [3, 0], [0, -1], [0, 3]]) check(!P.copy(empty, to, src, from), 'numbers out of range');
    const three = S.image([data, data, data]);
    check(P.changed(three, S.image([data, null, data])) === 1 && P.changed(three, S.image([null, null, data])) === -1 && P.changed(three, S.image([data, data, data], 2)) === -1, 'erased files');
    console.log(bad ? 'FAIL' : 'ok ', 'save_copy:', checks, 'checks,', bad, 'wrong; damaged images', JSON.stringify(kinds), 'with', lost, 'lost files');
    process.exit(bad ? 1 : 0);
})();
