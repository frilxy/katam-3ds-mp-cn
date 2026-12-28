// Losing the last life in the wide picture: "Borrow?" with YES and NO, being asked and giving, waiting because nobody can
// give, coming back, watching the others in the last fights, GAME OVER. For the player himself and as the others see it.
//   node wide_lives.js [scene ...]
// Every letter and picture of the display's layer has to be in the wide picture once, each connected piece of it in one
// piece, and all pieces of a message moved by the same way, with the message in the middle. A console that rolls back all the
// time has to show the same picture and have the same state, and the wide view may not change the game.
// Needs the build of port/ppu/test/wide.mk or screens.mk (WIDE_BUILD).
'use strict';
const { Wide, players, doors, differs } = require('../../ppu/test/wide.js');
const { bosses } = require('./wide_follow.js');
const KIRBY = 0x02020EE0, SIZE = 0x1A8, HP = 0x100, LIVES = 0x102, ROOM = 0x60, MODE = 0x0203AD10, ENDURANCE = 4, CALLING = 0x02021580;
const A = 1, DOWN = 0x80, R = 0x100, NO_VIDEO = 1, DEPTH = 8, W = 400, H = 240, SKY_ROOM = 919;
const ROWS = 31, COLS = 51, LINE = 52, BLANK = 0x184, MESSAGE = [2, 18]; // rows of the original's screen between its upper and lower group
const kirby = (i, o) => KIRBY + i * SIZE + o;

// The display's layer in the original's screen and in the wide picture: Map of "x,y" to map entry, without blank tiles.
function layers(c) {
    const m = c.m, cnt = c.u16(0x0400000A), chars = 0x06000000 + (cnt >> 2 & 3) * 0x4000, screen = 0x06000000 + (cnt >> 8 & 31) * 0x800;
    const kept = new Map(), blank = (e) => { const t = e & 0x3FF; if (!kept.has(t)) kept.set(t, t === BLANK || m.HEAPU8.subarray(chars + t * 32, chars + t * 32 + 32).every((v) => !v)); return kept.get(t); };
    const orig = new Map(), wide = new Map(), front = m._WideTestRoomCells() + ROWS * LINE * 2 + 2 * ROWS + 2, end = front + ROWS * LINE * 2;
    for (let y = 0; y < 20; y++) for (let x = 0; x < 30; x++) { const e = c.u16(screen + (y * 32 + x) * 2); if (!blank(e)) orig.set(x + ',' + y, e); }
    for (let y = 0; y < ROWS; y++) for (let x = m.HEAPU8[end + y]; x < m.HEAPU8[end + ROWS + y]; x++) { const e = c.u16(front + (y * LINE + x) * 2); if (!blank(e)) wide.set(x + ',' + y, e); }
    return { orig, wide, fine: m.HEAPU8[end + 2 * ROWS] || m.HEAPU8[end + 2 * ROWS + 1] };
}
// Pieces: cells that touch, also at a corner.
function pieces(cells) {
    const left = new Map(cells), out = [];
    while (left.size) {
        const piece = [], todo = [left.keys().next().value];
        while (todo.length) {
            const k = todo.pop();
            if (!left.has(k)) continue;
            const [x, y] = k.split(',').map(Number);
            piece.push([x, y, left.get(k)]); left.delete(k);
            for (let dy = -1; dy <= 1; dy++) for (let dx = -1; dx <= 1; dx++) todo.push(x + dx + ',' + (y + dy));
        }
        out.push(piece);
    }
    return out;
}
// What is wrong with the display in this frame, or null. message: rows 2 to 17 are one message.
function display(c, message) {
    const { orig, wide, fine } = layers(c);
    if (fine) return 'the display is not on whole tiles';
    let ways = null;
    for (const piece of pieces(orig)) {
        const [x0, y0, e0] = piece[0], fits = new Set();
        for (const [k, e] of wide) if (e === e0) {
            const [x, y] = k.split(',').map(Number), dx = x - x0, dy = y - y0;
            if (piece.every(([px, py, pe]) => wide.get(px + dx + ',' + (py + dy)) === pe)) fits.add(dx + ',' + dy);
        }
        if (!fits.size) return `a piece of ${piece.length} tiles around ${x0},${y0} is not whole`;
        if (message && piece.every(([, y]) => y >= MESSAGE[0] && y < MESSAGE[1])) ways = ways ? new Set([...ways].filter((w) => fits.has(w))) : fits;
    }
    if (ways && !ways.size) return 'the lines of the message have moved apart';
    if (wide.size !== orig.size) return `${wide.size} tiles in the picture, ${orig.size} in the original`;
    if (message) {
        const own = [...orig.keys()].map((k) => k.split(',').map(Number)).filter(([, y]) => y >= MESSAGE[0] && y < MESSAGE[1]);
        if (!own.length) return 'there is no message';
        const [dx] = [...ways][0].split(',').map(Number), xs = own.map(([x]) => x + dx), middle = (Math.min(...xs) + Math.max(...xs) + 1) * 4;
        if (Math.abs(middle - W / 2) > 12) return `the middle of the message is at ${middle}`;
    }
    return null;
}
const image = (c) => { const p = c.picture(); return { p, bytes: Buffer.from(c.m.HEAPU8.buffer, p.pixels, p.stride * p.height * 2) }; };

// n: players, me: whose console, dead: who runs out of lives, with whom. The rest by the frame since he lost his last life.
const room = (n) => (c) => doors(c).find((d) => d[0] >= n), last = (n) => (c) => bosses(c).find((d) => d[0] === n);
const SCENES = {
    'one player': { n: 1, me: 0, dead: [0], message: false },
    'one no': { n: 2, me: 0, dead: [0], keys: (t) => t > 330 && t < 334 ? DOWN : t > 390 && t < 394 ? A : 0, message: true },
    'one yes': { n: 2, me: 0, dead: [0], keys: (t) => t > 330 && t < 334 ? A : 0, gives: 420, message: true, back: true },
    'up and down': { n: 3, me: 2, dead: [2], keys: (t) => t > 330 && t % 30 < 4 ? [DOWN, 0x40][t / 30 & 1] : 0, message: true },
    'asked': { n: 2, me: 1, dead: [0], keys: (t) => t > 330 && t < 334 ? A : 0, called: true },
    'asked, gives': { n: 3, me: 1, dead: [0], keys: (t) => t > 330 && t < 334 ? A : 0, gives: 460, called: true, back: true },
    'asked in the same room': { n: 4, me: 3, dead: [1], together: true, keys: (t) => t > 330 && t < 334 ? A : 0, gives: 460, called: true, back: true },
    'nobody can give': { n: 4, me: 0, dead: [0], poor: true, keys: (t) => t > 330 && t < 334 ? A : 0, message: true },
    'nobody left': { n: 3, me: 1, dead: [0, 1, 2], message: true },
    'two at once': { n: 4, me: 2, dead: [2, 3], together: true, keys: (t) => t > 330 && t < 334 ? A : 0, message: true },
    'the CPU': { n: 2, me: 0, dead: [2, 3], together: true, back: true },
    'last fight': { n: 2, me: 0, dead: [0], together: true, at: last(910), message: true },
    'last fight, the other': { n: 2, me: 1, dead: [0], together: true, at: last(910) },
    'very last fight': { n: 4, me: 1, dead: [1], together: true, at: last(919) },
    'endurance': { n: 4, me: 0, dead: [0], together: true, endurance: true, message: true },
    'endurance, all': { n: 2, me: 1, dead: [0, 1], together: true, endurance: true, screen: true },
};
async function scene(name) {
    const s = SCENES[name], mask = (1 << s.n) - 1, cpu = 15 & ~mask, none = [0, 0, 0, 0], dead = s.dead[0];
    const all = [await Wide.open(1), await Wide.open(1), await Wide.open(1)], [c, back, blind] = all, each = (f) => all.forEach(f);
    each((x) => x.start(mask, s.me, 5));
    blind.m._WideTestSet(0);
    const frame = () => each((x) => x.frame(none, cpu, NO_VIDEO));
    for (let i = 0; i < 120; i++) frame();
    const at = (s.at || room(102))(c), away = room(126)(c);
    for (let i = 0; i < 4; i++) each((x) => x.m._NodeWarp(i, ...(s.together || s.dead.includes(i) ? at : away)));
    for (let i = 0; i < 300; i++) frame();
    each((x) => {
        if (s.endurance) x.m.HEAPU16[MODE >> 1] |= ENDURANCE;
        for (let i = 0; i < 4; i++) if (s.dead.includes(i) || s.poor || s.endurance) x.m.HEAPU8[kirby(i, LIVES)] = 0;
        for (const i of s.dead) x.m.HEAPU8[kirby(i, HP)] = 0;
    });
    const wrong = players(77), size = c.m._KatamStateSize(), ring = Array.from({ length: DEPTH }, () => back.save()), a = c.save(), b = back.save(), d = blind.save(), keys = [];
    const bad = new Map(), note = (what, text) => { const e = bad.get(what); if (e) e.n++; else bad.set(what, { n: 1, text }); };
    let shown = 0, called = 0, checked = 0, screens = 0, alive = 0;
    for (let f = 0; f < 1100; f++) {
        const k = [0, 0, 0, 0];
        if (s.keys) k[dead] = s.keys(f);
        if (s.gives && f > s.gives && f < s.gives + 4) for (let i = 0; i < s.n; i++) if (i !== dead) k[i] = R;
        keys[f] = k;
        back.save(ring[f % DEPTH]);
        const far = Math.min(f, DEPTH - 1);
        back.frame(wrong(), cpu, 0);
        back.load(ring[(f - far) % DEPTH]);
        for (let g = f - far; g < f; g++) { back.save(ring[g % DEPTH]); back.frame(keys[g], cpu, NO_VIDEO); }
        back.save(ring[f % DEPTH]);
        each((x) => x.frame(k, cpu, 0));
        c.save(a); back.save(b); blind.save(d);
        const state = (x, p) => Buffer.from(x.m.HEAPU8.buffer, p, size);
        if (differs(state(c, a), state(back, b)) >= 0) note('state', `the state after a rollback differs in frame ${f}`);
        if (!state(c, a).equals(state(blind, d))) note('drawing', `the wide view changes the game in frame ${f}`);
        const x = image(c), y = image(back);
        if (x.p.width !== W || x.p.height !== H) { note('small', `no wide picture in frame ${f}: ${x.p.reason}`); continue; }
        if (x.p.left !== y.p.left || x.p.top !== y.p.top || !x.bytes.equals(y.bytes)) note('rollback', `the picture after a rollback differs in frame ${f}`);
        if (c.u8(CALLING) < 4) called++;
        if (c.u8(kirby(dead, HP)) << 24 >> 24 > 0) alive++;
        if (!c.m._WideTestIsRoom()) { screens++; continue; }
        if (c.m._WideTestHud() !== 1 || c.room() === SKY_ROOM || !(c.u16(0x04000000) & 0x200)) continue;
        checked++;
        // "Borrow?" and GAME OVER take the display for themselves: no lives in its lower rows.
        const screen = 0x06000000 + (c.u16(0x0400000A) >> 8 & 31) * 0x800, message = (c.u16(screen + (18 * 32 + 7) * 2) & 0x3FF) !== 0x18F && (c.u16(screen + (6 * 32 + 8) * 2) & 0x3FF) !== BLANK;
        shown += message;
        const wrongs = display(c, message);
        if (wrongs) note('display', `${wrongs}, in frame ${f}`);
    }
    if (!!s.message !== shown > 60) note('message', `the message is there in ${shown} frames`);
    if (s.called && called < 30) note('called', 'nobody called');
    if (s.back && alive < 100) note('back', 'he does not come back');
    if (s.screen && screens < 100) note('screen', 'no screen for the end of the game');
    if (!s.screen && checked < 500 && !/very/.test(name)) note('checked', `the display is there in only ${checked} frames`);
    console.log(bad.size ? 'FAIL' : 'ok  ', `${name}: ${s.n} players, view of ${s.me + 1}, ${checked} pictures of the display, ${shown} with a message, ${called} with a call, ${screens} of a screen, ${alive} alive`);
    for (const e of bad.values()) console.log(`      ${e.text}${e.n > 1 ? `, ${e.n} times` : ''}`);
    return bad.size;
}
module.exports = { SCENES, display };
if (require.main === module) (async () => {
    let bad = 0;
    for (const name of process.argv.length > 2 ? process.argv.slice(2) : Object.keys(SCENES)) bad += await scene(name) ? 1 : 0;
    console.log(bad ? 'FAIL' : 'ok', `last life: ${bad} scenes wrong`);
    process.exit(bad ? 1 : 0);
})();
