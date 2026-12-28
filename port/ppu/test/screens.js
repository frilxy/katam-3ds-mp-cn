// Visits the screens without a room and checks their 400x240 picture (ppu_wide_screens.c).
//   port/locked.sh make -C port/ppu -f test/screens.mk
//   node port/ppu/test/screens.js [--list] [part ...]      without a part: all, two at a time
//   SHEET=dir node port/ppu/test/screens.js part ...       and a sheet of the pictures of each layout
//
// It fails on: a small picture; an empty or black border; a tile that the original's screen does not have; a
// middle that differs from the original; a sprite that appears, disappears or waits inside the picture but
// outside the original's screen; a background nobody knows; and a game that runs differently.
// Where a layout does one of these on purpose, SAID has the reason.
'use strict';
const fs = require('fs'), path = require('path'), zlib = require('zlib'), { spawn } = require('child_process');
process.env.WIDE_BUILD = process.env.WIDE_BUILD || 'build/ppu/screens';
const { Wide, ROOT, tasks, offline, doors } = require('./wide.js');
const W = 400, H = 240, LEFT = 80, TOP = 40;

// ---- What each layout does on purpose ------------------------------------------------------------
// By PpuWideScreenStats.layout. at: how far the whole picture has moved. For each check: up to how many
// pixels or tiles, and why.
const SAID = {
    '1e20a8f6': { middle: [3100, 'the enemies walk further apart; the white line at the top edge of the screen is left out'],
        tiles: [20, 'more of the 512 pixels of enemies is in the picture'], edge: [1, 'plain ground below the names'] },
    '2ef56f33': { middle: [9500, 'the enemies walk further apart'], tiles: [20, 'more of the 512 pixels of enemies is in the picture'] },
    dbe43aea: { edge: [1, 'the plain blue of the original\'s upper row goes on above it'], middle: [3400, 'stars that the lower edge cuts off are left out; the left end of the lake is drawn anew'] },
    '4f57088e': { edge: [1, 'the plain blue of the original\'s upper row goes on above it'], middle: [3500, 'stars that the lower edge cuts off are left out; the left end of the lake is drawn anew'] },
    d2ae24df: { tiles: [10, 'plain sky from the lower rows of the map'] },
    b19e900a: { middle: [80, 'Meta Knight comes from the real lower edge'] },
    eb1e7e00: { 'sprite waits': [1, 'a Kirby rests at the edge for a moment and comes back'], middle: [9400, 'the name of the menu is in the corner, the message at the lower edge; the left end of the lake is drawn anew'] },
    '17e279d0': { middle: [21700, 'the name of the menu is in the corner; the grid has a fifth row, and with the box it stands 11 lines higher'],
        'sprite pops up': [1, 'the room opens'], 'sprite waits': [1, 'our own spray paints: the original\'s screen has no room for them until the cursor is there'] },
    '69bcad91': { at: [0, 32], middle: [4300, 'the lamps are at the upper edge'], tiles: [28, 'the lower rows of the map, which the original never shows'] },
    '8e643d30': { middle: [11, 'one splinter that the original already leaves out'], tiles: [260, 'the lower rows of the map: sand'], copy: [5000, 'the arena is the same at the left and the right; half towers become whole ones'] },
    '3a7ed8d5': { at: [80, 40], middle: [14000, 'the title has a place of its own'] },
    c7a7e626: { middle: [30, 'a piece of a wave, one frame earlier or later'], tiles: [280, 'the track goes on, from ROM; the lower rows of the sky'] },
    '44060f4d': { edge: [1, 'the plain ground around the card'], middle: [30, 'the frame of the card is closed'] },
    '5be4a687': { at: [0, 44], edge: [1, 'the plain ground around the card'] },
    4: { 'sprite waits': [1, 'names of the ways out, which the game places but does not show there'],
        'sprite pops up': [1, 'a zoom step moves a name further than its height; or the map opens'],
        'sprite vanishes': [1, 'as above, or the map closes'], middle: [5600, 'the names of the area and the buttons are at the edges; the left end of the forest is drawn anew'], tiles: [40, 'the map goes on below, and at the right in the other areas'] },
    b6ea3fce: { at: [8, 32], 'sprite vanishes': [1, 'the area map closes'], middle: [1700, 'the names and buttons are at the edges, the island 32 pixels lower'], tiles: [66, 'the lower rows of the map'] },
    3: { middle: [50, 'who walks at the lower edge is not cut off'] },
    '9d1aa0fc': { middle: [160, 'everyone flies further apart'], tiles: [16, 'the lower rows of the sky'], copy: [4400, 'the original sky goes round after 256 pixels and moves'] },
    '8ea2312c': { middle: [200, 'the cut off tip of something below the cloud is left out'], tiles: [270, 'the other rows of the room\'s background, from ROM'], edge: [1, 'the first frame of a fade'] },
    '836a951': { tiles: [270, 'the other rows of the room\'s background, from ROM'] },
    c96d884e: { at: [0, -56], middle: [9700, 'no black bars; not the two columns at the left with half a dark star'] },
    '1734910': { at: [0, 40], middle: [14500, 'the message is above the Kirbys'] },
    '834ba36d': { tiles: [100, 'clouds instead of the other tiles below the ground'], middle: [2400, 'the display is at the edges of the screen'],
        'sprite vanishes': [1, 'a small effect of the fight ends'], 'sprite pops up': [1, 'a small effect of the fight begins'] },
    '71437947': { middle: [720, 'the rays go on through the pink line at the top'] },
};

const { copies, colours } = require('./screens_copies.js');

// ---- Sheets --------------------------------------------------------------------------------------
const CRC = Array.from({ length: 256 }, (_, n) => { for (let k = 0; k < 8; k++) n = n & 1 ? 0xedb88320 ^ n >>> 1 : n >>> 1; return n >>> 0; });
const crc = (b) => { let c = 0xffffffff; for (const x of b) c = CRC[(c ^ x) & 255] ^ c >>> 8; return (c ^ 0xffffffff) >>> 0; };
function sheet(file, pics, cols) {
    const w = cols * (W + 6) - 6, h = Math.ceil(pics.length / cols) * (H + 6) - 6, raw = Buffer.alloc(h * (w * 3 + 1), 0x50);
    pics.forEach((p, i) => { for (let y = 0; y < H; y++) p.copy(raw, ((i / cols | 0) * (H + 6) + y) * (w * 3 + 1) + 1 + i % cols * (W + 6) * 3, y * W * 3, (y + 1) * W * 3); });
    for (let y = 0; y < h; y++) raw[y * (w * 3 + 1)] = 0;
    const part = (name, d) => { const b = Buffer.concat([Buffer.from(name), d]), l = Buffer.alloc(4), c = Buffer.alloc(4); l.writeUInt32BE(d.length); c.writeUInt32BE(crc(b)); return Buffer.concat([l, b, c]); };
    const head = Buffer.alloc(13); head.writeUInt32BE(w, 0); head.writeUInt32BE(h, 4); head[8] = 8; head[9] = 2;
    fs.writeFileSync(file, Buffer.concat([Buffer.from('\x89PNG\r\n\x1a\n', 'latin1'), part('IHDR', head), part('IDAT', zlib.deflateSync(raw)), part('IEND', Buffer.alloc(0))]));
}

// ---- Getting there ------------------------------------------------------------------------------
const KEY = { A: 1, B: 2, E: 4, S: 8, R: 16, L: 32, U: 64, D: 128, r: 256, l: 512 };
const boot = (f) => f % 12 < 3 ? (f % 240 < 12 ? 8 : 1) : 0; // through the title
const none = () => 0;
function script(text) { // "200=A 320=D"
    const taps = text.split(' ').map((t) => { const [f, k] = t.split('='); return [+f, [...k].reduce((a, c) => a | KEY[c], 0)]; });
    return (f) => f < 165 ? boot(f) : (taps.find(([a]) => f >= a && f < a + 4) || [0, 0])[1];
}
function wild(seed) { // random taps in the menus
    let x = ((seed + 1) * 2654435761 + 12345) >>> 0 || 1, held = 0, until = 0;
    const r = (n) => { x ^= x << 13; x >>>= 0; x ^= x >>> 17; x ^= x << 5; x >>>= 0; return x % n; };
    return (f) => {
        if (f < 165) return boot(f);
        if (f >= until) { held = held ? 0 : [1, 1, 1, 8, 0x40, 0x80, 0x80, 0x10, 0x20, 0x100, 0x200, 2, 4][r(13)]; until = f + (held ? 3 : 8 + r(60)); }
        return held;
    };
}
// A save with everything found, made by the game itself.
async function fullSave() {
    const c = await Wide.open(0), k = offline(1), m = c.m;
    for (let f = 0; f < 2600; f++) c.frame(f < 1500 ? k() : [0, 0, 0, 0], 0, 1);
    const story = () => {
        m.HEAPU32[0x0203AD2C >> 2] = 9999;
        m.HEAPU16.fill(0xFFFF, 0x02028CA0 >> 1, 0x02028EDE >> 1);
        m.HEAPU8.fill(0, 0x02038960, 0x02038970); m.HEAPU8.fill(0xFF, 0x02038960, 0x0203896a); m.HEAPU8[0x0203896a] = 15;
        [0xFF, 0x3FFF, 0x7FF, 0x3FF].forEach((v, i) => { m.HEAPU32[(0x02038970 >> 2) + i] = v; });
        m.HEAPU32.fill(1, 0x02028C10 >> 2, 0x02028C90 >> 2);
    };
    story();
    const old = Buffer.from(c.bytes('sram'));
    const all = doors(c);
    for (let i = 0; i < 40; i++) {
        m._NodeWarp(0, ...all[(i * 37 + 5) % all.length]);
        for (let f = 0; f < 300; f++) c.frame([0, 0, 0, 0], 0, 1);
        const now = Buffer.from(c.bytes('sram'));
        if (!now.equals(old)) return now;
        story();
    }
    throw new Error('the game did not save');
}
// A game that has just begun, with everyone but `me` as other players, and a screen started at frame 400.
const start = (n, me = 0, mask = 1, frames = 1300) => ({ frames, from: 380, keys: none, async open() {
    const c = await Wide.open(1); c.start(mask, me, 3); return c;
}, before(c, f) {
    if (f !== 400) return;
    if (n === 26) c.m.HEAPU32[0x0203AD2C >> 2] = 0; // as in a new game
    c.m._ScreensStart(n);
} });
// The last fight won, and all that comes after it.
const ending = (from, to, all) => ({ frames: to, from, keys: none, cpu: 14, async open() { const c = await Wide.open(1); c.start(1, 0, 3); return c; }, before(c, f) {
    const h = c.m.HEAPU8, kirby = (i, o) => 0x02020EE0 + i * 0x1A8 + o, LAST = 0x51;
    if (f > 60 && f < 1700 && f % 200 === 1 && c.u16(kirby(0, 0x60)) !== 919)
        for (let i = 0; i < 4; i++) c.m._NodeWarp(i, 919, 6, 3);
    if (f < 1800) for (let i = 0; i < 4; i++) h[kirby(i, 0x100)] = 6;
    if (f === 1801) for (const t of tasks(c)) if (t.p && t.size === 196 && c.u8(t.p + 0x82) === LAST) c.m.HEAPU16[t.p + 0x80 >> 1] = 0;
    if (all && f > 11000) for (let i = 0; i < 3; i++) c.m.HEAPU16[(0x0203ACB0 >> 1) + i] = 100; // everything found
} });
// The fight before the last one: the only room that the game draws like a screen.
const fight = (frames) => ({ frames, from: 230, keys: none, cpu: 14, async open() { const c = await Wide.open(1); c.start(1, 0, 3); return c; }, before(c, f) {
    if (f > 60 && f % 200 === 1 && c.u16(0x02020EE0 + 0x60) !== 918) for (let i = 0; i < 4; i++) c.m._NodeWarp(i, 918, 6, 3);
    for (let i = 0; i < 4; i++) c.m.HEAPU8[0x02020EE0 + i * 0x1A8 + 0x100] = 6;
} });
// Pause, area map, world map and back, four times: with nothing found, with a third, two thirds, and all.
const progress = () => ({ frames: 2300, from: 380, keys: (f) => { const t = f < 400 ? -1 : (f - 400) % 480; return t >= 20 && t < 24 ? 8 : (t >= 90 && t < 94) || (t >= 200 && t < 204) ? 4 : (t >= 380 && t < 384) || (t >= 430 && t < 434) ? 2 : 0; },
    async open() { const c = await Wide.open(1); c.start(1, 0, 3); return c; }, before(c, f) {
        if (f < 400 || (f - 400) % 480) return;
        const n = Math.min((f - 400) / 480, 3), h = c.m.HEAPU32;
        for (let i = 0; i < 32; i++) h[(0x02028C10 >> 2) + i] = i % 3 < n ? 1 : 0;
        [0xFF, 0x3FFF, 0x7FF, 0x3FF].forEach((v, i) => { h[(0x02038970 >> 2) + i] = v & [0, 0x9249, 0xDB6D, 0xFFFF][n]; });
        for (let i = 0; i < 0x23E; i += 2) c.m.HEAPU16[0x02028CA0 + i >> 1] = i / 2 % 3 < n ? 0xFFFF : 0;
    } });
const menu = (keys, frames = 4000, save = 1) => ({ frames, from: 0, keys, open: async () => Wide.open(1, save ? await fullSave() : null) });
const paging = () => { const w = wild(13); return (f) => f < 1640 ? w(f) : f % 100 < 3 ? 256 : 0; }; // to the area map, then R again and again
const PARTS = {
    idle: menu(none, 5200, 0),
    newgame: menu(script('200=A 260=A 320=A 380=A 440=A 500=A 560=A 620=A 700=S 780=A 860=A 940=A'), 2600, 0),
    ...Object.fromEntries([0, 3, 6, 9, 12, 21].map((n) => ['new' + n, menu(wild(n), 5000, 0)])),
    ...Object.fromEntries([1, 2, 4, 5, 7, 8, 10, 11, 13, 14, 16, 17].map((n) => ['menu' + n, menu(wild(n), 6500)])),
    waiting: menu(script('200=A'), 9000), // the lake in the menu has times of day
    collection: menu(script('200=A 320=D 335=D 380=A 700=L 760=L 820=L 900=B'), 1300),
    erase: menu(script('200=A 320=D 335=D 350=D 380=A 480=D 540=A 640=L 700=A 820=A 940=A'), 1200),
    maps: menu(paging(), 2900),
    ride: menu(script('200=A 320=D 380=A 470=D 500=D 560=A 660=A 740=A 840=A'), 5000),
    endurance: menu(script('200=A 320=D 380=A 460=D 480=D 500=D 560=A 660=A 740=A 840=A'), 2500),
    ...Object.fromEntries([...Array(27).keys()].filter((n) => n).map((n) => ['scene' + n, start(n, 0, 1, n === 26 ? 2000 : 1100)])),
    champion: start(100), gameover: start(101), linkerror: start(102, 0, 1, 900),
    complete: { ...menu(script('200=A 320=A 400=A 480=A 560=A 2000=A'), 2600), before(c, f) {
        if (f === 1200) c.m._ScreensStart(103);
    } },
    ...Object.fromEntries([1, 2, 3].flatMap((me) => [1, 25, 101].map((n) => [`online${me}_${n}`, start(n, me, 15, 1000)]))),
    ending1: ending(1000, 6000), ending2: ending(5900, 12000), ending3: ending(11500, 14500, true),
    fight: fight(2600), progress: progress(),
};

// ---- Checks --------------------------------------------------------------------------------------
class Checker {
    constructor(name) { this.name = name; this.bad = new Map(); this.checked = 0; this.rooms = 0; this.seen = new Map(); this.pics = new Map(); this.last = null; this.before = new Map(); this.moved = []; }
    // One line for each thing and layout.
    note(what, layout, f, text, size = 1) {
        const key = what + ' ' + layout + (what === 'unknown' ? text : ''), e = this.bad.get(key) || { what, layout, first: f, text, n: 0, most: 0 };
        if (size > e.most) { e.most = size; e.text = text; e.worst = f; }
        e.n++; e.last = f; this.bad.set(key, e);
    }
    isRoom(c) { return c.m._WideTestIsRoom && c.m._WideTestIsRoom(); }
    pixels(c, f) {
        const p = c.picture(), m = c.m;
        if (p.width !== W || p.height !== H) { this.note('small picture', 0, f, `${p.width}x${p.height} ${p.reason}`); return; }
        const id = (m._ScreensLayout() >>> 0).toString(16), px = m.HEAPU16, at = p.pixels >> 1, cl = m._WideTestClassic() >> 1;
        this.checked++;
        this.seen.set(id, (this.seen.get(id) || 0) + 1);
        let flat = true; for (let i = 1; flat && i < 38400; i++) flat = ((px[cl + i] ^ px[cl]) & 0x7fff) === 0;
        if (id === '0' && !flat) this.note('unknown', id, f, [0, 8, 10, 12, 14].map((o) => c.u16(0x04000000 + o).toString(16)).join(' '));
        // The middle.
        let n = 0, where = '';
        const [mx, my] = (SAID[id] && SAID[id].at) || [0, 0];
        for (let y = Math.max(0, -TOP - my); y < 160 && y + TOP + my < H; y++) for (let x = 0; x < 240; x++)
            if ((px[at + (y + TOP + my) * p.stride + x + LEFT + mx] ^ px[cl + y * 240 + x]) & 0x7fff && !this.moved.some((r) => x >= r[0] && y >= r[1] && x < r[2] && y < r[3]) && !n++) where = x + ',' + y;
        if (n) this.note('middle', id, f, `${n} pixels, first ${where}`, n);
        // The borders: one colour only, where the original has another at that side.
        const side = (name, x0, y0, x1, y1, ox0, oy0, ox1, oy1) => {
            const c0 = px[at + y0 * p.stride + x0] & 0x7fff; let same = 0, all = 0, orig = 0, oall = 0;
            for (let y = y0; y < y1; y += 2) for (let x = x0; x < x1; x += 2, all++) if ((px[at + y * p.stride + x] & 0x7fff) === c0) same++;
            for (let y = oy0; y < oy1; y++) for (let x = ox0; x < ox1; x++, oall++) if ((px[cl + y * 240 + x] & 0x7fff) === c0) orig++;
            if (same === all && orig < oall * 0.7) this.note('edge', id, f, `${name} is all ${c0.toString(16)}, the original has ${(orig * 100 / oall).toFixed(0)}% of it`);
        };
        side('left', 0, 0, LEFT, H, 0, 0, 8, 160); side('right', W - LEFT, 0, W, H, 232, 0, 240, 160);
        side('top', 0, 0, W, TOP, 0, 0, 240, 8); side('bottom', 0, H - TOP, W, H, 0, 152, 240, 160);
        // Copies that can be seen; now and then.
        const nth = this.seen.get(id);
        if (!flat && (nth === 3 || nth % 240 === 60) && !this.isRoom(c)) {
            const r = copies(colours(c.rgb(p.pixels, W, H, p.stride)));
            if (r.mirror > 2500) this.note('mirror image', id, f, `${r.mirror} of ${r.seen} pixels outside`, r.mirror);
            if (r.piece > 4000) this.note('copy', id, f, `a piece of ${r.piece} pixels, of ${r.seen}: ${r.which}`, r.piece);
        }
        if (process.env.SHEET) {
            const key = id + '/' + [8, 10, 12, 14].map((o) => c.u16(0x04000000 + o)).join(), list = this.pics.get(key) || [];
            if (list.length < 40) list.push({ f, rgb: c.rgb(p.pixels, W, H, p.stride) }); else if (f % 32 === 0) list.splice(1 + f / 32 % 39, 1, { f, rgb: c.rgb(p.pixels, W, H, p.stride) });
            this.pics.set(key, list);
        }
    }
    // Backgrounds and sprites as they were put together.
    pieces(c, f) {
        const m = c.m, id = (m._ScreensLayout() >>> 0).toString(16);
        this.info = this.info || m._malloc(32);
        const list = m._ScreensTrace(this.info), [traced, entries, scene, size, layers, tiles, tsize, io] = m.HEAP32.subarray(this.info >> 2, (this.info >> 2) + 8);
        const h16 = m.HEAPU16, reg = (o) => h16[io + o >> 1], s16 = (a) => h16[a >> 1] << 16 >> 16;
        for (let b = 0; b < 4; b++) if (layers >> b & 1) {
            const cnt = reg(8 + b * 2), map = 0x06000000 + (cnt >> 8 & 31) * 0x800, have = new Set();
            for (let y = 0; y < (cnt & 0x8000 ? 64 : 32); y++) for (let x = 0; x < (cnt & 0x4000 ? 64 : 32); x++) {
                const dx = (x * 8 - reg(16 + b * 4) + 8) & (cnt & 0x4000 ? 511 : 255), dy = (y * 8 - reg(18 + b * 4) + 8) & (cnt & 0x8000 ? 511 : 255);
                if (dx < 248 && dy < 168 || x < 30 && y < 20) have.add(h16[map + ((y >> 5) * (cnt & 0x4000 ? 2 : 1) + (x >> 5)) * 0x800 + (y & 31) * 64 + (x & 31) * 2 >> 1] & 0x3ff);
            }
            const plain = (e) => { // one colour, or nothing: no artwork
                const at = 0x06000000 + (cnt >> 2 & 3) * 0x4000 + (e & 0x3ff) * (cnt & 0x80 ? 64 : 32), v = m.HEAPU8.subarray(at, at + (cnt & 0x80 ? 64 : 32));
                return v.every((q) => q === v[0]) && (cnt & 0x80 || (v[0] & 15) === v[0] >> 4);
            };
            const t = tiles + b * tsize; let n = 0, first = '';
            for (let y = 0; y < 31; y++) for (let x = m.HEAPU8[t + 3348 + y]; x < m.HEAPU8[t + 3379 + y]; x++) { const e = h16[t + (y * 54 + x) * 2 >> 1], px = m.HEAP32[t + 3412 >> 2] + x * 8, py = m.HEAP32[t + 3416 >> 2] + y * 8; if (px > -8 && py > -8 && px < W && py < H && e !== 0xffff && !have.has(e & 0x3ff) && !plain(e) && !n++) first = `${(e & 0x3ff).toString(16)} at ${x},${y}`; }
            if (n) this.note('tiles', id, f, `${n} on background ${b}, first ${first}`, n);
        }
        // Sprites: where each one is, in the picture and in the original.
        this.moved = []; // boxes in the original where a sprite is, or would be, that has another place in the picture
        if (traced < 0) this.note('sprites from OAM', id, f, 'the list of the frame does not match');
        const now = new Map(), S = [[8, 8], [16, 16], [32, 32], [64, 64], [16, 8], [32, 8], [32, 16], [64, 32], [8, 16], [8, 32], [16, 32], [32, 64]];
        for (let i = 0; i < traced; i++) {
            const e = m.HEAP32.subarray(list + i * 20 >> 2, (list + i * 20 >> 2) + 5), end = i + 1 < traced ? m.HEAP32[(list + (i + 1) * 20 >> 2) + 4] : entries, a = e[0];
            if (!e[3]) { this.hidden = true; continue; }
            let x0 = 999, y0 = 999, x1 = -999, y1 = -999;
            for (let q = e[4]; q < end; q++) {
                const o = scene + q * size, a0 = h16[o + 4 >> 1], a1 = h16[o + 6 >> 1], x = s16(o), y = s16(o + 2);
                const [w, h] = S[(a0 >> 14 & 3) * 4 + (a1 >> 14)] || [8, 8], k = a0 & 0x100 && a0 & 0x200 ? 2 : 1;
                x0 = Math.min(x0, x); y0 = Math.min(y0, y); x1 = Math.max(x1, x + w * k); y1 = Math.max(y1, y + h * k);
            }
            if (x1 < x0) continue;
            if (e[1] !== LEFT || e[2] !== TOP) this.moved.push([x0 - e[1], y0 - e[2], x1 - e[1], y1 - e[2]], [x0 - LEFT, y0 - TOP, x1 - LEFT, y1 - TOP]);
            const s = { at: e[3] === 2 ? a : c.u32(a - 4) >>> 0, anim: c.u16(a + 12), v: m.HEAPU8[a + 26], x: x0, y: y0, dx: e[1], dy: e[2],
                wide: x1 > 0 && y1 > 0 && x0 < W && y0 < H, inside: x0 >= 0 && y0 >= 0 && x1 <= W && y1 <= H,
                orig: x1 - e[1] > 0 && y1 - e[2] > 0 && x0 - e[1] < 240 && y0 - e[2] < 160, still: 0 };
            now.set(s.at, s);
        }
        const same = this.id === id && this.frame === f - 1;
        const say = (what, s) => { if (process.env.ALL) console.log(f, what, s.anim.toString(16), s.v, s.x - s.dx, s.y - s.dy, '>', s.x, s.y); this.note(what, id, f, `sprite ${s.anim.toString(16)}.${s.v} at ${s.x},${s.y}`); };
        if (same) {
            for (const [at, s] of now) {
                const o = this.before.get(at);
                if (s.inside && !s.orig && (!o || !o.wide)) say('sprite pops up', s);
                if (o && o.x === s.x && o.y === s.y) s.still = o.still + 1;
                if (s.still === 40 && s.wide && !s.orig) say('sprite waits', s);
            }
            if (now.size) for (const [at, o] of this.before) if (o.inside && !o.orig && (!now.has(at) || !now.get(at).wide)) say('sprite vanishes', o);
        }
        this.before = now; this.id = id; this.frame = f;
    }
}

async function run(name) {
    const part = PARTS[name], c = await part.open(), k = new Checker(name), hashes = [], t0 = Date.now(), from = part.from;
    for (let f = 0; f < part.frames; f++) {
        if (part.before) part.before(c, f);
        c.frame([part.keys(f), 0, 0, 0], part.cpu || 0, f >= from ? 0 : 1);
        if (f % 100 === 99) hashes.push(c.hash().total);
        if (f < from) continue;
        if (k.isRoom(c)) { k.rooms++; if (f % 8 === 0 && c.picture().width !== W) k.note('small room', 0, f, c.picture().reason); k.frame = -9; continue; }
        k.pieces(c, f);
        if (f % 4 === 0) k.pixels(c, f);
    }
    // The same without a picture.
    const d = await part.open(); let differs = 0;
    d.m._WideTestSet(0);
    const again = PARTS_AGAIN(name);
    for (let f = 0; f < part.frames; f++) {
        if (again.before) again.before(d, f);
        d.frame([again.keys(f), 0, 0, 0], again.cpu || 0, 1);
        if (f % 100 === 99 && d.hash().total !== hashes[(f - 99) / 100]) differs = differs || f;
    }
    if (differs) k.note('game differs', 0, differs, 'from the game without the wide view');
    let wrong = 0; const said = new Set();
    for (const e of k.bad.values()) {
        const why = SAID[e.layout] && SAID[e.layout][e.what];
        if (why && e.most <= why[0]) said.add(`${e.what} of ${e.layout}`);
        else { wrong++; console.log(`  ${e.what}: layout ${e.layout}, ${e.n} times from frame ${e.first} to ${e.last}, as in ${e.worst}: ${e.text}`); }
    }
    console.log(wrong ? 'FAIL' : 'ok', name + ':', k.checked, 'pictures checked,', k.rooms, 'frames in rooms, layouts', [...k.seen.keys()].join(' ') + (said.size ? '; on purpose: ' + [...said].join(', ') : ''), `(${((Date.now() - t0) / 1000).toFixed(0)} s)`);
    if (process.env.SHEET) {
        const pics = []; for (const l of k.pics.values()) for (const i of [0, .3, .6, .95]) { const q = l[i * l.length | 0]; if (!pics.includes(q)) pics.push(q); }
        if (pics.length) sheet(path.join(process.env.SHEET, name + '.png'), pics.sort((a, b) => a.f - b.f).map((p) => p.rgb), 4);
    }
    return wrong;
}
// Random keys keep a state: take fresh ones.
const PARTS_AGAIN = (name) => { const m = /^(menu|new)(\d+)$/.exec(name); return m ? { ...PARTS[name], keys: wild(+m[2]) } : name === 'maps' ? { ...PARTS.maps, keys: paging() } : PARTS[name]; };

module.exports = { PARTS, SAID, sheet, isRoom: (c) => new Checker('').isRoom(c) };
if (require.main === module) (async () => {
    const args = process.argv.slice(2);
    if (args[0] === '--list') return console.log(Object.keys(PARTS).join('\n'));
    if (args.length) { let bad = 0; for (const a of args) if (PARTS[a]) bad += await run(a); else throw new Error('no part ' + a); process.exitCode = bad ? 1 : 0; return; }
    const todo = Object.keys(PARTS); let failed = 0;
    const next = () => { const a = todo.shift(); return a && new Promise((done) => spawn(process.execPath, [__filename, a], { stdio: 'inherit' }).on('exit', (e) => { failed += e ? 1 : 0; done(next()); })); };
    await Promise.all([next(), next()]);
    console.log(failed ? `FAIL: ${failed} parts` : 'ok: all screens');
    process.exitCode = failed ? 1 : 0;
})();
