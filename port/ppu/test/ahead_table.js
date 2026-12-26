// Writes ahead_table.h for ppu_wide_ahead.c: what every object in the game's room lists shows in the first
// frame after its creation. The game itself is asked: each object is created in its room with the player's
// Kirby at both sides and at several heights, and the sprites that it displays are noted.
//   WIDE_BUILD=build/ppu/ahead node ahead_table.js OUT [part parts]
// With a part it writes a piece for the last call, which takes all pieces: node ahead_table.js OUT join PIECE...
'use strict';
const fs = require('fs');
const [out, a1, a2] = process.argv.slice(2);
const KIRBY = 0x02020EE0, LEVEL = 0x02023530, LISTS = 0x08D637AC, PROPS = 0x089331AC;
const FAR = 190, HIGH = 110;
const CHANGED = [0x10, 0x65, 0x71, 0x80, 0x81, 0x86]; // what Changed() in ppu_wide_ahead.c knows

async function measure(part, parts) {
    const { Wide, doors } = require('./wide.js');
    const c = await Wide.open(1), info = c.m._malloc(32), n = () => c.frame([0, 0, 0, 0], 0, 1), way = new Map();
    const s16 = (v) => v << 16 >> 16;
    for (const d of doors(c)) if (!way.has(d[0])) way.set(d[0], d);
    for (let room = 0; room < 983; room++) { // without a door: next to the first object
        const list = c.u16(PROPS + room * 0x28 + 0x20);
        if (way.has(room) || list >= 287) continue;
        const a = c.u32(c.u32(LISTS + list * 4));
        if (c.u8(a + 1)) way.set(room, [room, s16(c.u16(a + 6)) >> 4, s16(c.u16(a + 8)) >> 4]);
    }
    c.start(1, 0, 1);
    for (let i = 0; i < 60; i++) n();
    const start = c.save(), here = c.save(), rooms = [];
    const camera = () => [c.u32(LEVEL + 12) >> 8, c.u32(LEVEL + 16) >> 8];
    const sprites = (ox, oy) => {
        const at = c.m._WideTestNoteList(info) >>> 0, size = c.u32(info), count = c.u32(info + 4), cam = camera(), list = [];
        for (let i = 0; i < count; i++) {
            const p = at + i * size, s = p + 4;
            const o = { at: c.u32(p), frame: c.u32(s + 4), bits: c.u32(s + 8), anim: c.u16(s + 12), cursor: c.u16(s + 14), x: s16(c.u16(s + 16)) + cam[0] - ox,
                y: s16(c.u16(s + 18)) + cam[1] - oy, order: c.u16(s + 20), variant: c.u8(s + 26), pal: c.u8(s + 31), clipped: c.u8(p + size - 8) };
            o.colours = [...c.m.HEAPU16.subarray(0x05000200 + o.pal * 32 >> 1, 0x05000220 + o.pal * 32 >> 1)];
            list.push(o);
        }
        return list;
    };
    for (const [room, d] of [...way].sort((x, y) => x[0] - y[0]).filter((x, i) => i % parts === part)) {
        const objects = [];
        c.load(start);
        c.m.HEAPU8[KIRBY + 0x100] = 6;
        for (let t = 0; !c.m._NodeWarp(0, ...d) && t < 600; t++) n();
        for (let t = 0; c.room() !== room && t < 300; t++) n();
        if (c.room() !== room) { rooms.push({ room, missed: true }); continue; }
        for (let i = 0; i < 40; i++) n();
        c.m._AheadClear();
        for (let i = 0; i < 3; i++) n();
        c.save(here);
        for (let a = c.u32(c.u32(LEVEL + 0x1E4)); c.u8(a + 1); a += c.u8(a + 1)) {
            const ox = s16(c.u16(a + 6)), oy = s16(c.u16(a + 8)), type = c.u8(a + 12), seen = new Map();
            let changed = false;
            // The sprites that are there with the object and not without it, as text.
            const look = (dx, dy, seed = 1) => {
                const key = [dx, dy, seed, changed].join();
                if (seen.has(key)) return seen.get(key);
                const run = (make) => {
                    c.load(here);
                    c.m._AheadSeed(seed);
                    c.m._AheadKirby(ox + dx, oy + dy);
                    if (changed) c.m._AheadAll(15);
                    const obj = make ? c.m._AheadCreate(0, a) >>> 0 : 0;
                    n();
                    return [obj, sprites(ox, oy)];
                };
                const id = (o) => [o.anim, o.variant, o.x, o.y, o.bits].join(), without = new Map();
                for (const o of run(false)[1]) without.set(id(o), (without.get(id(o)) || 0) + 1);
                const [obj, all] = run(true), own = all.filter((o) => {
                    const k = without.get(id(o)) || 0;
                    if (k) without.set(id(o), k - 1);
                    return !k && !(o.at >= KIRBY && o.at < KIRBY + 4 * 0x1A8);
                });
                const text = JSON.stringify(own.map((o) => { const { at, ...rest } = o; return { main: at === obj + 0x10, ...rest }; }));
                seen.set(key, text);
                return text;
            };
            const o = { type, sub: [c.u8(a + 14), c.u8(a + 16)], sides: [], other: [], why: '' };
            objects.push(o);
            if (CHANGED.includes(type)) {
                changed = true;
                o.other = [-FAR, FAR].map((dx) => [[-160, JSON.parse(look(dx, 0))]]);
                changed = false;
            }
            if (c.u8(a) !== 1 && c.u8(a) !== 2) { o.why = 'table'; continue; }
            const first = look(-FAR, 0);
            if (first === '[]' && look(FAR, 0) === '[]') { o.why = 'nothing shown'; continue; }
            const shape = (t) => JSON.stringify(JSON.parse(t).map((s) => [s.anim, s.variant, s.bits])), place = (t) => JSON.parse(t).map((s) => [s.x, s.y]).flat();
            const other = (t, most) => shape(t) !== shape(first) || place(t).some((v, i) => Math.abs(v - place(first)[i]) > most);
            if ([77777, 5555555].some((seed) => other(look(-FAR, 0, seed), 3))) { o.why = 'random'; continue; }
            if (other(look(-FAR - 70, 0), 2)) { o.why = 'follows the player'; continue; }
            for (const dx of [-FAR, FAR]) {
                const cuts = [[-160, look(dx, -HIGH)]];
                const split = (lo, hi) => { // both ends measured
                    if (look(dx, lo) === look(dx, hi)) return;
                    if (hi - lo === 1) { cuts.push([hi, look(dx, hi)]); return; }
                    const mid = lo + hi >> 1;
                    split(lo, mid);
                    split(mid, hi);
                };
                for (const [lo, hi] of [[-HIGH, -40], [-40, -8], [-8, 0], [0, 8], [8, 40], [40, HIGH]]) split(lo, hi);
                o.sides.push(cuts.map(([from, t]) => [from, JSON.parse(t)]));
            }
        }
        rooms.push({ room, objects });
    }
    return rooms;
}

function write(rooms) {
    const looks = new Map(), forms = new Map(), pics = new Map(), words = [], first = [], ids = [], counts = {}, list = [], others = [];
    const put = (map, key, make) => { if (!map.has(key)) map.set(key, make()); return map.get(key); };
    const data = (a) => { const at = words.length; words.push(...a); return at; };
    const form = (sprites) => put(forms, JSON.stringify(sprites), () => data([sprites.length, ...sprites.flatMap((s) => {
        const { main, x, y, pal, colours, frame, ...p } = s, own = main || pal !== 15 && pal === (sprites.find((q) => q.main) || {}).pal, key = { ...p, pal: own ? 0xFF : pal };
        return [put(pics, JSON.stringify({ ...key, frame }), () => pics.size), x, y];
    })]));
    const look = (sides) => {
        const parts = sides.map((s) => [s.length, ...s.flatMap(([from, sprites]) => [from, form(sprites)])]);
        return put(looks, JSON.stringify(parts), () => data(parts.flat()));
    };
    let index = 0;
    for (const r of rooms) {
        if (r.missed || !r.objects.length) continue;
        ids.push(r.room);
        first.push(index);
        for (const o of r.objects) {
            index++;
            if (o.why) counts[o.why] = (counts[o.why] || 0) + 1;
            list.push(o.why ? 0 : look(o.sides));
            others.push(o.other.some((s) => s[0][1].length) ? look(o.other) : 0);
        }
    }
    first.push(index);
    const row = (a) => a.map((v, i) => (i % 24 ? '' : '\n    ') + v + ',').join(' ').replace(/ \n/g, '\n');
    const text = `// Made by ahead_table.js from the game. See there.
#define AHEAD_ROOMS ${ids.length}
static const u16 kAheadRoom[AHEAD_ROOMS] = {${row(ids)}\n};
static const u16 kAheadFirst[AHEAD_ROOMS + 1] = {${row(first)}\n};
static const u16 kAheadLook[${index}] = {${row(list)}\n};
static const u16 kAheadOther[${index}] = {${row(others)}\n};
static const s16 kAheadData[${words.length}] = {${row(words)}\n};
static const struct AheadPicture kAheadPicture[${pics.size}] = {
${[...pics.keys()].map((k) => { const p = JSON.parse(k); return `    { 0x${p.frame.toString(16)}, 0x${p.bits.toString(16)}, ${p.anim}, ${p.cursor}, 0x${p.order.toString(16)}, ${p.variant}, ${p.clipped}, ${p.pal} },`; }).join('\n')}
};
`;
    console.log(`${ids.length} rooms, ${index} objects, ${index - Object.values(counts).reduce((a, b) => a + b, 0)} with a picture; without:`, counts,
        `${looks.size} looks, ${forms.size} forms, ${pics.size} pictures, ${words.length * 2} bytes`);
    return text;
}

(async () => {
    if (a1 === 'join') {
        const rooms = process.argv.slice(4).flatMap((f) => JSON.parse(fs.readFileSync(f))).sort((x, y) => x.room - y.room);
        fs.writeFileSync(out, write(rooms));
    } else if (a2) {
        fs.writeFileSync(out, JSON.stringify(await measure(Number(a1), Number(a2))));
    } else {
        fs.writeFileSync(out, write(await measure(0, 1)));
    }
    process.exit(0);
})();
