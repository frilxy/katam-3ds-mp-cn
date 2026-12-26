// Does everything in a wide picture stand where the original has it, in relation to the rest?
//   port/locked.sh make -C port/ppu -f test/screens.mk
//   node port/ppu/test/screens_places.js [part ...]      without a part: all, two at a time
// For each background and each sprite of the screens without a room: how far it is from its place in the original
// screen when that stands in the middle. All of one screen must be moved by the same; MOVED says what is not,
// and why. Backgrounds are found again by their tiles, in the picture that is drawn: nothing is taken from the code.
'use strict';
process.env.WIDE_BUILD = process.env.WIDE_BUILD || 'build/ppu/screens';
const { spawn } = require('child_process'), { PARTS, SAID } = require('./screens.js');
const LEFT = 80, TOP = 40, COLS = 54;

// layout: { why: [what ...] }. what: 'bg1' or the number of a sprite's animation, * for any; with @: only by so much.
const PARADE = 'who comes and goes does so at the edges of the wide picture', EDGE = 'stands at the edge of the screen, or waits outside';
const MENU = { [EDGE]: ['bg0@0,40', '350@-80,-40', '350@80,0', '355@80,0', '355@-80,0', '357@80,0', '291'], 'a striped bar without a beginning': ['bg1'],
    'Kirbys and the star come and go at the edges': ['0', '1', '2', '4', '6', '7', '33', '49', '2d', '2de'] };
const HOW_TO = { 'the levels are in the middle of the bar, which is higher': ['343@0,16'] };
const MOVED = {
    '1734910': { 'the picture stands on the lower edge': ['bg0@0,40', 'bg1@0,40'], 'the message is above it': ['bg2@0,-40', 'bg3@0,-40'] },
    '1e20a8f6': { [PARADE]: ['*'] }, '2ef56f33': { [PARADE]: ['*'] },
    '3': { 'in the air all are further apart': ['*'] }, '9d1aa0fc': { 'in the air all are further apart': ['*'] },
    '3803a81e': HOW_TO, '7b80b0ee': HOW_TO, 'e9158f79': HOW_TO,
    '3a7ed8d5': { 'name and picture stand next to each other': ['bg0@80,40', 'bg1@-76,10'] },
    '4': { 'the names are below': ['bg1@0,32'], [EDGE]: ['36e@-72,0', '36e@72,0', '36e@0,-32', '36e@0,32'] },
    '4f57088e': MENU, 'eb1e7e00': MENU,
    '5dbe9ee0': { [PARADE]: ['2', '2d', '2de'] },
    '69bcad91': { [EDGE]: ['367@0,-32'] },
    '834ba36d': { [EDGE]: ['bg1@-72,40', '*'] }, '1': { [EDGE]: ['bg1', '*'] },
    '836a951': { 'falls from the sky': ['2b3', '2d3', '2c3'] },
    '8e643d30': { 'flies out of the picture': ['344', '345'] }, '9fe7452c': { 'flies out of the picture': ['345'] },
    '8ea2312c': { 'pieces of the mirror fly out of the picture, a Kirby falls from the sky': ['2b3', '2c3', '2d3', '4'] },
    'a72ac92c': { 'waits outside': ['39e', '39f'] }, 'b19e900a': { 'waits outside': ['390', '391'] },
    'b6ea3fce': { 'the names are in the middle below': ['bg1@0,32'] },
    'c7a7e626': { 'rides out of the picture': ['347', '348', '349'] },
    'c96d884e': { 'a black bar of the original': ['395@hidden'] },
};
const allowed = (id, what, by) => Object.values(MOVED[id] || {}).flat().some((a) => { const [w, b] = a.split('@'); return (w === '*' ? !what.startsWith('bg') || !b : w === what.split('.')[0]) && (!b || b === by); });

// The background's cells on the original screen, and the same tiles in the wide picture: by how much moved are most of them?
function layer(c, b, t, io) {
    const m = c.m, h16 = m.HEAPU16, reg = (o) => h16[io + o >> 1], cnt = reg(8 + b * 2), w = cnt & 0x4000 ? 64 : 32, h = cnt & 0x8000 ? 64 : 32;
    const map = 0x06000000 + (cnt >> 8 & 31) * 0x800, size = cnt & 0x80 ? 64 : 32, sx = reg(16 + b * 4) & 511, sy = reg(18 + b * 4) & 511, plain = new Map();
    const isPlain = (e) => { // no artwork: one colour
        const n = e & 0x3ff; if (plain.has(n)) return plain.get(n);
        const at = 0x06000000 + (cnt >> 2 & 3) * 0x4000 + n * size, v = m.HEAPU8.subarray(at, at + size), r = v.every((q) => q === v[0]) && (size === 64 || (v[0] & 15) === v[0] >> 4);
        plain.set(n, r); return r;
    };
    const wide = new Map(), px = m.HEAP32[t + 3412 >> 2], py = m.HEAP32[t + 3416 >> 2];
    for (let y = 0; y < 31; y++) for (let x = m.HEAPU8[t + 3348 + y]; x < m.HEAPU8[t + 3379 + y]; x++) {
        const e = h16[t + (y * COLS + x) * 2 >> 1]; if (e === 0xffff || isPlain(e)) continue;
        if (!wide.has(e)) wide.set(e, []); wide.get(e).push([px + x * 8, py + y * 8]);
    }
    const votes = new Map(); let cells = 0;
    for (let y = -(sy & 7); y < 160; y += 8) for (let x = -(sx & 7); x < 240; x += 8) {
        const u = (x + sx >> 3) & (w - 1), v = (y + sy >> 3) & (h - 1), e = h16[map + ((v >> 5) * (w > 32 ? 2 : 1) + (u >> 5)) * 0x800 + (v & 31) * 64 + (u & 31) * 2 >> 1];
        if (isPlain(e)) continue;
        cells++;
        const at = wide.get(e); if (!at || at.length > 24) continue;
        for (const [X, Y] of at) { const k = (X - x - LEFT) + ',' + (Y - y - TOP); votes.set(k, (votes.get(k) || 0) + 1); }
    }
    return { cells, votes: [...votes].sort((a, b) => b[1] - a[1]).slice(0, 4) };
}

async function run(name, tell) {
    const part = PARTS[name], c = await part.open(), m = c.m, info = m._malloc(32), found = new Map(); let together = new Map();
    const add = (id, what, by, f, n) => { const k = [id, what, by].join(' '), e = found.get(k) || { id, what, by, first: f, n: 0, cells: 0 }; e.n++; e.cells = Math.max(e.cells, n); found.set(k, e); };
    for (let f = 0; f < part.frames; f++) {
        if (part.before) part.before(c, f);
        const look = f >= part.from && f % 3 === 0;
        c.frame([part.keys(f), 0, 0, 0], part.cpu || 0, look ? 0 : 1);
        if (!look || m._WideTestIsRoom()) continue;
        c.picture();
        const id = (m._ScreensLayout() >>> 0).toString(16), list = m._ScreensTrace(info), [traced, , , , layers, tiles, tsize, io] = m.HEAP32.subarray(info >> 2, (info >> 2) + 8);
        if (f % 12 === 0) for (let b = 0; b < 4; b++) if (layers >> b & 1) {
            const r = layer(c, b, tiles + b * tsize, io);
            if (r.cells < 4) continue;
            const [k, n] = r.votes[0] || ['lost', 0], own = (SAID[id] && SAID[id].at || [0, 0]).join(), same = r.votes.find((v) => v[0] === own);
            add(id, 'bg' + b, same && same[1] === n ? own : k, f, n);
        }
        const now = [], signed = new Int16Array(m.HEAPU8.buffer);
        for (let i = 0; i < traced; i++) {
            const e = m.HEAP32.subarray(list + i * 20 >> 2, (list + i * 20 >> 2) + 5), a = e[0];
            add(id, c.u16(a + 12).toString(16) + '.' + m.HEAPU8[a + 26], e[3] ? (e[1] - LEFT) + ',' + (e[2] - TOP) : 'hidden', f, 0);
            if (e[3]) now.push({ is: c.u16(a + 12).toString(16), x: signed[a + 16 >> 1], y: signed[a + 18 >> 1], dx: e[1], dy: e[2], a });
        }
        // Two that stay together (6 looks on their way, not 4 pixels apart) are one thing, and are moved as one.
        const next = new Map();
        for (const a of now) for (const b of now) {
            if (a.a >= b.a || Math.abs(a.x - b.x) + Math.abs(a.y - b.y) > 4) continue;
            const k = a.a + ' ' + b.a, o = together.get(k), t = { x: a.x, y: a.y, X: b.x - a.x, Y: b.y - a.y, n: 1 };
            if (o && o.X === t.X && o.Y === t.Y) t.n = o.n + (o.x !== a.x || o.y !== a.y);
            next.set(k, t);
            if (t.n >= 6 && Math.abs(a.dx - b.dx) + Math.abs(a.dy - b.dy) > 4) add(id, a.is + '+' + b.is, 'apart', f, 0);
        }
        together = next;
    }
    tell([...found.values()]);
}
module.exports = { run, MOVED };
if (require.main === module && process.argv.length > 2) (async () => {
    let bad = 0;
    for (const p of process.argv.slice(2)) await run(p, (l) => {
        for (const e of l) {
            const own = (SAID[e.id] && SAID[e.id].at || [0, 0]).join();
            if (e.by === own || (e.by !== 'apart' && allowed(e.id, e.what, e.by))) continue;
            bad++;
            console.log(`${p}: screen ${e.id}: ${e.what} is moved by ${e.by} instead of ${own}, ${e.n} times, first in frame ${e.first}`);
        }
    });
    process.exit(bad ? 1 : 0);
})();
else if (require.main === module) {
    const names = Object.keys(PARTS), left = names.length; let bad = 0, open = 0;
    const next = () => {
        while (open < 2 && names.length) {
            open++;
            spawn(process.execPath, [__filename, ...names.splice(0, 6)], { stdio: 'inherit' }).on('close', (code) => { open--; if (code) bad++; next(); });
        }
        if (!open && !names.length) { console.log(bad ? 'FAILED' : `ok: ${left} parts: everything stands where the original has it`); process.exitCode = bad ? 1 : 0; }
    };
    next();
}
