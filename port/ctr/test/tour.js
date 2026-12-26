// Records a long, varied four-player session in the node build for the console to repeat.
//   node tour.js <out.bin> <frames> <seed> <plan> [players, default 4] [cpu]
// With `cpu` people leave and come back all the time: the CPU takes over changing slots.
// Plans:
//   random     random play, the game's own warp sends the Kirbys through random doors
//   doors      the same through the whole list of doors in order, 150 frames each
//   abilities  every Kirby takes one ability after the other from a statue and uses it
//   bosses     all to one boss after the other, which is left with little health after a while
//   last       the last fights, with every boss hit hard from its first frame on
//   stars      onto every warp star and goal star
// The last five steer with writes to memory (position, health, what a statue gives), which the
// console repeats too.
// File: "TOU2", frames, seed, player mask; then per frame 4 buttons, CPU mask, 4 warps (room, x, y;
// room 0xFFFF = none), the 12 parts of the desync check after the frame, 12 writes (address, word).
const fs = require('fs'), path = require('path');
const { Core, ROOT, cpuPlan, players, doors, tourist, tasks, fn } = require('../../core/tests/core.js');
const [, , file, framesArg, seedArg, plan, playersArg, leaving] = process.argv, MASK = (1 << Number(playersArg || 4)) - 1;
const frames = Number(framesArg), seed = Number(seedArg || 1), WRITES = 12, SIZE = 76 + WRITES * 8;
const types = fs.readFileSync(path.join(ROOT, 'build/web/port-src/include/constants/object_types.h'), 'utf8');
const typeName = new Map([...types.matchAll(/^#define\s+OBJ_(\w+)\s+(0x[0-9A-Fa-f]+)/gm)].map((m) => [Number(m[2]), m[1]]));
const name = (t) => typeName.get(t) || 'type ' + t.toString(16);
const kirby = (i) => 0x02020EE0 + i * 0x1A8;
const X = 0x40, Y = 0x44, ROOM = 0x60, OBJ_HP = 0x80, TYPE = 0x82, GIVES = 0x84, POSE = 0xD4, HP = 0x100, ABILITY = 0x103;
// The second form of Dark Mind has a main function of its own.
const objects = (c) => tasks(c).filter((t) => ['ObjectMain', 'sub_0810B1F4'].includes(fn(t.main))).map((t) => ({ p: t.p, type: c.u8(t.p + TYPE), room: c.u16(t.p + ROOM) }));
const s8 = (v) => v << 24 >> 24;

// Where the ROM's room lists put a kind of object: [room, x, y] in tiles. Rooms with a door leading to
// them are entered there, unless exact is set.
function survey(c, list) {
    const LISTS = 0x08d637ac, PROPS = 0x089331ac, ROOMS = 983, entry = new Map(list.map((d) => [d[0], d])), found = new Map();
    for (let r = 0; r < ROOMS; r++) {
        const inRom = (a) => a >= 0x08000000 && a < 0x09000000, at = c.u16(PROPS + r * 0x28 + 0x20);
        const a = at < 287 ? c.u32(LISTS + at * 4) >>> 0 : 0;
        if (!inRom(a)) continue;
        for (let o = c.u32(a) >>> 0, n = 0; inRom(o) && n < 200 && c.u8(o + 1); n++, o += c.u8(o + 1)) {
            const t = c.u8(o + 12);
            if (!found.has(t)) found.set(t, new Map());
            if (!found.get(t).has(r)) found.get(t).set(r, [r, c.u16(o + 6) >> 4, c.u16(o + 8) >> 4]);
        }
    }
    return (type, exact) => {
        const all = [...(found.get(type) || new Map()).values()], open = all.filter((d) => entry.has(d[0]));
        return exact ? all : open.length ? open.map((d) => entry.get(d[0])) : all;
    };
}

(async () => {
    const c = await Core.open(), list = doors(c), next = players(seed), out = Buffer.alloc(16 + frames * SIZE);
    const where = ['abilities', 'bosses', 'last', 'stars', 'maps'].includes(plan) ? survey(c, list) : null;
    c.start(MASK, 0, seed);
    out.write('TOU2');
    [frames, seed, MASK].forEach((v, i) => out.writeUInt32LE(v, 4 + 4 * i));
    let at, writes, notes = [];
    const warp = (i, d) => {
        const ok = c.m._NodeWarp(i, ...d);
        if (ok) { at.writeUInt16LE(d[0], 12 + i * 4); at[14 + i * 4] = d[1]; at[15 + i * 4] = d[2]; }
        return ok;
    };
    const poke = (a, v, bytes = 4) => {
        const m = c.m.HEAPU8;
        for (let i = 0; i < bytes; i++) m[a + i] = v >> 8 * i;
        if (writes === WRITES) throw new Error('too many writes in one frame');
        at.writeUInt32LE(a & ~3, 76 + writes * 8);
        at.writeUInt32LE(c.u32(a & ~3) >>> 0, 80 + writes++ * 8);
    };
    const onto = (i, o) => { poke(kirby(i) + X, c.u32(o.p + X)); poke(kirby(i) + Y, c.u32(o.p + Y)); };
    const heal = (i) => { const h = s8(c.u8(kirby(i) + HP)); if (h > 0 && h < 4) poke(kirby(i) + HP, 6, 1); };

    const plans = {
        random() { const go = tourist(seed, list); return () => go([{ m: { _NodeWarp: (i, ...d) => warp(i, d) } }]); },
        doors() {
            const want = [];
            let n = seed * 4;
            return (f) => {
                if (f % 150 === 0) for (let i = 0; i < 4; i++) want[i] = list[n++ % list.length];
                want.forEach((d, i) => { if (d && warp(i, d)) want[i] = null; });
            };
        },
        abilities() {
            const places = [0x92, 0x93, 0x94, 0x95].flatMap((t) => where(t)), held = new Map();
            const s = [0, 1, 2, 3].map((i) => ({ want: i * 7 % 26 + 1, used: 0, tried: 0, place: i }));
            notes.push(() => 'statue rooms ' + places.length + ', abilities used for 300 frames: ' + [...held].filter(([, n]) => n >= 300).map(([a]) => a).sort((a, b) => a - b).join());
            return (f, k) => {
                const all = objects(c);
                s.forEach((t, i) => {
                    const p = kirby(i), has = c.u8(p + ABILITY), done = () => { t.want = t.want % 26 + 1; t.used = t.tried = 0; };
                    heal(i);
                    k[i] &= ~12; // no pause, no dropping
                    if (has === t.want) {
                        held.set(has, (held.get(has) || 0) + 1);
                        if (f % 40 < 24) k[i] = k[i] & ~1 | (f % 8 < 5 ? 2 : 0); // the ability's button
                        if (++t.used > 360) done();
                        return;
                    }
                    if (t.used > 60) return done(); // some are used up at once
                    const statue = all.find((o) => o.type >= 0x92 && o.type <= 0x95 && o.room === c.u16(p + ROOM));
                    if (!statue) { if (warp(i, places[t.place % places.length])) t.place += 4; return; }
                    k[i] = has && f % 16 < 3 ? 4 : 0;
                    if (++t.tried > 900) return done();
                    if (has && t.tried > 300 && c.u16(p + POSE) <= 0x7A) poke(p + ABILITY, 0, 1);
                    if (!has && f % 4 === 0) { onto(i, statue); poke(statue.p + GIVES, t.want, 1); }
                });
            };
        },
        bosses() {
            const kinds = [...typeName.keys()].filter((t) => t >= 0x38 && t <= 0x52)
                .flatMap((t) => (name(t).startsWith('DARK') ? where(t) : where(t).slice(0, 1)).map((d) => [t, d])), met = new Map();
            let n = -1, since = 0, want = [], kind, place;
            notes.push(() => 'bosses met (lowest health): ' + [...met].map(([t, h]) => name(t) + ' ' + h).join(', '));
            return (f, k) => {
                const all = objects(c), here = all.filter((o) => o.type >= 0x38 && o.type <= 0x52);
                if (n < 0 || since++ > (name(kind).startsWith('DARK') ? 4000 : 1100)) {
                    [kind, place] = kinds[++n % kinds.length];
                    want = [0, 1, 2, 3].map(() => place);
                    since = 0;
                }
                want.forEach((d, i) => { if (d && (c.u16(kirby(i) + ROOM) === d[0] || warp(i, d))) want[i] = null; });
                for (let i = 0; i < 4; i++) { heal(i); k[i] &= ~12; }
                here.slice(0, 4).forEach((o) => {
                    const h = c.u16(o.p + OBJ_HP) << 16 >> 16;
                    met.set(o.type, Math.min(h, met.has(o.type) ? met.get(o.type) : 999));
                    if (since > 500 && h > 1) poke(o.p + OBJ_HP, 1, 2);
                    if (since > 500 && f % 30 === 0) onto(f / 30 % 4, o);
                });
            };
        },
        // Rooms 909 to 919, the last fights: hard hits from the start on, before a boss is ready.
        last() {
            const rooms = new Map();
            for (const t of typeName.keys()) for (const d of where(t, true)) if (d[0] >= 909 && d[0] <= 919 && !rooms.has(d[0])) rooms.set(d[0], d);
            const places = [...rooms.values()].sort((a, b) => a[0] - b[0]), met = new Map();
            let since = 0, n = seed % places.length, want = null;
            notes.push(() => 'rooms ' + places.map((d) => d[0]).join() + '; bosses met (lowest health): ' + [...met].map(([t, h]) => name(t) + ' ' + h).join(', '));
            return (f, k) => {
                if (!want || since++ > 1100) { if (want) n++; want = [0, 1, 2, 3].map(() => places[n % places.length]); since = 0; }
                want.forEach((d, i) => { if (d && (c.u16(kirby(i) + ROOM) === d[0] || warp(i, d))) want[i] = null; });
                for (let i = 0; i < 4; i++) { heal(i); k[i] &= ~12; }
                objects(c).filter((o) => o.type >= 0x38 && o.type <= 0x52).slice(0, 4).forEach((o) => {
                    const h = c.u16(o.p + OBJ_HP) << 16 >> 16;
                    met.set(o.type, Math.min(h, met.has(o.type) ? met.get(o.type) : 999));
                    if (h > 1 && f % 10 === 0) poke(o.p + OBJ_HP, 1, 2);
                    if (f % 15 === 0) onto(f / 15 % 4, o);
                });
            };
        },
        maps() {
            let n = seed * 4;
            notes.push(() => 'pause menu, area maps and world map open in ' + open + ' frames');
            let open = 0;
            return (f, k) => {
                const at_ = f % 900, who = Math.floor(f / 900) % 4;
                if (f % 900 === 0) poke(0x0203897C, 0x3FF); // the maps of all areas
                for (let i = 0; i < 4; i++) { heal(i); if (at_ < 200) k[i] &= ~12; }
                if (at_ === 0) for (let i = 0; i < 4; i++) warp(i, list[(n += 9) % list.length]);
                if (at_ >= 200 && at_ < 880) {
                    k.fill(0); // Start; right and left through the areas; Select to the other pages; Start
                    const t = at_ - 200;
                    if (t < 4 || t >= 640 && t < 644) k[who] = 8;
                    else if (t > 60 && t < 600) k[who] = t % 40 < 4 ? [16, 16, 16, 4, 32, 16, 4, 16, 64, 4, 128, 256, 512][Math.floor(t / 40)] || 0 : 0;
                }
                if (tasks(c).some((t) => /AreaMap|WorldMap|PauseMenu/.test(fn(t.main)))) open++;
            };
        },
        stars() {
            const kinds = [0x84, 0x85], places = kinds.flatMap((t) => where(t, true).map((d) => [t, d])), rides = [0, 0];
            const s = [0, 1, 2, 3].map((i) => ({ n: i, t: 0, from: 0 }));
            notes.push(() => places.length + ' stars; rides that ended in another room: warp star ' + rides[0] + ', goal star ' + rides[1]);
            return (f, k) => {
                const all = objects(c);
                s.forEach((t, i) => {
                    const p = kirby(i), [kind, d] = places[t.n % places.length], room = c.u16(p + ROOM);
                    heal(i);
                    k[i] &= ~12;
                    if (t.from) {
                        if (room !== t.from && room !== 0xFFFF) rides[kinds.indexOf(kind)]++;
                        if (room !== t.from && room !== 0xFFFF || ++t.t > 1500) { t.n += 4; t.t = 0; t.from = 0; }
                        return;
                    }
                    const star = all.find((o) => o.type === kind && o.room === room && room === d[0]);
                    if (++t.t > 1200) { t.n += 4; t.t = 0; return; }
                    if (!star) { if (room !== d[0]) warp(i, d); return; }
                    if (c.u16(p + POSE) >= 90 && t.t > 40) t.from = room;
                    else if (f % 4 === 0) onto(i, star);
                });
            };
        },
    };
    const step = plans[plan || 'random']();
    const abilities = new Set(), rooms = new Set(), kinds = new Set(), hp = [0, 0, 0, 0];
    const cpus = leaving ? cpuPlan(seed) : null;
    let deaths = 0;
    for (let f = 0; f < frames; f++) {
        at = out.subarray(16 + f * SIZE, 16 + (f + 1) * SIZE);
        writes = 0;
        for (let i = 0; i < 4; i++) at.writeUInt16LE(0xFFFF, 12 + i * 4);
        const k = next(), cpu = cpus ? cpus() & MASK : f > frames * 0.85 && !where ? 2 : 0; // the second player leaves
        step(f, k);
        k.forEach((v, i) => at.writeUInt16LE(v, i * 2));
        at[8] = cpu;
        c.frame(k, cpu);
        c.hash().regions.forEach((v, i) => at.writeUInt32LE(v >>> 0, 28 + i * 4));
        for (let i = 0; i < 4; i++) {
            const h = s8(c.u8(kirby(i) + HP));
            rooms.add(c.u16(kirby(i) + ROOM));
            abilities.add(c.u8(kirby(i) + ABILITY));
            if (h <= 0 && hp[i] > 0) deaths++;
            hp[i] = h;
        }
        if (f % 30 === 0) for (const o of objects(c)) kinds.add(o.type);
    }
    fs.writeFileSync(file, out);
    console.log(`${plan}: ${frames} frames, ${rooms.size} rooms, ${deaths} deaths, abilities ${[...abilities].sort((a, b) => a - b)}, ${kinds.size} kinds of objects`);
    notes.forEach((n) => console.log('  ' + n()));
    if (process.env.KINDS) console.log([...kinds].map(name).join(' '));
})();
