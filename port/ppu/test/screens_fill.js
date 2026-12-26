// Finds what the wide view shows around the artwork of the game's own screens, and writes ppu_wide_fill_table.h.
// Each pixel outside gets a place in the same artwork; screens_fill.cc chooses them so that no join, no
// repetition and no mirror image can be seen. The table has numbers only: the artwork stays in the ROM.
//   port/locked.sh make -C port/ppu -f test/screens.mk; node port/ppu/test/screens_fill.js [name...]
// With names: only these are solved again; the others are taken from build/ppu/fill. About 10 minutes for all.
'use strict';
process.env.WIDE_BUILD = process.env.WIDE_BUILD || 'build/ppu/screens';
const fs = require('fs'), path = require('path'), { execFile, execFileSync } = require('child_process');
const ROOT = path.join(__dirname, '../../..'), DIR = path.join(ROOT, 'build/ppu/fill');
const rom = fs.readFileSync(path.join(ROOT, 'third_party/katam/baserom.gba'));
const r32 = (a) => rom.readUInt32LE(a - 0x08000000), r16 = (a) => rom.readUInt16LE(a - 0x08000000);

// ---- The artwork as palette numbers ---------------------------------------------------------------
function write(name, w, h, pal, px) {
    if (name === 'world') pal[136] = 0x6b5a; // the rays' white and the clouds' are the same here, but not on the pause screen
    const head = Buffer.alloc(520), ok = Buffer.alloc(w * h, 1);
    head.writeInt32LE(w, 0); head.writeInt32LE(h, 4);
    for (let i = 0; i < 256; i++) head.writeUInt16LE(pal[i] || 0, 8 + i * 2);
    fs.writeFileSync(path.join(DIR, name + '.src'), Buffer.concat([head, px, ok]));
}
function texel(tiles, e, x, y, is256) { // tiles(i): a byte of them
    const sx = e & 0x400 ? 7 - x : x, sy = e & 0x800 ? 7 - y : y;
    if (is256) return tiles((e & 0x3ff) * 64 + sy * 8 + sx);
    const v = tiles((e & 0x3ff) * 32 + sy * 4 + (sx >> 1)) >> (sx & 1) * 4 & 15;
    return v ? (e >> 12) * 16 + v : 0;
}
// part, frame, background; the piece of its map; SKY: the map of a room in the ROM instead
const SCREENS = {
    lake: ['menu1', 1200, 2, 0, 0, 240, 136], sky: ['idle', 1500, 2, 0, 0, 240, 160], tunnel: ['idle', 1850, 2, 0, 0, 240, 160],
    clouds: ['idle', 2500, 1, 0, 0, 240, 256], meadow: ['idle', 3050, 2, 0, 0, 240, 160], air: ['ending1', 5550, 0, 0, 0, 256, 160],
    gate: ['scene9', 460, 0, 0, 0, 240, 240, 'SKY'], end: ['ending3', 10750, 1, 0, 16, 240, 120], world: ['scene14', 460, 0, 0, 0, 256, 176],
    hack: ['menu8', 2100, 0, 0, 0, 240, 144], ride: ['ride', 700, 0, 0, 0, 240, 144], fight: ['fight', 420, 0, 0, 0, 256, 176],
};
const SKY_MAP = r32(r32(0x08D64A24 + 26 * 4) + 24);
async function source(name) {
    const file = path.join(DIR, name + '.src');
    if (fs.existsSync(file)) return;
    const area = /^area(\d)$/.exec(name);
    if (area) {
        const n = +area[1], a = r32(0x082D7850 + (0xb7 + n) * 4), w = r16(a), h = r16(a + 2), map = r32(a + 24);
        const tiles = lz(r32(0x08D611C8 + n * 4) - 0x08000000), pal = Array(256).fill(0), px = Buffer.alloc(w * h * 64);
        for (let i = 0; i < 128; i++) pal[128 + i] = r16(r32(0x08D611F4 + n * 4) + 0x100 + i * 2);
        for (let y = 0; y < h * 8; y++) for (let x = 0; x < w * 8; x++) px[y * w * 8 + x] = texel((i) => tiles[i] || 0, r16(map + ((y >> 3) * w + (x >> 3)) * 2), x & 7, y & 7, false);
        return write(name, w * 8, h * 8, pal, px);
    }
    const [part, frame, bg, x0, y0, w, h, sky] = SCREENS[name], p = require('./screens.js').PARTS[part], c = await p.open(), m = c.m;
    for (let f = 0; f <= frame; f++) { if (p.before) p.before(c, f); c.frame([p.keys(f), 0, 0, 0], p.cpu || 0, 1); }
    const cnt = c.u16(0x04000008 + bg * 2), chars = 0x06000000 + (cnt >> 2 & 3) * 0x4000, map = 0x06000000 + (cnt >> 8 & 31) * 0x800, px = Buffer.alloc(w * h);
    for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
        const X = x + x0, Y = y + y0, e = sky ? r16(SKY_MAP + ((Y >> 3) * 30 + (X >> 3)) * 2) : c.u16(map + ((Y >> 3) * 32 + (X >> 3)) * 2);
        px[y * w + x] = texel((i) => m.HEAPU8[chars + i], e, X & 7, Y & 7, cnt & 0x80);
    }
    write(name, w, h, Array.from({ length: 256 }, (_, i) => c.u16(0x05000000 + i * 2)), px);
}
function lz(a) {
    const n = rom[a + 1] | rom[a + 2] << 8 | rom[a + 3] << 16, o = Buffer.alloc(n);
    for (let i = a + 4, k = 0; k < n;) for (let f = rom[i++], j = 7; j >= 0 && k < n; j--) {
        if (!(f >> j & 1)) { o[k++] = rom[i++]; continue; }
        const v = rom[i] << 8 | rom[i + 1]; i += 2;
        for (let l = (v >> 12) + 3, d = (v & 0xfff) + 1; l-- && k < n; k++) o[k] = o[k - d];
    }
    return o;
}

// ---- What to look for; the words are explained in screens_fill.cc ------------------------------------
const std='flips 1\nmany 24\nsegment 16\nextra 500\nrepeat 2\ncalm 0.02\nstrip 16 40\nseed 2\n';
const C='canvas 400 240 80 40\nfixed 80 40 240 160\n',A='canvas 400 240 72 32\nfixed 72 32 256 176\n' /* these maps are scrolled by 8 pixels */;
const J={
lake:`repeat 8\nseed 5\ncanvas 400 176 80 40\nfixed 104 40 216 136\nsource lake.src\nflat 5\nleast 110\ndy -44 6 0.3\nlevel 0 14 60 6 4\nlevel 0 60 116 3 3\nlevel 0 116 136 0 0\nborder 8\nstrip 14 30\ndear 0 92 104 112 136 40\nplain 10 0 220 2 5\nlevel 0 0 14 3 2\nlevel 0 14 60 3 3\nleast 150\nrepeat 5\nflips 0\nseed 12\nfold 20\nmany 40\nborder 12\n`,
sky:C+`source sky.src\nleast 80\nborder 20\nsharp 3\nstrip 50 10\ndy -44 70 0.3\nlevel 0 0 14 44 2\nlevel 0 14 140 6 6\nlevel 0 140 160 4 60\n`,
tunnel:C+`source tunnel.src\nextra 0\nmany 0\nstrip 0 0\nturn 120 80 0.05\n`,
clouds:`seed 3\ncanvas 400 256 80 0\nfixed 80 0 240 256\nsource clouds.src\nstrip 8 80\nwrap\nleast 90\nextra 900\n`,
meadow:C+`source meadow.src\nleast 80\nborder 5\nstrip 10 60\ndy -44 70 0.3\nlevel 0 0 14 44 2\nlevel 0 14 90 6 6\nlevel 0 90 140 0 0\nlevel 0 140 160 2 60\n`,
air:`canvas 512 240 0 40\nfixed 0 40 512 160\nsource air.src\nwrapx\nleast 60\nlevel 0 0 160 60 60\nextra 900\n`,
gate:`canvas 400 240 80 -24\nfixed 80 0 240 216\nsource gate.src\nflat 8\nleast 80\ndy -30 30 0.2\nborder 90\nstrip 44 5\n`,
end:`canvas 400 240 80 0\nfixed 96 0 224 120\nsource end.src\nleast 70\nflips 1\nborder 25\nstrip 26 20\nnever 0 95 0 192 120\nnever 0 150 0 240 46\nnever 0 0 84 20 120\n`,
world:`canvas 400 240 80 64\nfixed 80 64 256 176\nsource world.src\nleast 50\nborder 6\nrepeat 1\ncalm 0\nnever 0 60 38 214 60\nnever 0 36 54 216 72\nnever 0 24 66 224 86\nnever 0 14 82 236 104\nnever 0 12 96 248 176\nnever 0 70 12 104 60\nnever 0 96 2 198 60\nlevel 0 0 60 66 24\nlevel 0 60 176 12 12\nplain 248 0 8 176 3\nplain 0 0 8 176 4\nplain 0 0 256 4 2\ncolumn 0 0 60 200 20\ncolumn 0 60 110 60 40\ncolumn 0 110 256 40 200\nnever 0 0 15 16 24\nnever 0 22 13 36 23\nseed 11\nflat 4\nborder 14\nrepeat 0.5\nmany 40\nnever 0 40 12 72 40\nnever 0 27 31 80 70\ncolumn 0 82 140 3 3\nseed 9\nmany 60\nextra 1200\nrepeat 1\ncolumn 0 50 82 60 4\nseed 5\nlevel 0 88 176 0 0\nseed 3\nnever 0 60 6 78 40\n`,
hack:`canvas 400 184 80 40\nfixed 80 40 240 144\nsource hack.src\nflat 8\nleast 40\nrepeat 0.5\ncalm 0\nborder 6\nstrip 30 20\nnever 0 8 4 234 54\nnever 0 22 62 98 114\nnever 0 104 74 132 100\nnever 0 142 62 218 114\nnever 0 24 110 232 144\nplain 0 0 8 144 4\nplain 232 0 8 144 3\nplain 0 0 240 1 2\nseed 3\nflat 3\nborder 12\nmany 40\n`,
ride:`canvas 400 184 80 40\nfixed 80 40 240 144\nsource ride.src\nextra 0\nmany 0\n`,
fight:`canvas 512 256 0 40\nfixed 0 40 512 176\nsource fight.src\nwrapx\nleast 60\nlevel 0 0 176 170 170\nnever 0 0 141 256 163\nborder 8\nextra 900\n`,
};
const AREAS = {1:'flat 6\nborder 9\nstrip 26 18\nplain 0 0 256 8 5\nplain 0 168 256 8 6\nnever 0 24 14 232 110\nlevel 0 0 20 44 4\nlevel 0 20 176 4 4\nlevel 0 150 176 4 36\nfixed 96 32 232 176\nseed 4\nborder 12\nclosed 0.3 1 1 2\n',2:'plain 0 0 256 8 5\nplain 0 168 256 8 6\nnever 0 112 14 226 90\nlevel 0 0 8 44 4\nlevel 0 8 176 4 4\nlevel 0 150 176 4 36\n',3:'',4:'never 0 140 40 174 176\nstrip 44 8\nborder 8\nlevel 0 0 30 44 10\nlevel 0 30 176 16 36\n',5:'plain 0 0 256 6 5\nplain 0 168 256 8 6\nnever 0 38 10 218 100\nlevel 0 0 24 44 4\nlevel 0 24 176 4 4\nlevel 0 150 176 6 36\n',6:'strip 44 8\nclosed 3 3 1 6\nborder 8\nlevel 0 0 120 44 16\nlevel 0 120 176 2 36\n',7:'level 0 0 20 44 4\nlevel 0 20 176 8 36\n',8:'never 0 40 60 226 120\nlevel 0 0 24 44 6\nlevel 0 24 100 6 6\nlevel 0 100 176 2 36\n',9:'strip 24 20\nborder 5\nsharp 4\nseed 5\noval 0 160 80 90 60\npolar 160 80 15\nflips 3\n'};
for (const n in AREAS) J['area' + n] = A + `source area${n}.src\nleast 60\n` + AREAS[n];

// ---- And what is drawn (screens_paint.js) ------------------------------------------------------------
function painted(name, file = name) { // file: another result for the same screen
    const { Paint, PAINT } = require('./screens_paint.js');
    const job = fs.readFileSync(path.join(DIR, file + '.job'), 'utf8'), word = (k) => ([...job.matchAll(new RegExp('^' + k + ' (.*)$', 'gm'))].pop() || [0, ''])[1].split(' ').map(Number);
    const [W, H, ox, oy] = word('canvas'), bin = fs.readFileSync(path.join(DIR, file + '.bin')), s = fs.readFileSync(path.join(DIR, name + '.src')), w = s.readInt32LE(0), h = s.readInt32LE(4);
    const label = Uint16Array.from({ length: W * H }, (_, i) => bin.readUInt16LE(i * 2)), piece = fs.readFileSync(path.join(DIR, file + '.bin.txt'), 'utf8').trim().split('\n').map((l) => l.split(' ').map(Number));
    const p = new Paint({ w, h, px: s.subarray(520, 520 + w * h), pal: Array.from({ length: 256 }, (_, i) => s.readUInt16LE(8 + i * 2)) }, W, H, ox, oy, word('fixed'), label, piece);
    p.about = word('turn'); p.wrapx = /^wrapx$/m.test(job); p.wrapy = /^wrap$/m.test(job);
    if (PAINT[name]) PAINT[name](p);
    p.pack();
    return p;
}

// ---- The table ------------------------------------------------------------------------------------
function table(names) {
    const text = ['// Made by test/screens_fill.js: where the pixels around the artwork of a screen come from. Do not edit.', '// Only for ppu_wide_screens.c.', ''], list = [];
    let bytes = 0;
    for (const name of names) {
        const p0 = painted(name), { W, H, ox, oy, fixed, about, piece, label } = p0, sw = p0.src.w, sh = p0.src.h, at = (p) => label[p];
        if (piece.length > 1024) throw new Error(name + ': too many pieces');
        const run = [];
        for (let p = 0; p < W * H;) {
            let up = 0, on = 1;
            while (p >= W && p + up < W * H && up < 0x7fff && at(p + up) === at(p + up - W)) up++;
            while (p + on < W * H && on < 32 && at(p + on) === at(p)) on++;
            if (up >= on || up >= 32) { run.push(0x8000 | up); p += up; } else { run.push(at(p) << 5 | on - 1); p += on; }
        }
        if (run.length > 0x7fff) throw new Error(name + ': too many runs');
        const [, , , x0, y0] = SCREENS[name] || [0, 0, 0, 0, 0];
        const rows = (a, n) => { const o = []; for (let i = 0; i < a.length; i += n) o.push('    ' + a.slice(i, i + n).join(',') + ','); return o.join('\n'); };
        text.push(`static const int16_t ${name}_piece[][3] = {`, rows(piece.map(([, flip, dx, dy, edge]) => `{${flip | edge << 2},${dx},${dy}}`), 12), '};', `static const uint16_t ${name}_run[] = {`, rows(run, 24), '};');
        list.push(`    [${/^area\d$/.test(name) ? 'FILL_AREA1 + ' + (name[4] - 1) : 'FILL_' + name.toUpperCase()}] = { ${[W, H, ox, oy, ...fixed, x0, y0, sw, sh, about[0] || 0, about[1] || 0, +p0.wrapx, +p0.wrapy, piece.length, run.length].join(', ')}, ${name}_piece, ${name}_run },`);
        bytes += piece.length * 6 + run.length * 2;
        console.log(name.padEnd(8), piece.length, 'pieces', run.length, 'runs', piece.length * 6 + run.length * 2, 'bytes');
    }
    text.push(`_Static_assert(FILLS == ${names.length}, "ppu_wide_fill.h has changed: run test/screens_fill.js --table");`, 'static const PpuWideFill kPpuWideFill[FILLS] = {', ...list, '};', '');
    fs.writeFileSync(path.join(__dirname, '../ppu_wide_fill_table.h'), text.join('\n'));
    console.log(bytes, 'bytes in all');
}

module.exports = { painted, JOBS: J, std };
if (require.main === module) (async () => {
    if (process.argv[2] === '--source') { await source(process.argv[3]); process.exit(0); }
    const all = Object.keys(J), ask = process.argv.slice(2), todo = all.filter((n) => ask.includes(n) || ((!ask.length || !fs.existsSync(path.join(DIR, n + '.bin'))) && ask[0] !== '--table'));
    fs.mkdirSync(DIR, { recursive: true });
    execFileSync('clang++', ['-O2', '-std=c++17', path.join(__dirname, 'screens_fill.cc'), '-o', path.join(DIR, 'fill')]);
    for (const n of todo) execFileSync(process.execPath, [__filename, '--source', n]); // each game in its own process
    const one = async () => { while (todo.length) { const n = todo.shift(), f = path.join(DIR, n); fs.writeFileSync(f + '.job', std + J[n]); await new Promise((r, no) => execFile(path.join(DIR, 'fill'), [f + '.job', f + '.bin'], (e, o, t) => { if (e) return no(e); console.log(n, t.trim().split('\n').pop()); r(); })); } };
    await Promise.all([one(), one()]);
    table(all);
})();
