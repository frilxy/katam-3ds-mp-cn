// KatamStartRoom(): the collection room alone. It must be the room that the game shows behind its own title screen and file
// menu: the same buttons give the same pictures, frame by frame. It ends with B, says which colour was chosen, and leaves
// the save memory alone. In slots 1 to 3 the Kirby without a paint has the colour it will have in the game.
// The fifth row is ours: port/core/paint_room.inc.
//   node room.js
'use strict';
const crypto = require('crypto');
const S = require('./save_format.js');
const { Core, tasks, fn } = require('./core.js');
const A = 1, B = 2, START = 8, RIGHT = 16, LEFT = 32, UP = 64, DOWN = 128, OWN = 0xFF, OURS = 14;
const TREASURES = 0x2DE, PAINTS = TREASURES + 20, CHOSEN = 0x0203ADE0, ROOM = 0x02020EE0 + 0x60, COLOUR = 0x0203AD1C;
let bad = 0;
const say = (ok, text) => { console.log(ok ? 'ok' : 'FAIL', text); bad += !ok; };
const state = (c, main, at) => { for (const t of tasks(c)) if (fn(t.main) === main) return fn(c.u32(t.p + at)); return null; };
const menu = (c) => state(c, 'sub_08141E74', 0x9CC), room = (c) => state(c, 'sub_08145620', 0x38);
const picture = (c) => { const p = c.m._NodeFramebuffer(); return crypto.createHash('sha1').update(c.m.HEAPU8.subarray(p, p + 240 * 160 * 4)).digest('hex'); };
const frame = (c, key = 0) => c.frame([key, 0, 0, 0], 0, 0);
const press = (c, key, wait = 12) => { for (let i = 0; i < wait; i++) frame(c, i < 3 ? key : 0); };
const until = (c, what, most = 3000) => { for (let i = 0; i < most; i++) { if (what()) return i; frame(c); } return -1; };
const paint = (c, slot) => [...c.m.HEAPU16.subarray((0x05000200 + slot * 32) >> 1, (0x05000200 + slot * 32 + 32) >> 1)].join();

async function alone(treasures, slot = 0, colour = OWN, sram = null) {
    const c = await Core.open(sram), p = c.m._malloc(36);
    c.m.HEAPU8.set(treasures, p);
    c.m._KatamStartRoom(p, slot, colour);
    c.m.HEAPU8.fill(0xEE, p, p + 36);
    return c;
}
async function behind(sram) { // through the title screen and the first file
    const c = await Core.open(sram);
    for (let f = 0; f < 3000 && menu(c) !== 'sub_0813D784'; f++) frame(c, f % 30 < 3 ? (menu(c) ? A : START) : 0);
    press(c, DOWN); press(c, DOWN);
    press(c, A, 3);
    if (until(c, () => room(c)) < 0) throw Error('the way through the menu does not lead to the room');
    return c;
}
const ready = (c) => until(c, () => room(c) === 'sub_0814405C');

async function same(what, data) {
    const sram = S.image([data]), a = await alone(data.subarray(TREASURES, TREASURES + 36), 0, OWN, sram), b = await behind(sram);
    const save = Buffer.from(a.bytes('sram')).toString('latin1'), wait = [ready(a), ready(b)];
    let x = 77, left = 0, key = 0, differ = 0, first = 0;
    const r = (n) => { x = (Math.imul(x, 1103515245) + 12345) & 0x7fffffff; return (x >> 8) % n; }, seen = new Set(), chosen = new Set();
    // The clock of the moving background goes by how long each has been open.
    for (const c of [a, b]) for (const t of tasks(c)) if (fn(t.main) === 'sub_08145620') c.m.HEAPU8[t.p] = 0;
    const back = [a, b].map((c) => c.bytes('pltt').slice(8, 14));
    for (let i = 0; i < 4 && String(a.bytes('pltt').slice(8, 14)) !== String(b.bytes('pltt').slice(8, 14)); i++) until(a, () => String(a.bytes('pltt').slice(8, 14)) !== String(back[0]), 16);
    for (let f = 1; f <= 8000; f++) {
        // B only where it goes back to the pictures, not out of the room.
        if (left-- <= 0) key = [RIGHT, LEFT, UP, DOWN, A, A, room(a) === 'sub_08144A0C' || room(a) === 'sub_08144AA4' ? B : 0, 0, START][r(9)], left = r(12) + 1;
        const k = left < 1 ? 0 : key;
        for (const c of [a, b]) frame(c, k);
        const equal = room(a) === room(b) && a.u16(CHOSEN) === b.u16(CHOSEN) && picture(a) === picture(b);
        if (!equal) differ++, first = first || f;
        if (process.env.OUT && f % 400 === 1) a.ppm(`${process.env.OUT}/${what[0]}${f + 10000}a.ppm`), b.ppm(`${process.env.OUT}/${what[0]}${f + 10000}b.ppm`);
        seen.add(room(a)), chosen.add(a.m._KatamRoomColour());
    }
    say(!differ && wait[0] > 0 && wait[0] < 30 && !a.m._KatamSessionOver(), `${what}: open after ${wait[0]} frames; 8000 frames like the one behind the menu, ${seen.size} states, colours ${[...chosen].sort((p, q) => p - q)}; ${differ} differ${first ? ' from ' + first : ''}`);
    say(Buffer.from(a.bytes('sram')).toString('latin1') === save, `${what}: the save memory is untouched`);
}

(async () => {
    const all = S.complete(), some = S.visited(40), none = S.visited(8);
    some[TREASURES] = 0x31, some.writeUInt32LE(0x0A05, PAINTS), some.writeUInt32LE(0x0C3, PAINTS + 4), some.writeUInt32LE(0x21, PAINTS + 8), some.writeUInt16LE(1, PAINTS + 12);
    await same('everything found', all);
    await same('some of it', some);
    await same('nothing', none);
    const have = all.subarray(TREASURES, TREASURES + 36);
    { // out of it
        const c = await alone(have);
        ready(c);
        press(c, 0, 20);
        const last = picture(c);
        frame(c, B);
        let n = 1, dark = 0;
        for (; n < 20 && !c.m._KatamSessionOver(); n++) frame(c), dark += picture(c) !== last;
        say(n < 4 && !dark, `B: over after ${n} frames, the picture has not begun to fade`);
        say(c.m._KatamRoomColour() === OWN, 'no paint was chosen');
    }
    // The first two rows begin with a paint each: the slot's own colour, then 0, 1, 2 and 3; below them 4 to 8.
    for (const slot of [0, 1, 2, 3]) {
        const c = await alone(have, slot), look = await alone(have, 0, slot), other = await alone(have, 0, 9);
        for (const x of [c, look, other]) ready(x), press(x, 0, 20);
        const own = paint(c, 10);
        say(own === paint(look, 10) && own !== paint(other, 10), `slot ${slot}: the Kirby without a paint has colour ${slot}`);
        press(c, DOWN); press(c, A, 60); // paint 0x105
        const four = c.m._KatamRoomColour(), then = paint(c, 10);
        press(c, UP);
        let wrong = 0;
        for (let i = 0; i < 60; i++) { frame(c, i < 3 ? A : 0); wrong += ![own, then].includes(paint(c, 10)); }
        say(four === 4 && then !== own && c.m._KatamRoomColour() === OWN && paint(c, 10) === own && !wrong, `slot ${slot}: a paint gives colour ${four}, the first one its own again, ${wrong} frames in a third colour`);
    }
    { // The colour is told in the frame in which the Kirby shows it, long before the spray is over.
        const c = await alone(have, 1);
        ready(c);
        press(c, 0, 20); press(c, DOWN);
        const own = paint(c, 10);
        let shown = -1, told = -1, spray = 0;
        for (let i = 0; i < 60; i++) {
            frame(c, i < 3 ? A : 0);
            if (shown < 0 && paint(c, 10) !== own) shown = i;
            if (told < 0 && c.m._KatamRoomColour() === 4) told = i;
            spray += room(c) === 'sub_081441A8';
        }
        say(shown >= 0 && told >= 0 && told <= shown && spray > 25, `a paint is shown in frame ${shown} and told in frame ${told}, the spray takes ${spray}`);
    }
    { // The fifth row: ours, 14 to 23, there without any treasure. The first and the last row are next to each other.
        const c = await alone(new Uint8Array(36), 2), got = [], shown = new Set();
        ready(c);
        press(c, UP);
        for (let i = 0; i < 10; i++, press(c, RIGHT)) {
            press(c, A, 60);
            got.push(c.m._KatamRoomColour());
            const box = paint(c, 11), kirby = paint(c, 10);
            shown.add(box === kirby ? box : 'not the one in the box');
        }
        say(got.join() === '14,15,16,17,18,19,20,21,22,23' && shown.size === 10 && c.u16(CHOSEN) === 23, `the fifth row gives colours ${got}, ${shown.size} different ones, each as shown before`);
        press(c, DOWN); press(c, A, 60);
        say(c.m._KatamRoomColour() === OWN, 'from there down to the first field again');
        const back = await alone(new Uint8Array(36), 1, 20), same = await alone(new Uint8Array(36), 1, 6);
        for (const x of [back, same]) ready(x), press(x, 0, 20);
        say(paint(back, 10) === [...shown][6] && paint(same, 10) !== paint(back, 10), 'the room begins with the paint that was chosen');
    }
    { // any treasures, any buttons
        let x = 5, wrong = 0, left = 0;
        const r = (n) => { x = (Math.imul(x, 1103515245) + 12345) & 0x7fffffff; return (x >> 8) % n; }, seen = new Set();
        for (let g = 0; g < 40; g++) {
            const has = Uint8Array.from({ length: 36 }, () => r(256)), c = await alone(has, r(4)), save = Buffer.from(c.bytes('sram')).toString('latin1');
            for (let i = 0, wait = 0, key = 0; i < 1500 && !c.m._KatamSessionOver(); i++) {
                if (wait-- <= 0) key = [A, A, A, B, START, 4, RIGHT, LEFT, UP, DOWN, 0, 512, 256, 15][r(14)], key = key === B && r(6) ? 0 : key, wait = r(10) + 1;
                frame(c, wait < 1 ? 0 : key);
                const k = c.m._KatamRoomColour();
                wrong += k !== OWN && (k > 23 || (k < OURS && !(has[20 + (k >> 3)] >> (k & 7) & 1))), seen.add(k);
            }
            left += c.m._KatamSessionOver(), wrong += Buffer.from(c.bytes('sram')).toString('latin1') !== save;
        }
        say(!wrong && left > 5 && seen.size > 5, `40 rooms with any treasures and buttons: ${left} left with B, ${seen.size} colours, ${wrong} times one that is not there or a changed save`);
    }
    { // and into the game
        const c = await Core.open(S.image([some])), p = c.m._malloc(4);
        c.m.HEAPU8.set([OWN, 9, 23, 13], p);
        c.m._KatamStartSession(7, 1, 5, p);
        for (let i = 0; i < 200; i++) frame(c);
        const colours = [0, 1, 2, 3].map((i) => c.u8(COLOUR + i));
        say(colours.join() === '255,9,23,13' && c.u16(ROOM) !== 0, `a session with the colours ${colours}`);
    }
    process.exit(bad ? 1 : 0);
})();
