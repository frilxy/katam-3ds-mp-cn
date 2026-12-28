// KatamStartMenu(): play that begins on the page with START GAME, with the first file chosen, and is over where the game would
// show the title screen or the three files again. Everything in between must be what the game does after its own title
// screen: the same buttons, and from START GAME on the same pictures and the same memory.
//   node one_file.js [seed]
'use strict';
const crypto = require('crypto');
const S = require('./save_format.js');
const { Core, tasks, fn, player } = require('./core.js');
const seed = +(process.argv[2] || 1);
const A = 1, B = 2, START = 8, LEFT = 32, UP = 64, DOWN = 128, RANDOM = 0x030068D8;
const MENU = 'sub_08141E74', INTERACTIVE = 'sub_0813D784';
let bad = 0;
const say = (ok, text) => { console.log(ok ? 'ok' : 'FAIL', text); bad += !ok; };
const on = (c, name) => tasks(c).some((t) => fn(t.main) === name);
const state = (c) => { // where the file menu is
    for (const t of tasks(c)) if (fn(t.main) === MENU) return fn(c.u32(t.p + 0x9CC));
    return null;
};
const picture = (c) => { const p = c.m._NodeFramebuffer(); return crypto.createHash('sha1').update(c.m.HEAPU8.subarray(p, p + 240 * 160 * 4)).digest('hex'); };
const press = (c, key, wait = 12) => { for (let i = 0; i < wait; i++) c.frame([i < 3 ? key : 0, 0, 0, 0], 0, 0); };
const until = (c, what, most = 1500) => { for (let i = 0; i < most; i++) { if (what()) return i; c.frame([0, 0, 0, 0], 0, 0); } return -1; };

const startGame = (c) => { press(c, 0); press(c, A, 3); until(c, () => state(c) === 'sub_0813DB74'); press(c, 0, 20); press(c, A, 3); return until(c, () => !state(c)); };

async function short(sram) {
    const c = await Core.open(sram);
    c.m._KatamStartMenu();
    return c;
}
async function long(sram) { // through the title screen
    const c = await Core.open(sram);
    for (let f = 0; f < 3000 && state(c) !== INTERACTIVE; f++) c.frame([f % 30 < 3 ? (state(c) ? A : START) : 0, 0, 0, 0], 0, 0);
    return c;
}

async function same(what, sram) {
    const a = await short(sram), b = await long(sram), k = player(seed * 16 + 1);
    const ready = until(a, () => state(a) === INTERACTIVE);
    for (const c of [a, b]) startGame(c);
    // Chance goes by how long the menu was open. From here on it is the same, and so is the number of frames.
    for (const c of [a, b]) c.m.HEAPU32[RANDOM >> 2] = 12345;
    let differ = 0, first = 0, rooms = new Set();
    for (let f = 1; f <= 6000; f++) {
        const key = f < 1200 ? 0 : f < 2600 ? (f % 40 < 3 ? A | START : 0) : k();
        for (const c of [a, b]) c.frame([key, 0, 0, 0], 0, 0);
        const equal = picture(a) === picture(b) && Buffer.from(a.bytes('sram')).equals(b.bytes('sram'));
        if (!equal) differ++, first = first || f;
        if (process.env.OUT && (f === 1 || f === 60 || f === 600 || f === 1500 || f === 3000 || f === 5999)) a.ppm(`${process.env.OUT}/${f + 10000}a.ppm`), b.ppm(`${process.env.OUT}/${f + 10000}b.ppm`);
        rooms.add(a.u16(0x02020EE0 + 0x60));
    }
    say(ready > 0 && ready < 30 && !differ && !a.m._KatamSessionOver(), `${what}: can be used after ${ready} frames; 6000 frames from START GAME on, ${rooms.size} rooms, ${differ} differ${first ? ' from ' + first : ''}`);
}

async function ends(what, sram, keys, check) {
    const c = await short(sram);
    until(c, () => state(c) === INTERACTIVE);
    keys(c);
    const seen = new Set();
    let n = 0;
    for (; n < 400 && !c.m._KatamSessionOver(); n++) c.frame([0, 0, 0, 0], 0, 0), seen.add(state(c));
    const files = [...seen].filter((s) => s === 'sub_0813C5D0' || s === 'sub_0813C6A0' || s === 'sub_0813CA24'); // the page with the files
    const last = picture(c);
    say(n < 400 && !files.length && !on(c, 'TitleScreenMain'), `${what}: over after ${n} frames, without the page with the files${check ? ', ' + check(c) : ''}`);
    c.frame([0, 0, 0, 0], 0, 0);
    say(c.m._KatamSessionOver() && state(c) === 'sub_0813C414' && last, `${what}: it stays over`);
}

(async () => {
    const some = S.image([S.visited(100)]), P = await S.program();
    { // no paint is chosen, as after the original's own menu: the collection room compares with it
        const a = await short(null), b = await long(null);
        until(a, () => state(a) === INTERACTIVE);
        const [x, y] = [a, b].map((c) => c.u16(0x0203ADE0) << 16 >> 16);
        say(x === -1 && y === -1, `spray paint before the first choice: ${x}, through the title screen ${y}`);
    }
    await same('a new save', null);
    await same('a save in play', some);
    await same('a save in the tutorial', S.image([S.story(100)]));
    await ends('back', some, (c) => press(c, B, 3), (c) => {
        const f = P.files(Buffer.from(c.bytes('sram').subarray(0, S.SIZE))).files[0];
        if (!f.used) bad++;
        return f.percent + ' %';
    });
    await ends('erase', some, (c) => { press(c, UP); press(c, A, 60); press(c, LEFT); press(c, A, 40); press(c, LEFT); press(c, A, 3); }, (c) => {
        const f = P.files(Buffer.from(c.bytes('sram').subarray(0, S.SIZE))).files[0];
        if (f.used) bad++, console.log('FAIL the file is still there');
        return f.used ? 'not erased' : 'the file is empty';
    });
    { // the other pages come back to the first one, and then START GAME still works
        const c = await short(some);
        until(c, () => state(c) === INTERACTIVE);
        press(c, DOWN); press(c, A, 60);
        const sub = state(c);
        press(c, A, 60); press(c, A, 90); // into the first one, for one person
        const game = state(c);
        press(c, B); until(c, () => state(c)); press(c, 0, 60); // and out of it before it begins
        press(c, B, 60);
        const back1 = state(c);
        press(c, DOWN); press(c, A, 120);
        const room = state(c);
        press(c, B, 120);
        const back2 = state(c);
        const none = !c.m._KatamSessionOver();
        press(c, UP); press(c, UP); startGame(c);
        say(sub !== INTERACTIVE && !game && back1 === INTERACTIVE && !room && back2 === INTERACTIVE && none && !state(c) && !c.m._KatamSessionOver(), `a sub-game and the collection room, each and back, then START GAME`);
    }
    process.exit(bad ? 1 : 0);
})();
