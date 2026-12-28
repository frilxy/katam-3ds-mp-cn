// Scenes that random play does not reach, the original against our core after every game frame.
//   node scenes.js <scene> [seed] [frames]
// stars     onto every warp star and goal star, through the ride and the goal game
// bosses    all bosses in turn; after a while one point of health is left, then what follows a win
// dark      the same for the rooms with Dark Mind and Dark Meta Knight only
// ending    the last form of Dark Mind loses all health, then the ending and the credits
// gameover  falls out of the room with no lives left, then continues
// things    onto chests, switches, cannons, doors, statues and so on
// full      with every shard, chest and treasure, onto what reacts to them
// fights2   whole boss fights without cutting any health, one boss per seed and the next ones after it
// stages    big bosses a quarter of their health at a time, then the win, the mirror shard and its scene
// partners  the computer's Kirbys with one ability after the other; above seed 10 in the last fights
// chests    every room with a chest
// gaps      things that need the right tool: fuse and cannon, big blocks, the telephone, thieves, a boss that holds Kirby
// ground    the low passages that only Mini Kirby fits through
// filemenu  the menu before the game at random, with copying and deleting files
// together  what only several people can do, see the list in the plan; with PLAYERS
// lost      lives run out in the rooms of the last fight, where they wait for each other; with PLAYERS
// idle      stops pressing buttons in one of the menus
// abilities every copy ability with all its moves, among enemies, at blocks and in water
// enemies   every enemy with each of its subtypes, from all sides
// mirrors   the second form of Dark Mind, with its mirrors hit hard
// rare      enemies that show all they do only when left alone
// endurance, collection   from that save, through the file menu into boss endurance and the collection room
// aim       Kirby on the borders between two directions of enemies that aim with ArcTan2
// maps      the pause menu with all its pages, all areas on the map
// demo      no button at all from the title on
// menus     random buttons from the title on: files, copying, deleting, options
// saves     plays through some rooms and keeps the save memory in build/reference/save.bin; KEEP=1 does that in any scene
// load      starts from that save, loads the first file and plays on
// files     starts from that save with random buttons in the menus
// opening   a new game without any jump to another room: the tutorial and the first cutscenes
// items     from that save, opens the menu entry <seed> steps down
// PLAYERS=2 to 4: that many people from frame 200 on, as over the link cable, slot 0 being the local one; every scene
//   works with that. SLOT=1 to 3: the original is another console. The same is played as an online session of ours too,
//   which must have the same Kirbys, objects and random numbers, once per player: all views must have the same state
//   hash and tasks, and each but the first goes back up to 12 frames every 8 frames after wrong buttons.
//   COLOURS=3,9,255,13: spray paints of the Kirbys in the four slots, 255 is the slot's own colour. CONTROL=1: ours has none of them, so this has to fail.
//   VIEWS=0 leaves the session out, VIEWS=1 has one view only. MODE=6 is boss endurance, which no session of ours starts.
// The steering is written into both, and so is what the original finds in memory it does not clear. COVER=file collects which parts of the program ran.
// RECORD=file keeps the session for ../four.js and for the console, from its first frame on (frame 200 here).
'use strict';
const fs = require('fs'), path = require('path');
const { Core, ROOT, offline, players, doors, fn } = require('../core.js');
const { Ref, Compare, ourFrame, tasks, codeAt, at } = require('./reference.js');
const [scene, seed = 1, frames = 20000] = [process.argv[2], ...process.argv.slice(3, 5).map(Number)];
const Recorder = require('./recorder.js');
const scan = process.env.SCAN ? require('./scan.js') : null; // every memory access of our side is checked too
const K = at('gKirbys'), X = 0x40, Y = 0x44, ROOM = 0x60, OBJ_HP = 0x80, SPEED = 0x50, TYPE = 0x82, POSE = 0xD4, HP = 0x100, LIVES = 0x102;
const hex = (v) => typeof v === 'number' ? '0x' + v.toString(16) : v;

(async () => {
    const SAVE = path.join(ROOT, 'build/reference/save.bin'), old = ['load', 'files', 'items', 'endurance', 'collection', 'idle', 'filemenu'].includes(scene) ? fs.readFileSync(SAVE) : null;
    const r = await Ref.open(old), c = await Core.open(old, null, scan ? scan.options() : undefined), cmp = new Compare(r, c), list = doors(c);
    const PLAYERS = +process.env.PLAYERS || 1, MODE = +process.env.MODE || 2, START = 200, single = offline(seed), many = players(seed);
    const COLOURS = (process.env.COLOURS || '255,255,255,255').split(',').map(Number), PACKED = COLOURS.reduce((n, c, i) => (n | c << 8 * i) >>> 0, 0);
    const OURS = process.env.CONTROL ? [255, 255, 255, 255] : COLOURS, OUR = process.env.CONTROL ? 0xFFFFFFFF : PACKED;
    const SLOT = +process.env.SLOT || 0, VIEWS = PLAYERS > 1 && MODE === 2 ? Math.min(PLAYERS, +(process.env.VIEWS || 4)) : 0, views = [];
    while (views.length < VIEWS) views.push(await Core.open(old, null, scan ? scan.options() : undefined));
    // In a session everything lives by the wide picture (../../wide_rule.h), in the original by its own. So the session is compared
    // with one more machine, wide, which plays the original way like c, but by the wide rule. Then nothing has to be left out.
    const wide = VIEWS ? await Core.open(old, null, scan ? scan.options() : undefined) : null, ways = wide ? [c, wide] : [c];
    const machines = [r, ...ways, ...views], wrong = players(seed + 1000), next = (f) => PLAYERS > 1 && f > START + 60 ? many() : single();
    const entry = new Map(list.map((d) => [d[0], d]));
    const tape = process.env.RECORD && VIEWS ? new Recorder(views[0]) : null;
    const poke = (x, a, v, bytes) => { const o = x === r ? r.offset(a) : a; for (let i = 0; i < bytes; i++) x.m.HEAPU8[o + i] = v >> 8 * i; if (tape && x === views[0]) tape.wrote(a, bytes); };
    const both = (o, v, bytes) => { for (const x of machines) poke(x, K + o, v, bytes); };
    const of = (i, o) => r.u8(K + i * 0x1A8 + o), set = (i, o, v, bytes) => both(i * 0x1A8 + o, v, bytes); // fields of slot i
    const name = (x, main) => x === r ? codeAt.get(main - 1) : fn(main);
    const objects = (x) => tasks(x).filter((t) => ['ObjectMain', 'sub_0810B1F4'].includes(name(x, t.main))).map((t) => ({ p: t.p, type: x.u8(t.p + TYPE), room: x.u16(t.p + ROOM) }));
    const onto = (type, i = 0) => { for (const x of machines) { const o = objects(x).find((e) => e.type === type); if (o) for (const a of [X, Y]) poke(x, K + i * 0x1A8 + a, x.u32(o.p + a), 4); } };
    const warpOther = (i, d) => { r.call('sub_080551FC', K + i * 0x1A8, ...d); for (const x of ways) x.m._NodeWarp(i, ...d); };
    const warp = (d) => { const a = r.call('sub_080551FC', K, ...d) & 1, b = c.m._NodeWarp(0, ...d) & 1; if (wide) wide.m._NodeWarp(0, ...d); for (let i = 0; i < PLAYERS; i++) { if (i) warpOther(i, d); for (const v of views) v.m._NodeWarp(i, ...d); } if (a !== b) console.log('warp accepted by one only', d.join()); return a; };
    const room = () => r.u16(K + ROOM), playing = () => r.u32(at('gGameplayHudTask'));
    // Rooms with a kind of object, from the lists in the ROM: [room, x, y] in tiles, at a door if there is one.
    const survey = (types, exact) => {
        const out = [], inRom = (a) => a >= 0x08000000 && a < 0x09000000;
        for (let q = 0; q < 983; q++) {
            const i = r.u16(0x089331AC + q * 0x28 + 0x20), a = i < 287 ? r.u32(0x08D637AC + i * 4) >>> 0 : 0, seen = new Set();
            if (!inRom(a)) continue;
            for (let o = r.u32(a) >>> 0, n = 0; inRom(o) && n < 200 && r.u8(o + 1); n++, o += r.u8(o + 1)) {
                const t = r.u8(o + 12);
                if (!types.includes(t) || seen.has(t)) continue;
                seen.add(t);
                out.push([t, !exact && entry.get(q) || [q, r.u16(o + 6) >> 4, r.u16(o + 8) >> 4]]);
            }
        }
        return out;
    };
    const heal = () => { if ((r.u8(K + HP) << 24 >> 24) > 0) { both(HP, 6, 1); both(LIVES, 3, 1); } }; // not one that is falling out of the room
    // From standing still into the state in which the game itself hands out an ability.
    const GAIN = at('sub_0805C618'), STATE = 0x78, TRANSITIONING = 0xDD, ABILITY = 0x103;
    let ourGain = 1;
    while (ourGain < 4000 && fn(ourGain) !== 'sub_0805C618') ourGain++;
    const gain = (a) => {
        // Each machine by its own Kirby: where the wide rule holds he may be busy with something else, and this would break him.
        const may = (x) => x.u16(K + POSE) === 0 && !(x.u32(K + 8) & 0x3800B80) && (x.u8(K + HP) << 24 >> 24) > 0;
        if (!may(r)) return false;
        for (const x of machines) if (may(x)) for (const [o, v, n] of [[TRANSITIONING, a, 1], [POSE + 2, 0x16, 1], [POSE + 3, 0, 1], [STATE, x === r ? GAIN | 1 : ourGain, 4]]) poke(x, K + o, v, n);
        return true;
    };
    // [type, subtype, room, x, y] of every kind with each of its subtypes.
    const kinds = (types) => {
        const out = new Map(), inRom = (a) => a >= 0x08000000 && a < 0x09000000;
        for (let q = 0; q < 983; q++) {
            const i = r.u16(0x089331AC + q * 0x28 + 0x20), a = i < 287 ? r.u32(0x08D637AC + i * 4) >>> 0 : 0;
            if (!inRom(a)) continue;
            for (let o = r.u32(a) >>> 0, n = 0; inRom(o) && n < 200 && r.u8(o + 1); n++, o += r.u8(o + 1)) {
                const t = r.u8(o + 12), s = r.u8(o + 14), id = t * 65536 + s * 256 + r.u8(o + 15);
                if (types.includes(t) && !out.has(id)) out.set(id, [t, s, q, r.u16(o + 6) >> 4, r.u16(o + 8) >> 4]);
            }
        }
        return [...out.values()].sort((a, b) => a[0] - b[0] || a[1] - b[1]);
    };
    const near = (type, dx, dy, i = 0) => { for (const x of machines) { const o = objects(x).find((e) => e.type === type), k = K + i * 0x1A8; if (o) { poke(x, k + X, x.u32(o.p + X) + dx * 256, 4); poke(x, k + Y, x.u32(o.p + Y) + dy * 256, 4); } } };
    const notes = new Map(), note = (s) => notes.set(s, (notes.get(s) || 0) + 1);
    const tap = (f) => f % 50 < 4 ? 1 : f % 50 > 24 && f % 50 < 28 ? 8 : 0;

    const fights = (types) => {
        // Every kind once, then their other rooms.
        const seen = new Map(), nth = (e) => { const i = seen.get(e[0]) || 0; seen.set(e[0], i + 1); return [i, e]; };
        const places = survey(types).map(nth).sort((a, b) => a[0] - b[0] || a[1][0] - b[1][0]).map((e) => e[1]);
        console.log('fights', places.map(([a, d]) => a.toString(16) + ':' + d[0]).join(' '));
        let n = (seed - 1) * 8 - 1, t = 1e9, met = false, won = 0;
        return (f, k) => {
            if (t > 3600 || won && t > won + 1500) { n++; t = 0; met = false; won = 0; }
            t++;
            const [type, d] = places[n % places.length], here = objects(r).some((o) => o.type === type);
            if (won) return k.fill(0), k[0] = tap(t);
            k[0] &= ~12;
            if (t < 900 && room() !== d[0] && t % 8 === 1) { warp(d); k[0] = tap(f); return; }
            heal();
            if (here && !met) { met = true; note('met ' + hex(type)); }
            if (here && t > 700) {
                for (const x of machines) for (const o of objects(x)) if (o.type === type && (x.u16(o.p + OBJ_HP) << 16 >> 16) > 1) poke(x, o.p + OBJ_HP, 1, 2);
                if (t % 40 === 0) onto(type);
                k[0] = k[0] & 0xF1 | (t % 12 < 6 ? 2 : 0);
            }
            if (met && !here && t > 700) { won = t; note('won ' + hex(type)); }
        };
    };
const finished = () => { // the world as after 100 percent: every room seen, chest, shard and mirror
        for (const x of machines) {
            for (let i = 0; i < 36; i++) poke(x, at('gTreasures') + i, i < 10 || i > 15 ? 0xFF : i === 10 ? 0x0F : 0, 1); // 84 chests
            for (let i = 0; i < 0x120; i++) poke(x, at('gVisitedDoors') + i * 2, x.u16(at('gVisitedDoors') + i * 2) | 0x8000, 2);
            for (let i = 1; i < 16; i++) poke(x, at('gUnk_02028C10') + i * 4, 1, 4);
        }
    };
        const plans = {
        stars() {
            const places = survey([0x85, 0x84], true).sort((a, b) => b[0] - a[0]);
            console.log('stars', places.length, places.map(([t, d]) => (t === 0x85 ? 'goal ' : 'warp ') + d[0]).join(', '));
            let n = seed * 3 - 4, t = 1e9, from = 0, done = 0;
            if (PLAYERS > 1) { // all aboard at once, one after the other, one too late for the warp star, or slot 0 stays behind
                n = seed * 12 - 13;
                const ways = ['all at once', 'one by one', 'one late', 'one stays'], where = (i) => r.u16(K + i * 0x1A8 + ROOM), who = [0, 1, 2, 3].slice(0, PLAYERS), aboard = (i) => r.u16(K + i * 0x1A8 + POSE) >= 90;
                const what = () => (type === 0x85 ? 'goal star, ' : 'warp star, ') + ways[way];
                let type, d, way;
                return (f, k) => {
                    if (t > 2600) { if (from && t < 1e9) note(what() + ': rooms ' + (who.every((i) => where(i) !== from) ? 'all left' : who.map((i) => where(i) === from ? 'stayed' : 'left').join())); n++; t = from = 0; }
                    t++;
                    [type, d] = places[n % places.length]; way = Math.floor(n / 3) % 4;
                    k.fill(0);
                    who.forEach((i) => { if ((of(i, HP) << 24 >> 24) > 0) { set(i, HP, 6, 1); set(i, LIVES, 3, 1); } });
                    if (t < 260) { if (t % 60 === 1 && who.some((i) => where(i) !== d[0])) warp(d); return; }
                    if (t === 260) from = d[0];
                    if (t > 420 && who.every((i) => where(i) !== d[0] || aboard(i))) who.forEach((i) => { k[i] = (t + i * 7) % 90 < 5 ? 1 : 0; });
                    if (t % 4 === 0) who.forEach((i) => {
                        const at_ = 280 + (way === 1 ? i * 70 : way === 2 && i === PLAYERS - 1 ? 700 : way === 3 && i === 0 ? 1500 : 0);
                        if (t >= at_ && t < at_ + 400 && where(i) === d[0] && !aboard(i)) onto(type, i);
                    });
                };
            }
            return (f, k) => {
                if (t > 2500 || done && t > done + 1200) { n++; t = 0; from = 0; done = 0; }
                t++;
                const [type, d] = places[n % places.length], what = type === 0x85 ? 'goal star' : 'warp star';
                if (from) {
                    k[0] = t % 90 < 5 ? 1 : 0; // the goal game wants A at the right moment
                    if (!done && room() !== from && room() !== 0xFFFF) { done = t; note(what + ' rides to another room'); }
                    return;
                }
                k[0] = 0;
                if (room() !== d[0]) { if (t % 8 === 1) warp(d); k[0] = tap(f); return; }
                if (!objects(r).some((o) => o.type === type)) return;
                if (r.u16(K + POSE) >= 90 && t > 40) { from = room(); note(what + ' started'); } else if (t % 4 === 0) onto(type);
            };
        },
        bosses: () => fights(Array.from({ length: 0x1B }, (_, i) => 0x38 + i)),
        dark: () => fights([0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x4F, 0x50, 0x51, 0x52]),
        ending() {
            const d = survey([0x51])[0][1];
            let t = 0, end = 0;
            return (f, k) => {
                t++;
                if (!end && room() !== d[0]) { if (t % 8 === 1) warp(d); k[0] = tap(f); return; }
                const here = objects(r).some((o) => o.type === 0x51);
                if (!end) heal();
                if (!end && here && t > 1500) {
                    end = f;
                    note('last form beaten at ' + f);
                    if (seed > 4) { finished(); note('100 percent'); }
                    for (const x of machines) for (const o of objects(x)) if (o.type === 0x51) poke(x, o.p + OBJ_HP, 0, 2);
                }
                k[0] &= ~8;
                if (end && f > end + 200) k[0] = seed & 1 && f % 600 < 4 ? 1 : 0; // even seeds never skip
                if (f % 500 === 0) note(f + ': ' + [...new Set(tasks(r).map((e) => name(r, e.main)))].filter((s) => s && !/^(TaskMain|ObjectMain|sub_0803EE18|sub_0800EF60|Update)/.test(s)).slice(0, 5).join(' '));
            };
        },
        opening() {
            // The tutorial, then the first two cutscenes in their order: a hub mirror, and the room after it.
            const hubs = survey([seed > 2 ? 0x97 : 0x8C], true);
            let was = -1, n = (seed > 2 ? (seed - 3) * 9 : (seed - 1) * 3) - 1, t = 1e9, calm = 0;
            return (f, k) => {
                const s = r.u16(at('gAIKirbyState'));
                if (s !== was) { note('state ' + s + ' from ' + f + ' in room ' + room()); was = s; calm = 0; }
                calm++; t++;
                heal();
                if (r.u32(at('gInGameInterludeTask'))) { note('cutscene, state ' + s); k[0] = seed & 1 ? 0 : tap(f); return; }
                if (s < 100 || s >= 300 || calm < 2500 || !playing()) { if (!playing()) k[0] = tap(f); else k[0] &= ~8; return; }
                const d = s < 200 && seed > 4 ? [805, 72, 5] : s < 200 ? hubs[(n + 9 * hubs.length) % hubs.length][1] : [801, 5, 4];
                if (t > 900) { n++; t = 0; }
                if (t < 200 && room() !== d[0]) { if (t % 8 === 1) warp(d); k[0] = 0; return; }
                if (s < 200 && seed > 4) { // the first door to the hub: the chest beside it opens the way
                    const u = t % 300;
                    if (u === 20) onto(0x81);
                    if (u === 230) onto(0x97);
                    k[0] = u >= 40 && u < 120 || u >= 245 ? (u % 30 < 15 ? 0x40 : 0) : u >= 120 && u < 230 && seed & 1 ? tap(f) : 0;
                    if (u === 260) { const o = objects(r).find((e) => e.type === 0x97); note('door ' + (o ? name(r, r.u32(o.p + 0x78)) : 'missing')); }
                    if (t > 890) t = 200;
                    return;
                }
                if (s < 200) { if (t > 200 && t % 60 === 0) onto(seed > 2 ? 0x97 : 0x8C); k[0] = t % 60 > 20 && t % 60 < 40 ? 0x40 : 0; }
            };
        },
        items() { // the menu after a file: `seed` steps down, open it, then random buttons
            const go = plans.menus();
            return (f, k) => {
                if (f < 165) return;
                if (f > 900 && f < 26000) { go(f, k); k[0] &= ~8; return; }
                const s = f - 320;
                k[0] = f >= 200 && f < 204 ? 1 : s >= 0 && s < seed * 40 && s % 40 < 4 ? 0x80 : s >= seed * 40 + 20 && (s - seed * 40 - 20) % 120 < 4 ? 1 : 0;
            };
        },
        gameover() {
            let t = 0;
            return (f, k) => {
                if (++t > 2400) t = 0;
                const kind = Math.floor(f / 2400) % 4; // falls or loses all health, with lives left or without
                if (t === 300 && playing()) { both(LIVES, kind & 1 ? 0 : 1, 1); if (kind & 2) both(Y, 0x200000, 4); else both(HP, 0, 1); note(['health', 'health, last life', 'fell', 'fell, last life'][kind]); }
                if (t > 300) k[0] = f % 9600 < 4800 ? tap(f) : t % 200 < 4 ? 0x80 : tap(f);
                for (const e of tasks(r)) if (/GameOver/.test(name(r, e.main) || '')) note(name(r, e.main));
                if (t % 100 === 0 && r.u8(K + LIVES) === 0xFF) note('no lives');
            };
        },
        full() { // every shard, chest and treasure is there, then the places that react to it
            const go = plans.things([0x8E, 0x65, 0x8C, 0x72, 0x81, 0x80, 0x86], 40), size = 36;
            return (f, k) => { if (f % 1000 === 701) for (const x of machines) for (let i = 0; i < size; i++) poke(x, at('gTreasures') + i, 0xFF, 1); go(f, k); };
        },
        things(types = Array.from({ length: 0x9F - 0x5E }, (_, i) => 0x5E + i), each = 6) {
            // Everything in the rooms that is neither an enemy nor a boss.
            const seen = new Map(), nth = (e) => { const i = seen.get(e[0]) || 0; seen.set(e[0], i + 1); return [i, e]; };
            const places = survey(types, true).map(nth).filter((e) => e[0] < each).sort((a, b) => a[0] - b[0]).map((e) => e[1]);
            console.log('things', places.length);
            let n = (seed - 1) * 70 - 1, t = 1e9, from = 0;
            const used = new Set();
            return (f, k) => {
                if (t > 420) { n++; t = 0; from = 0; }
                t++;
                heal();
                const [type, d] = places[n % places.length];
                k[0] &= ~8;
                if (t < 200 && room() !== d[0] && !from) { if (t % 8 === 1) warp(d); k[0] = tap(f) & 1; return; }
                if (!objects(r).some((o) => o.type === type)) return;
                from = 1;
                if (!used.has(type)) { used.add(type); note('type ' + hex(type)); }
                if (t % 90 < 24 && t % 6 === 0) onto(type);
                const s = t % 90; // stand on it; up, A and B in turn
                k[0] = s < 24 ? 0 : s < 44 ? 0x40 : s < 60 ? (s % 8 < 4 ? 2 : 0) : s < 66 ? 1 : k[0];
            };
        },
        fights2() {
            // Whole fights: nobody's health is cut. Kirby is kept alive, keeps an ability and goes for the boss now and then.
            const order = [0x46, 0x4A, 0x4B, 0x47, 0x3E, 0x4F, 0x48, 0x49, 0x45, 0x4E, 0x50, 0x51, 0x3F, 0x3C, 0x39, 0x52, 0x38, 0x3A, 0x3B, 0x3D];
            const places = order.map((type) => survey([type])[0]).filter(Boolean), LONG = 14000, WITH = [18, 17, 6, 20, 1, 9, 26, 0];
            let n = seed - 2, t = 1e9, gone = 0, least = 1e9, met = 0, others = new Set();
            return (f, k) => {
                if (t > LONG || gone > 1500) { if (met) note(hex(places[n % places.length][0]) + (gone ? ' won' : ' left') + ', least health ' + least + ', with ' + [...others].map(hex)); n++; t = 0; gone = 0; least = 1e9; met = 0; others = new Set(); }
                t++;
                const [type, d] = places[n % places.length], all = objects(r), boss = all.find((o) => o.type === type);
                k[0] &= ~12;
                if (!met && t < 900 && room() !== d[0]) { if (t % 8 === 1) warp(d); k[0] = tap(f); return; }
                for (const o of all) if (o.type >= 0x38 && o.type < 0x5E || o.type > 0x9F) others.add(o.type);
                if (!boss && met) { gone++; k[0] = tap(f); heal(); return; }
                if (!boss) return;
                met = 1; gone = 0;
                least = Math.min(least, r.u16(boss.p + OBJ_HP) << 16 >> 16);
                heal();
                if (t % 100 === 50 && !r.u8(K + ABILITY)) gain(WITH[(n + Math.floor(t / 1500)) % WITH.length]);
                const phase = t % 700, side = Math.floor(t / 700) & 1 ? 1 : -1, parts = [...new Set(all.map((o) => o.type).filter((v) => v === type || v >= 0xBC && v < 0xC0 || v === 0x4C || v === 0x4D))];
                if (t < 500) return;
                const goal = parts[Math.floor(t / 350) % parts.length];
                if (phase < 420) { // at it, from both sides, for the rest random play at any distance
                    const way = Math.floor(t / 60) & 1 ? 1 : -1;
                    if (phase % 60 === 0) near(goal, way * 26, (Math.floor(t / 120) % 3) * -8);
                    k[0] = (phase % 60 < 4 ? way < 0 ? 0x10 : 0x20 : 0) | (phase % 16 < 8 ? 2 : 0) | (phase % 120 > 90 ? 0x40 : 0);
                }
                if (phase === 420) near(type, side * 90, -10);
                if (phase === 560) near(type, 0, -40);
            };
        },
        stages() {
            // Every phase of the big bosses: health goes down a quarter at a time, then the win, the mirror shard and its scene.
            const order = [0x46, 0x4A, 0x4B, 0x47, 0x48, 0x49, 0x4F, 0x50, 0x51, 0x4E, 0x52, 0x3E, 0x3F, 0x3C, 0x45], STEP = seed > 40 ? 300 : seed > 20 ? 4500 : 1800;
            const places = seed > 20 && seed < 40 ? survey([0x4F, 0x4E, 0x50, 0x3A, 0x39, 0x3D, 0x3F, 0x3C, 0x3B, 0x38], true).filter(([, d]) => [910, 912, 914, 916, 918, 420, 403, 176, 413, 526, 712, 827, 232, 909].includes(d[0])) : order.map((type) => survey([type])[0]).filter(Boolean); // above 20: every variant, longer
            let n = seed > 40 ? -1 : seed > 20 ? (seed - 21) * 2 - 1 : seed - 2, t = 1e9, met = 0, gone = 0, full = 0, shard = 0;
            const shards = (v) => { for (const x of machines) poke(x, at('gTreasures') + 16, v, 4); };
            const mine = (o, type) => o.type === type || type === 0x4B && (o.type >= 0xBC && o.type < 0xC0 || o.type === 0x4C) || type === 0x47 && o.type === 0x4D;
            return (f, k) => {
                if (t > STEP * 5 + 2500 || gone > 2600) { n++; t = 0; met = 0; gone = 0; full = 0; shard = 0; }
                t++;
                const [type, d] = places[n % places.length], all = objects(r), boss = all.filter((o) => mine(o, type));
                k[0] &= ~12;
                if (!met && t < 900 && room() !== d[0]) { if (t % 8 === 1) warp(d); k[0] = tap(f); return; }
                if (r.u32(at('gInGameInterludeTask'))) { note(hex(type) + ': cutscene'); k[0] = gone % 900 < 4 ? 1 : 0; gone++; return; }
                if (!boss.length) {
                    if (!met) return;
                    if (!gone++) note(hex(type) + ' won');
                    heal(); k[0] = 0;
                    const piece = all.find((o) => o.type === 0x65);
                    if (piece) { if (!shard++) { note(hex(type) + ': mirror shard'); if (seed > 40 && !(seed & 1)) shards(0xFF & ~(1 << r.u8(r.u32(piece.p + 0xB0) + 14))); } if (gone > 200 && gone % 60 === 0) onto(0x65); } else if (gone > 900) k[0] = tap(f);
                    return;
                }
                if (!met) { met = 1; note(hex(type) + ' met'); if (seed > 40) shards(seed & 1 ? 0xFF : 0); } // 41: its shard is there already, 42: it is the eighth
                gone = 0;
                heal();
                full = Math.max(full, ...boss.map((o) => r.u16(o.p + OBJ_HP) << 16 >> 16));
                const stage = Math.floor(t / STEP), most = stage > 3 ? 1 : Math.ceil(full * (4 - stage) / 4);
                for (const x of machines) for (const o of objects(x)) if (mine(o, type) && (x.u16(o.p + OBJ_HP) << 16 >> 16) > most) poke(x, o.p + OBJ_HP, most, 2);
                if (t % 100 === 50 && !r.u8(K + ABILITY)) gain([18, 17, 1, 6][n % 4]);
                const goal = boss[Math.floor(t / 200) % boss.length].type, way = Math.floor(t / 60) & 1 ? 1 : -1;
                if (t % 400 < (stage > 3 ? 400 : 140)) { if (t % 60 === 0) near(goal, way * (stage > 3 ? 8 : 24), 0); k[0] = (t % 60 < 4 ? way < 0 ? 0x10 : 0x20 : 0) | (t % 16 < 8 ? 2 : 0); }
            };
        },
        partners() {
            // The computer's Kirbys beside the player, each with one ability after the other, among enemies and bosses.
            const SIZE = at('gKirbys') && JSON.parse(fs.readFileSync(path.join(ROOT, 'build/reference/fields.json'))).structs['struct Kirby'].size;
            const spots = survey(seed > 10 ? [0x4F, 0x50, 0x51, 0x4E, 0x46] : [0x00, 0x12, 0x1A, 0x38, 0x3C, 0x74, 0x79, 0x02, 0x11, 0x86], true); // above 10: the last fights
            const field = (i, o, v, n) => { for (const x of machines) poke(x, K + i * SIZE + o, v, n); };
            let n = seed * 3 - 1, t = 1e9;
            return (f, k) => {
                if (t > 1200) { n++; t = 0; }
                t++;
                const d = spots[(n * 7) % spots.length][1];
                heal();
                k[0] &= ~12;
                if (t < 200 && room() !== d[0]) { if (t % 8 === 1) warp(d); k[0] = 0; return; }
                if (t % 400 === 250) k[0] = 8; // nothing but a pause now and then
                if (t % 400 === 280) k[0] = 8;
                for (let i = 1; i < 4; i++) {
                    const at_ = K + i * SIZE;
                    if (r.u16(at_ + ROOM) !== room() && t % 300 === 210 + i) { for (const v of wide ? [wide, ...views] : views) v.m._NodeWarp(i, ...d); if ((r.call('sub_080551FC', at_, ...d) & 1) !== (c.m._NodeWarp(i, ...d) & 1)) console.log('warp of a partner accepted by one only'); }
                    if ((r.u8(at_ + HP) << 24 >> 24) > 0 && t % 100 === 0) field(i, HP, 6, 1);
                    const want = (n * 3 + i + Math.floor(t / 600)) % 27;
                    if (t % 20 === i && want && r.u8(at_ + ABILITY) !== want && r.u16(at_ + ROOM) === room() && r.u16(at_ + POSE) === 0 && !(r.u32(at_ + 8) & 0x3800B80) && (r.u8(at_ + HP) << 24 >> 24) > 0) {
                        field(i, TRANSITIONING, want, 1); field(i, POSE + 2, 0x16, 1); field(i, POSE + 3, 0, 1);
                        for (const x of machines) poke(x, at_ + STATE, x === r ? GAIN | 1 : ourGain, 4);
                        note('partner gets ' + want);
                    }
                }
            };
        },
        chests: () => plans.things([0x80, 0x81], 99), // every room with a chest
        gaps() {
            // Things that need the right tool: a cannon's fuse and the cannon, platforms and big blocks, the telephone,
            // enemies that steal, a boss that holds a Kirby with little health.
            const BATTERY = 0xDC, FIRE = [1, 3], CUT = [18, 17, 8], list = [];
            for (const [type, d] of survey([0x78], true)) for (const a of FIRE) list.push(['fuse', type, d, a]);
            for (const type of [0x7B, 0x7D, 0x7E, 0x88]) for (const [, d] of survey([type], true).slice(0, 3)) for (const a of CUT) list.push(['block', type, d, a]);
            for (const [type, d] of survey([0x32], true).slice(0, 4)) for (const a of [1, 6]) list.push(['steal', type, d, a]);
            for (const [type, d] of survey([0x5E], true).filter((e, q) => q % 9 === 0)) list.push(['phone', type, d, 0]);
            for (const type of [0x47, 0x3E]) for (const [, d] of survey([type], true)) for (let q = 0; q < 2; q++) list.push(['held', type, d, 0]);
            for (const [type, d] of survey([0x05, 0x02], true).slice(0, 6)) list.push(['magic', type, d, 21]);
            console.log('gaps', list.length);
            let n = (seed - 1) * 27 - 1, t = 1e9;
            return (f, k) => {
                if (t > 1500) { n++; t = 0; }
                t++;
                const [what, type, d, a] = list[n % list.length];
                if (what !== 'held' || t < 600) heal(); else { both(LIVES, 3, 1); if ((r.u8(K + HP) << 24 >> 24) > 1 && t % 50 === 0) both(HP, 1, 1); }
                k[0] &= ~12;
                if (t < 200 && room() !== d[0]) { if (t % 8 === 1) warp(d); k[0] = tap(f) & 1; return; }
                if (t === 201) note(what + ' ' + hex(type));
                if (a && t > 60 && t % 20 === 0 && r.u8(K + ABILITY) !== a) { gain(a); return; }
                const u = t % 160, side = Math.floor(t / 160) & 1 ? 1 : -1;
                if (what === 'fuse') {
                    const v = t % 480, wait = Math.floor(t / 480) & 1 ? 45 : 25; // light it, then fall into the cannon
                    if (v === 1) near(type, side * 20, 0);
                    if (v === wait) { near(0x8A, 0, -36); note('above the cannon'); }
                    k[0] = v < 6 ? (side < 0 ? 0x10 : 0x20) : v < wait ? 2 : 0;
                } else if (what === 'block') {
                    const to = t < 750 ? 1 : -1; // push it one way for long, then the other
                    if (t === 1000 && (type === 0x7E || type === 0x88)) for (const x of machines) { const o = objects(x).find((e) => e.type === type); if (o) { poke(x, o.p + X, x.u8(o.p + 0xE8) << 12, 4); note('big block at its goal'); } } // takes several Kirbys to push
                    if (u === 1) near(type, to * 28, t % 640 < 480 ? 8 : -24);
                    k[0] = (to < 0 ? 0x10 : 0x20) | (t % 640 >= 480 && u % 30 < 6 ? 2 : 0);
                } else if (what === 'steal') {
                    if (r.u8(K + ABILITY) === a && u % 80 === 1) onto(type);
                    k[0] = u > 100 ? k[0] : 0;
                } else if (what === 'phone') {
                    if (t % 300 === 0) both(BATTERY, 3, 1);
                    k[0] = t % 300 > 40 && t % 300 < 46 ? 0x100 : t % 900 > 600 ? k[0] : 0;
                } else if (what === 'magic') k[0] = t % 30 < 4 ? 2 : 0;
            };
        },
        gone() { // an object ends while something that belongs to it still runs; the original then reads through NULL. Seed 1 to 3
            const [type, effect, name] = [[0x78, 'sub_080949C8', 'spark of a fuse'], [0x32, 'sub_08097C74', 'ability on its way to Droppy'], [0x4E, 'sub_080FE76C', 'tornado of Dark Meta Knight']][(seed - 1) % 3];
            const places = survey([type]);
            console.log('gone', name, places.map((e) => e[1][0]).join(' '));
            let n = Math.floor((seed - 1) / 3) - 1, t = 1e9, seen = 0;
            const all = (fnc) => { for (const x of machines) for (const o of objects(x)) if (o.type === type) fnc(x, o.p); };
            return (f, k) => {
                if (t > 3000 || seen > 400) { n++; t = 0; seen = 0; }
                t++;
                const d = places[n % places.length][1], runs = tasks(r).some((x) => codeAt.get(x.main - 1) === effect);
                k[0] &= ~12;
                if (seen) seen++;
                if (!seen && room() !== d[0]) { if (t % 8 === 1) warp(d); k[0] = tap(f); return; }
                heal();
                if (!seen && t % 200 === 150 && type !== 0x78) onto(type);
                if (!seen && type === 0x32 && r.u8(K + ABILITY) === 0) gain(1 + n % 8);
                if (!seen && type === 0x78 && t > 60) all((x, o) => poke(x, o + 8, x.u32(o + 8) | 0x40000, 4));
                if (runs && !seen) { seen = 1; note(name + ' runs'); }
                if (runs && seen > 2) note(name + ' runs on alone or with its owner');
                if (seen === 2) { note('owner ended'); all((x, o) => (type === 0x4E ? poke(x, o + OBJ_HP, 0, 2) : poke(x, o + 8, x.u32(o + 8) | 0x1000, 4))); }
            };
        },
        ground() {
            // The low passages (ground of kind 89, in four rooms): against them, over them and through them, as normal and as Mini Kirby.
            const rooms = [134, 312, 736, 321], LEVEL = at('gCurLevelInfo'), MAPS = at('gUnk_02024ED0');
            let n = seed - 2, t = 1e9;
            return (f, k) => {
                if (t > 2400) { n++; t = 0; }
                t++;
                heal();
                const q = rooms[(n + rooms.length) % rooms.length], d = entry.get(q) || [q, 4, 4], a = t > 1200 ? 23 : 0;
                k[0] &= ~12;
                if (t < 200 && room() !== q) { if (t % 8 === 1) warp(d); k[0] = tap(f) & 1; return; }
                if (room() !== q) return;
                if (a && t % 20 === 0 && r.u8(K + ABILITY) !== a) { gain(a); return; }
                const w = r.u16(LEVEL + 188) >> 4, h = r.u16(LEVEL + 190) >> 4, base = MAPS + 1950 * r.u8(LEVEL + 1630), spots = [];
                for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) if (r.u8(base + y * w + x) === 89) spots.push([x, y]);
                if (t === 250) note('room ' + q + ': ' + spots.length + ' low passages');
                const u = t % 120, i = Math.floor(t / 120), way = i & 1 ? 1 : -1;
                if (!spots.length) return;
                const [x, y] = spots[(i >> 2) % spots.length];
                if (u === 1) { both(X, ((x * 16 + 8) + (i & 2 ? way * 24 : 0)) * 256, 4); both(Y, (y * 16 + (i & 2 ? 8 : -12)) * 256, 4); }
                k[0] = u > 1 && u < 100 ? (way < 0 ? 0x10 : 0x20) | (u % 40 < 4 ? 1 : 0) : 0;
            };
        },
        filemenu() {
            // The menu before the game with all its ways: up and down, forward, back, copying and deleting files; long pauses
            // (7,200 frames lead back to the title); out of a game or a sub-game with the soft reset.
            let x = seed * 7919 + 1, until = 0, held = 0, inside = 0, was = '';
            const next = (n) => (x = (Math.imul(x, 1103515245) + 12345) & 0x7fffffff, (x >> 16) % n);
            return (f, k) => {
                if (f < 165) return;
                if (seed > 10 && f > 300 * (seed - 10)) { k[0] = 0; return; } // above 10: stops, and waits until the title comes back
                const t = tasks(r).find((e) => e.size > 0xB00 && e.size < 0xC40), s = t ? name(r, r.u32(t.p + 0x9CC)) : '';
                if (s !== was) { if (s) note(s); was = s; }
                k[0] = 0;
                if (!t) { inside++; k[0] = inside % 900 > 895 ? 0xF : inside % 40 < 4 ? 1 : 0; return; }
                inside = 0;
                if (f >= until) {
                    held = held ? 0 : /sub_0813E(3F4|4A4|554)/.test(s) ? [0x20, 0x10, 0x20, 0x10, 1, 1][next(6)] : [1, 1, 1, 0x80, 0x80, 0x80, 0x40, 0x40, 2, 0x10, 0x20, 8][next(12)]; // in the question whether to delete: mostly an answer
                    if (held && seed > 6 && s === 'sub_0813D784') held = r.u8(t.p + 0x3A4) === 3 ? 1 : 0x80; // above 6: always to deleting
                    until = f + (held ? 4 : next(400) ? 12 + next(30) : 7400);
                }
                k[0] = held;
            };
        },
        idle: () => (f, k) => { k[0] = f < 165 ? k[0] : f < 200 + seed * 200 && f % 60 < 4 ? 1 : 0; }, // stops in one of the menus
        abilities() {
            // Every ability with each of its moves, among enemies, at blocks and in water.
            const MOVES = [[[2, 6], [0, 40]], [[2, 90], [0, 30]], [[2, 6], [0, 6], [2, 6], [0, 6], [2, 6], [0, 40]], [[0x10, 4], [0, 3], [0x10, 20], [0x12, 40], [0, 30]], [[0x40, 6], [0x42, 40], [0, 30]], [[0x80, 10], [0x82, 30], [0, 30]],
                [[1, 14], [0, 4], [2, 8], [0, 40]], [[1, 16], [0x82, 30], [0, 40]], [[1, 14], [0x42, 20], [0, 40]], [[0x10, 4], [0, 3], [0x10, 20], [0x11, 14], [0x12, 24], [0, 30]], [[2, 50], [0x12, 20], [0x22, 20], [0x42, 20], [0x82, 20], [0, 40]],
                [[2, 60], [0, 2], [0x10, 10], [2, 6], [0, 40]], [[0x40, 20], [0x41, 40], [2, 6], [0, 50]], [[0x80, 40], [0x81, 20], [0, 30]], [[0x20, 4], [0, 3], [0x20, 30], [0x22, 8], [0x20, 20], [0, 30]], [[1, 6], [0, 6], [1, 40], [2, 20], [0, 60]],
                [[0x10, 30], [2, 4], [0x12, 30], [0x40, 10], [2, 20], [0, 30]], [[0x82, 6], [0, 10], [0x82, 6], [0, 60]], [[4, 6], [0, 90]]]; // the last one drops it
            const plan = MOVES.flatMap((m) => m.concat([[0, 10]])), LENGTH = plan.reduce((a, b) => a + b[1], 0);
            const spots = [[0x00, 0x12, 0x1A, 0x11, 0x28], [0x74, 0x79, 0x7D, 0x0D, 0x8D], [0x02, 0x04, 0x03]].map((l) => survey(l, true));
            console.log('moves', LENGTH, 'frames; spots', spots.map((s) => s.length).join(' '));
            let n = -1, t = 1e9, got = 0;
            return (f, k) => {
                if (t > LENGTH + 500 || t > 480 && !got) { n++; t = 0; got = 0; }
                t++;
                const which = (n + (seed - 1) * 14) % 81, ability = which % 27, list_ = spots[Math.floor(which / 27) % 3], [type, d] = list_[(n * 5 + seed * 3) % list_.length];
                heal();
                k[0] = 0;
                if (t < 200 && !got) { if (room() !== d[0] && t % 8 === 1) warp(d); return; }
                if (!got) { if (r.u8(K + ABILITY) === ability || !ability) { got = t; note('ability ' + ability + ' in place ' + Math.floor(which / 27)); } else if (t % 10 === 0) { if (t % 60 === 0) onto(type); gain(ability); } if (!got) return; }
                let s = t - got - 60, i = 0;
                if (s === -30 || s > 0 && s % 700 === 0) near(type, -24, -4);
                if (s < 0) return;
                while (i < plan.length && s >= plan[i][1]) s -= plan[i++][1];
                k[0] = i < plan.length ? plan[i][0] : 0;
                if (r.u8(K + ABILITY) !== ability && t % 20 === 0 && i < plan.length - 3) gain(ability);
            };
        },
        enemies() {
            // Every enemy with each of its subtypes: seen from afar, near, from above, touched, inhaled, swallowed, spat out, hit.
            const places = kinds(Array.from({ length: 0x38 }, (_, i) => i)), LONG = 1500, off = [[-70, 0], [70, 0], [-30, 0], [30, 0], [0, -50], [-110, -20], [110, -20], [0, 40], [16, 0], [-16, 0]];
            console.log('enemies', places.length, places.map((p) => p[0].toString(16) + '.' + p[1]).join(' '));
            let n = Math.round((seed - 1) * 40) - 1, t = 1e9, met = 0, lost = 0; // seed 1.1 starts with the fifth
            return (f, k) => {
                if (t > LONG || lost > 500 || t > 300 && !met) { n++; t = 0; met = 0; lost = 0; }
                t++;
                heal();
                const [type, sub, q, x, y] = places[n % places.length], d = [q, x, y];
                k[0] = 0;
                if (t < 200 && !met && room() !== q) { if (t % 8 === 1) warp(d) || warp(entry.get(q) || d); return; }
                const o = objects(r).find((e) => e.type === type);
                if (!o) { lost++; if (met && t % 400 === 0) warp(d); if (lost % 60 < 4) k[0] = 0x80; return; }
                lost = 0;
                if (!met) { met = 1; note('met ' + hex(type) + '.' + sub); }
                const phase = t % 150, [dx, dy] = off[Math.floor(t / 150) % off.length], to = dx < 0 ? 0x10 : 0x20;
                if (phase === 0) near(type, dx, dy);
                if (t < 600) k[0] = phase > 120 ? to : 0; // only watch first
                else if (t < 1000) k[0] = phase < 6 ? to : phase < 80 ? 2 : phase < 110 ? 0 : phase < 116 ? (t % 300 < 150 ? 2 : 0x80) : 0;
                else { if (t % 100 === 0 && !r.u8(K + ABILITY)) gain([18, 1, 9, 2][n % 4]); k[0] = to * (phase % 40 < 5 ? 1 : 0) | (phase % 20 < 10 ? 2 : 0); }
            };
        },
        rare() {
            // Enemies that play their part only when left alone at the right distance: the shadow Kirbys, and Squishy out of the water.
            const places = [...kinds([0x36]), ...survey([4], true).map(([t, d]) => [t, 0, ...d])], LONG = 3000, everyone = [0, 1, 2, 3].slice(0, PLAYERS);
            console.log('rare', places.map((p) => p.join('.')).join(' '));
            let n = seed - 2, t = 1e9, met = 0;
            return (f, k) => {
                if (t > LONG) { n++; t = met = 0; }
                if (!met) for (const x of machines) poke(x, at('gShadowKirbyEncounters'), 0, 4); // each comes once only
                t++;
                k.fill(0);
                const [type, sub, q, x0, y0] = places[n % places.length], here = objects(r).find((e) => e.type === type);
                everyone.forEach((i) => { if ((of(i, HP) << 24 >> 24) > 0) { set(i, HP, of(i, HP + 1), 1); set(i, LIVES, 5, 1); } });
                if (!met && t < 400 && room() !== q) { if (t % 8 === 1) warp([q, x0, y0]) || warp(entry.get(q) || [q, x0, y0]); return; }
                if (!here) return;
                if (!met) { met = 1; note('met ' + hex(type) + '.' + sub); everyone.forEach((i) => near(type, (sub === 2 || sub === 3 ? 1 : -1) * (56 + i * 8), -4, i)); } // not into it
                const dry = entry.get(q);
                if (type === 4 && dry && t % 500 === 100) for (const x of machines) { const o = objects(x).find((e) => e.type === type); if (o) { poke(x, o.p + X, dry[1] * 4096 + 0x800, 4); poke(x, o.p + Y, dry[2] * 4096 - 0x800, 4); } }
                // Watch from afar, then close by, then fight. The other players watch too, then walk about.
                const far = t < 1200 ? 60 : t < 2000 ? 36 : 20, side = (Math.floor(t / 240) & 1) === (sub === 2 || sub === 3 ? 1 : 0) ? -1 : 1;
                if (t % 120 === 0) near(type, side * far, -4);
                if (t % 120 === 0 && t < 1200) everyone.slice(1).forEach((i) => near(type, side * (far + i * 8), -4, i));
                if (sub === 3 && t < 2000 && t % 20 === 0) everyone.forEach((i) => near(type, 40 + i * 6, -16, i)); // there is a pit
                if (process.env.WATCH && t % 40 === 0 && type === 0x36) console.log(f, sub, name(r, r.u32(here.p + STATE)), everyone.map((i) => [((r.u32(K + i * 0x1A8 + X) - r.u32(here.p + X)) | 0) >> 8, ((r.u32(K + i * 0x1A8 + Y) - r.u32(here.p + Y)) | 0) >> 8, r.u32(K + i * 0x1A8 + 12).toString(16), of(i, HP)].join()).join(" "));
                if (t >= 2000) k[0] = (t % 60 < 4 ? side < 0 ? 0x10 : 0x20 : 0) | (t % 30 < 12 ? 2 : 0);
                if (t > 1200) everyone.slice(1).forEach((i) => { k[i] = (t >> 6) + i & 1 ? 0x10 : 0x20; if (t % 90 < 10) k[i] |= 1; });
            };
        },
        mirrors() {
            // Dark Mind's second form: whoever hits its two mirrors hard enough at the right time gets cutters back.
            const d = survey([0x50])[0][1], everyone = [0, 1, 2, 3].slice(0, PLAYERS);
            let t = 0, full = 0, was = 0;
            return (f, k) => {
                if (room() !== d[0] && t < 900) { if (++t % 8 === 1) warp(d); k.fill(0); k[0] = tap(f); return; }
                everyone.forEach((i) => { k[i] &= ~12; if ((of(i, HP) << 24 >> 24) > 0) { set(i, HP, 6, 1); set(i, LIVES, 3, 1); } });
                const all = objects(r), boss = all.find((o) => o.type === 0x50), cutters = all.filter((o) => o.type === 0xD3).length;
                if (cutters && !was) note('cutters');
                was = cutters;
                if (!boss) return;
                full = full || r.u16(boss.p + OBJ_HP);
                const left = Math.max(1, full >> Math.floor(f / 6000) % 4); // the attack changes with the health
                for (const x of machines) for (const o of objects(x)) {
                    if (o.type === 0x50) poke(x, o.p + OBJ_HP, left, 2);
                    if (o.type === 0xD0 && f % 20 === 0 && r.u8(boss.p + 0x83) === 2) poke(x, o.p + OBJ_HP, 9999 - 1 - (f / 20 & 7), 2);
                }
            };
        },
        endurance: () => plans.file(1, 3),
        collection: () => plans.file(2),
        file(entry_, game) {
            // From the save of `ending`: the file menu, one entry, and what is behind it.
            let was = '', inside = 0, x = seed * 7919 + 1, held = 0, until = 0, since = 0, last = -1;
            // Odd seeds win one boss after the other (its health is cut after a while), even seeds lose in the third room.
            const endless = (f, k) => {
                if (room() !== last) { last = room(); since = 0; note('room ' + last); }
                const list = r.u32(at('gUnk_02023488') + 36), done = (list >>> 16 & 15) === 12;
                if (seed > 2 && since === 90) finished();
                if (seed > 2 && !done && room() !== 950 && room() !== 951 && since === 100) for (const z of machines) poke(z, at('gUnk_02023488') + 36, list & 0xFFFFF000 | 0xFFF & ~(1 << (list >>> 16 & 15)), 4); // as if the others were beaten: the last fight is next
                since++;
                k[0] = random[0] & ~12;
                if (seed & 1 || inside < 3500 || inside > 7000) heal(); else if (inside % 1500 === 0) { both(LIVES, 0, 1); both(HP, 0, 1); note('loses all health'); }
                const boss = objects(r).find((o) => o.type >= 0x37 && o.type < 0x53);
                if (boss && since > 700) {
                    for (const z of machines) for (const o of objects(z)) if (o.type === boss.type && (z.u16(o.p + OBJ_HP) << 16 >> 16) > 1) poke(z, o.p + OBJ_HP, 1, 2);
                    if (since % 40 === 0) near(boss.type, 0, 0);
                    k[0] = k[0] & 0xF1 | (since % 12 < 6 ? 2 : 0);
                } else if (!boss && since > 300) { // through the door: puff out, stand still before it, then up
                    const door = objects(r).find((o) => (done ? [0x65, 0x6F, 0x8C, 0x97] : [0x72, 0x6F, 0x8C, 0x97]).includes(o.type)), s = since % 120;
                    if (door && (s === 0 || s === 40)) { for (const z of machines) poke(z, K + SPEED, 0, 4); near(door.type, 0, door.type === 0x65 ? 0 : -10); }
                    k[0] = s > 10 && s < 14 ? 2 : s > 80 && s < 90 ? 0x40 : 0;
                    if (door && door.type === 0x65) { if (s % 30 === 0) near(0x65, 0, 0); k[0] = s % 30 > 2 && s % 30 < 8 ? 0x40 : 0; } // it hangs in the air
                }
            };
            const at_ = (t, o) => r.u8(t.p + o);
            let random = [0];
            return (f, k) => {
                random = [k[0]];
                if (f < 165) return;
                const t = tasks(r).find((e) => e.size > 0xB00 && e.size < 0xC40), s = t ? name(r, r.u32(t.p + 0x9CC)) : tasks(r).map((e) => name(r, e.main)).filter((v) => v && !/^(TaskMain|Update)/.test(v))[0] || '';
                if (s !== was) { note(s); was = s; }
                k[0] = 0;
                if (!t) {
                    inside++;
                    if (game === 3 && playing()) endless(f, k);
                    else if (game === undefined && s === 'sub_08145620') { if (f >= until) { x = (Math.imul(x, 1103515245) + 12345) & 0x7fffffff; held = held ? 0 : [1, 1, 1, 0x40, 0x40, 0x80, 0x80, 0x10, 0x10, 0x20, (x >> 16) % 5 ? 1 : 2, 0x10][(x >> 8) % 12]; until = f + 5 + (x >> 12) % 30; } k[0] = held; }
                    else k[0] = f % 40 < 4 ? 1 : 0;
                    return;
                }
                if (game === 3) for (const x of machines) { const e = tasks(x).find((v) => v.size === t.size || v.size > 0xB00 && v.size < 0xC40); poke(x, e.p + 4 + x.u8(e.p + 0xA), 1, 1); } // as after 100 percent
                if (/sub_0813DA34|sub_0813E0F8/.test(s)) return;
                if (f % 30 < 4) k[0] = at_(t, 0x3A4) === entry_ || s !== 'sub_0813D784' ? 1 : 0x80;
                if (s === 'sub_081416DC') { k[0] = f % 60 < 4 ? 1 : 0; return; } // one player
                if (game !== undefined && at_(t, 2) === 7) k[0] = f % 60 > 3 ? 0 : at_(t, 0x9CA) === game ? 1 : 0x80;
            };
        },
        aim() {
            // Kirby exactly where the angle to it lies on the border of two directions: the last bit of ArcTan2 decides.
            const types = [0x2F, 0x45, 0x35, 0x70], spots = seed < 9 ? [[-99, -41], [-75, -181], [-169, -70], [-198, -82]] : [[70, -29], [29, 70], [-99, -41], [140, -58]];
            const places = survey(types, true).sort((a, b) => types.indexOf(a[0]) - types.indexOf(b[0]));
            console.log('aim', places.map(([a, d]) => a.toString(16) + ':' + d[0]).join(' '));
            let n = seed - 2, t = 1e9, off = [0, 0], calls = 0, hits = 0, last = null;
            const at_ = (type) => { const o = objects(r).find((e) => e.type === type); return o && [X, Y].map((i) => r.u32(K + i) - r.u32(o.p + i) | 0); };
            return (f, k) => {
                if (t > 6000) { n++; t = 0; }
                t++;
                heal();
                const [type, d] = places[n % places.length], now = r.m._gba_info(16 + 0x0A), spot = spots[Math.floor(t / 120) % spots.length];
                k[0] = 0;
                if (t < 300 && room() !== d[0]) { if (t % 8 === 1) warp(d); k[0] = tap(f) & 1; return; }
                const got = at_(type);
                if (got && last) { // where Kirby was when the frame ended, in 1/256 pixel
                    if (now !== calls) { const g = got.map((v) => v >> 8), exact = g[0] === last[0] && g[1] === last[1]; if (exact) hits++; note(hex(type) + (exact ? ' aims from exactly ' + g : ' aims from elsewhere')); if (exact) note('exact, frame ' + f + ' room ' + room()); }
                    for (const i of [0, 1]) if (last === spot) off[i] = Math.max(-2048, Math.min(2048, off[i] + last[i] * 256 + 128 - got[i]));
                }
                calls = now;
                if (last !== spot) off = [0, 0];
                last = got ? spot : null;
                for (const x of machines) {
                    const o = objects(x).find((e) => e.type === type);
                    if (!o) continue;
                    for (const i of [0, 1]) poke(x, K + [X, Y][i], x.u32(o.p + [X, Y][i]) + spot[i] * 256 + 128 + off[i], 4);
                    poke(x, K + SPEED, 0, 4);
                }
            };
        },
        maps() {
            let n = seed * 4;
            return (f, k) => {
                const t = f % 900;
                if (t === 0) { for (const x of machines) poke(x, 0x0203897C, 0x3FF, 4); warp(list[(n += 9) % list.length]); }
                heal();
                if (t < 200) k[0] &= ~12;
                else if (t < 880) {
                    const s = t - 200;
                    k[0] = s < 4 || s >= 640 && s < 644 ? 8 : s > 60 && s < 600 && s % 40 < 4 ? [16, 16, 16, 4, 32, 16, 4, 16, 64, 4, 128, 256, 512][(Math.floor(s / 40) + seed - 1) % 13] : 0;
                }
                if (t % 100 === 50) for (const e of tasks(r)) if (/AreaMap|WorldMap|PauseMenu|Help/.test(name(r, e.main) || '')) note('open ' + name(r, e.main));
            };
        },
        together() {
            const F = 0x100, A = 1, B = 2, UP = 0x40, STEP = 700, CHOICE = 'sub_080502E0', CALL = 'sub_08057E08', state = (i) => name(r, r.u32(K + i * 0x1A8 + STATE)) || '';
            const pos = (i, a) => r.u32(K + i * 0x1A8 + a), put = (i, j, dx) => { set(i, X, pos(j, X) + dx * 256, 4); set(i, Y, pos(j, Y), 4); set(i, SPEED, 0, 4); };
            const well = (i) => { if ((of(i, HP) << 24 >> 24) > 0) { set(i, HP, 6, 1); set(i, LIVES, 3, 1); } set(i, 0x101, 6, 1); set(i, 0xE0, 3, 1); };
            const feed = (what) => (t, k, a, b) => { // a has eaten and touches b, who gets a part of it
                if (t === 1) { set(b, HP, 2, 1); set(a, 0xE1, 0, 1); set(a, 0xE4, what, 1); set(a, 0xE2, what ? 1 : 3, 1); set(a, 0xE5, 200, 1); }
                if (t < 60 && t % 10 === 1) put(b, a, 14);
                if (t === 100) note('fed: health ' + of(b, HP) + ', lives ' + of(b, LIVES));
            };
            const call = (cancel) => (t, k, a, b, c, d) => { // a calls, the others come one after the other, or a hangs up
                if (t === 1) warpOther(b, list[(n * 5) % list.length]), views.forEach((v) => v.m._NodeWarp(b, ...list[(n * 5) % list.length]));
                if (t > 90 && t < 95) k[a] = F;
                if (cancel ? t > 200 && t < 205 : t > 170 && t < 175) k[cancel ? a : b] = cancel ? B : F;
                if (!cancel && t > 200 && t < 205) k[c] = F;
                if (t === 160) note('the line belongs to ' + r.u8(at('gUnk_02021580')) + ', caller ' + a);
                if (t === 500) note((of(a, ROOM) === of(b, ROOM) ? 'came' : 'elsewhere') + ' after a call');
            };
            const die = (answer) => (t, k, a, b, c) => { // a loses the last life: no, or a call that somebody answers, hangs up on, or cannot answer
                if (t === 1) { set(a, LIVES, 0, 1); set(a, HP, 0, 1); }
                if (answer === 'nobody has one') [b, c].forEach((i) => set(i, LIVES, 0, 1));
                const s = state(a);
                if (s === CHOICE) { t0 = t0 || t; if (t === t0) note('choice'); if (answer === 'no' && t > t0 + 20 && t < t0 + 24) k[a] = UP; if (t > t0 + 40 && t % 50 < 4) k[a] = answer === 'back' && was ? 0 : A; }
                if (s === CALL) { if (!was) note('call for help'); was = was || t; if (answer === 'back' && t > was + 100 && t % 40 < 4) k[a] = B; else if (answer !== 'back' && t > was + 40 && t % 40 < 4) k[b] = F; if (answer === 'back' && t > was + 260) was = -1; }
                if (was === -1 && s === CHOICE) k[a] = t % 40 < 4 ? UP : t % 40 > 20 && t % 40 < 24 ? A : 0;
                if (t === STEP - 1) note('last life, ' + answer + ': lives ' + of(a, LIVES) + ', ' + s);
            };
            const doors_ = (late) => (t, k, a, b, c, d) => { // all at one door
                const e = objects(r).find((o) => o.type === 0x6F || o.type === 0x72);
                if (e) { if (t % 100 === 1) [0, 1, 2, 3].slice(0, PLAYERS).forEach((i) => { for (const x of machines) { const o = objects(x).find((v) => v.type === e.type); if (o) for (const q of [X, Y]) poke(x, K + i * 0x1A8 + q, x.u32(o.p + q), 4); } }); }
                for (let i = 0; i < PLAYERS; i++) if (t % 100 > 20 + (late ? i * 6 : 0) && t % 100 < 40) k[i] = UP;
            };
            const pull = (then) => (t, k, a, b) => { // a inhales b
                if (t < 300 && t % 100 === 1) { const left = n >> 4 & 1, far = [20, 28, 36][Math.floor(t / 100)]; set(a, 8, pos(a, 8) & ~1 | left, 4); put(b, a, left ? -far : far); }
                if (t % 100 > 4 && t % 100 < 60) k[a] = B;
                if (t % 100 > 70 && t % 100 < 80) k[a] = then;
                if (t % 100 === 40) note('inhaled: ' + state(b));
            };
            const ride = (t, k, a, b, c) => { if (t < 200 && t % 40 === 1) { put(b, a, 0); set(b, Y, pos(a, Y) - 0x1800, 4); if (c !== a) put(c, a, 10); } k[a] = t % 80 < 40 ? 0x10 : 0x20; if (t > 300 && t % 60 < 6) k[b] = A; };
            const home = (t, k, a, b, c) => { // L held long enough goes back to the hub; let go early it does not
                if (t > 30 && t < 200) k[a] = 0x200;
                if (t > 60 && t < 230) k[b] = 0x200;
                if (c !== a && t > 60 && t < 100) k[c] = 0x200;
                if (t === 600) note('home: rooms ' + [a, b, c].map((i) => of(i, ROOM) + 256 * of(i, ROOM + 1)).join());
            };
            const hit = (t, k, a, b) => { if (t % 200 === 10 && !of(a, 0x103)) giveTo(a, [1, 2, 5, 18, 7, 9][(n + a) % 6]); if (t % 60 === 0) put(b, a, 22); if (t % 60 > 6 && t % 60 < 40) k[a] = B; };
            const giveTo = (i, v) => { if (r.u16(K + i * 0x1A8 + POSE) !== 0 || r.u32(K + i * 0x1A8 + 8) & 0x3800B80 || (of(i, HP) << 24 >> 24) <= 0) return; set(i, TRANSITIONING, v, 1); set(i, POSE + 2, 0x16, 1); set(i, POSE + 3, 0, 1); for (const x of machines) poke(x, K + i * 0x1A8 + STATE, x === r ? GAIN | 1 : ourGain, 4); };
            const cases = [['food', feed(0)], ['one up', feed(0x63)], ['candy', feed(0x64)], ['call', call(false)], ['call, hung up', call(true)], ['life given', die('given')], ['life, no', die('no')], ['life, back', die('back')],
                ['nobody has a life', die('nobody has one')], ['door', doors_(false)], ['door, late', doors_(true)], ['inhale, spit', pull(B)], ['inhale, swallow', pull(0x80)], ['on top', ride], ['home', home], ['hits', hit]];
            const flat = list.filter((d) => !(d[0] >= 0x38D && d[0] <= 0x397) && r.u16(0x089331AC + d[0] * 0x28 + 0x08) !== undefined);
            let n = seed * 7 - 1, t = 1e9, t0 = 0, was = 0, more = 0;
            return (f, k) => {
                if (t >= STEP) { n++; t = -240; t0 = was = more = 0; }
                k.fill(0);
                const [what, go] = cases[n % cases.length], a = Math.floor(n / cases.length + n) % PLAYERS, [b, c, d] = [1, 2, 3].map((i) => (a + i) % PLAYERS);
                if (process.env.WATCH && (t === -1 || t === 300 || t === STEP - 1)) console.log(f, what, 'a', a, t, [0, 1, 2, 3].slice(0, PLAYERS).map((i) => [of(i, ROOM) + 256 * of(i, ROOM + 1), state(i), of(i, HP), of(i, LIVES)].join(' ')).join(' | '));
                if (++t <= 0) { // all well, in one room, side by side
                    const d = flat[(n * 13) % flat.length], who = [0, 1, 2, 3].slice(0, PLAYERS);
                    who.forEach((i) => { well(i); k[i] = state(i) === CHOICE ? (t % 40 < -36 ? UP : t % 40 < -16 && t % 40 > -20 ? A : 0) : state(i) === CALL ? (t % 40 > -4 ? B : 0) : 0; });
                    if (t < -90 && t % 40 === 0 && who.some((i) => r.u16(K + i * 0x1A8 + ROOM) !== d[0])) warp(d);
                    if (t === -60 && more++ < 6 && who.some((i) => r.u16(K + i * 0x1A8 + ROOM) !== d[0] || (of(i, HP) << 24 >> 24) <= 0 || pos(i, 8) & 0x3800B00)) t = -240;
                    if (t === 0) { note(what); [b, c, d].forEach((i, q) => { if (i !== a && q < PLAYERS - 1) put(i, a, (q + 1) * 14); }); }
                    return;
                }
                go(t, k, a, b, c, d);
            };
        },
        lost() {
            // Rooms 909 to 919. The lives run out one after the other; who has none waits, watching the others.
            const rooms_ = survey([0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x4F, 0x50, 0x51, 0x52]).map((e) => e[1]).filter((d) => d[0] >= 0x38D && d[0] <= 0x397), STEP = 2600, state = (i) => name(r, r.u32(K + i * 0x1A8 + STATE)) || '';
            let n = seed - 2, t = 1e9;
            return (f, k) => {
                if (t >= STEP) { n++; t = 0; }
                t++;
                const d = rooms_[n % rooms_.length], ways = n % 3;
                if (t < 500) { for (let i = 0; i < PLAYERS; i++) if ((of(i, HP) << 24 >> 24) > 0) { set(i, HP, 6, 1); set(i, LIVES, 2, 1); } if (t % 60 === 1 && t < 300) warp(d); k.fill(0); return; }
                for (let i = 0; i < PLAYERS; i++) { k[i] &= ~12; if ((of(i, HP) << 24 >> 24) > 0 && !(ways === 0 && i === PLAYERS - 1 && t < 1900)) { if (t > 500 + i * 300) { set(i, LIVES, 0, 1); set(i, HP, 0, 1); } else set(i, HP, 6, 1); } }
                for (let i = 0; i < PLAYERS; i++) { const s = state(i); if (/sub_08050B44|sub_08057E08/.test(s)) { note(s); k[i] = ways && t % 90 < 4 ? 1 : ways === 2 && t % 90 > 45 && t % 90 < 50 ? 2 : 0; } if (/sub_080506A8/.test(s)) note(s); }
                if (ways === 2 && t > 1200 && t % 90 > 60 && t % 90 < 64) k[PLAYERS - 1] = 0x100;
                if (t === STEP - 1) note('room ' + d[0] + ', lives ' + Array.from({ length: PLAYERS }, (_, i) => of(i, LIVES)).join());
            };
        },
        demo: () => (f, k) => k.fill(0),
        saves() {
            let n = seed * 11;
            return (f, k) => { heal(); k[0] &= ~8; if (f % 400 === 0) warp(list[(n += 13) % list.length]); };
        },
        load: () => (f, k) => { if (f < 165) return; if (f < 900) k[0] = f % 60 < 4 ? 1 : 0; else { heal(); k[0] &= ~8; } if (f % 1000 === 999) note('playing in room ' + room()); },
        menus() {
            let x = seed * 7919 + 1, held = 0, until = 0;
            const rnd = (n) => { x = (Math.imul(x, 1103515245) + 12345) & 0x7fffffff; return (x >> 8) % n; };
            return (f, k) => {
                if (f >= until) { held = held ? 0 : [1, 1, 1, 2, 0x80, 0x80, 0x40, 0x10, 0x20, 4, 8][rnd(11)]; until = f + 4 + rnd(24); }
                k[0] = f < 165 ? k[0] : held;
            };
        },
    };
    // Several people: what the lobby of the original does at its end, then their buttons where the cable would put them.
    const link = () => {
        const T = 0x0203F000, zero = (name, n) => r.m.HEAPU8.fill(0, r.offset(at(name)), r.offset(at(name)) + n), w = (name, v, n) => poke(r, at(name), v, n);
        r.call('TasksDestroyInPriorityRange', 0, 0xFFFF);
        w('gUnk_03003A04', r.u8(at('gUnk_03003790')), 1); w('gUnk_030068B0', 0, 1); w('gUnk_03006078', r.u8(at('gUnk_030039A4')), 1);
        r.call('VramResetHeapState'); r.call('EwramInitHeap');
        // Ours clears what it allocates; what lies in the original's free memory is not followed in calls from here.
        for (let p = at('gIwramHeap'); ;) { const n = r.u16(p), size = r.u16(p + 2) << 16 >> 16; if (size > 0) r.m.HEAPU8.fill(0, r.offset(p + 4), r.offset(p) + size); if (!n) break; p = 0x03000000 + n; }
        r.m.HEAPU8.fill(0, r.offset(0x02000008), r.offset(0x02000000) + r.u32(0x02000004));
        zero('gBgPalette', 0x200); zero('gObjPalette', 0x200); zero('gBldRegs', 6);
        w('gMainFlags', r.u32(at('gMainFlags')) | 3, 4);
        w('gSaveID', 0, 2); r.call('ClearSaveBuffer', 1); w('gAIKirbyState', 300, 4);
        for (let i = 0; i < 4; i++) { w('gUnk_0203AD1C', PACKED, 4); r.call('sub_08002C98', i, T + i * 2, T + 0x10 + i * 4, T + 0x20 + i * 8); }
        w('gRngVal', seed, 4);
        r.call('sub_08031C70', 1); r.call('sub_08031CD4');
        w('gUnk_0203AD24', 0, 1); w('gUnk_0203AD10', MODE, 4);
        poke(r, 0x04000128, SLOT << 4, 2); // where the game looks up its own slot
        r.call('sub_080332BC', PLAYERS, 0, T, T + 0x20, T + 0x10);
        poke(r, 0x04000128, 0, 2);
        r.m.HEAPU8.fill(0, r.offset(T), r.offset(T) + 0x40);
        if (wide) wide.m.HEAPU8[wide.m._gPortWideView] = 1;
        for (const x of ways) x.m._NodeLink(PLAYERS, SLOT, seed, MODE, OUR);
        views.forEach((v, i) => { v.start((1 << PLAYERS) - 1, (SLOT + i) % PLAYERS, seed, OURS); v.at = v.save(); });
    };
    const buttons = (k) => { // held and just pressed
        const a = at('gUnk_020382D0') + 8;
        for (const x of [r, ...ways]) for (let i = 0; i < PLAYERS; i++) { const was = x.u16(a + i * 2); poke(x, a + i * 2, k[i], 2); poke(x, a + 8 + i * 2, k[i] & ~was, 2); poke(x, a + 16 + i * 2, was & ~k[i], 2); }
    };
    // What the session has to have in common with the original way: heap addresses differ, some tasks live elsewhere.
    const heap = (v) => v >>> 24 === 2 || v >>> 24 === 3;
    const sprite = (o) => [0x10, 0x7C, 0xA4].some((b) => o >= b && o < b + 0x28); // a session animates Kirbys nobody here sees, too
    const HUD = 0x03000010, shared = (v) => { const hud = v.u32(HUD); return tasks(v).filter((e) => !e.local).map((e) => e.t + ':' + (e.t === hud ? 'hud' : e.main) + ':' + e.p).join(); };
    const quiet = (go) => { if (scan) scan.watch(false); go(); if (scan) scan.watch(true); }; // a snapshot covers all memory, used or not
    const apart = (f) => {
        const s = views[0], h = views.map((v) => v.hash()), l = views.map(shared), out = [];
        h.forEach((e, i) => { if (e.total !== h[0].total) out.push('hash of view ' + i + ': ' + h[0].regions.map((v, j) => v !== e.regions[j] ? s.m.UTF8ToString(s.m._NodeHashRegionName(j)) : '').filter(Boolean).join()); if (l[i] !== l[0]) out.push('tasks of view ' + i); });
        if (out.length || alone) return out;
        const num = (n) => { if (wide.u32(at(n)) !== s.u32(at(n))) out.push(n + ' ' + hex(wide.u32(at(n))) + '/' + hex(s.u32(at(n)))); };
        num('gRngVal'); num('gUnk_0203AD20');
        for (let o = 0; o < 4 * 0x1A8; o += 4) { const a = wide.u32(K + o), b = s.u32(K + o); if (a !== b && !(heap(a) && heap(b)) && !sprite(o % 0x1A8)) out.push('Kirby ' + Math.floor(o / 0x1A8) + ' +' + hex(o % 0x1A8) + ' ' + hex(a) + '/' + hex(b)); }
        const a = objects(wide), b = objects(s);
        if (a.length !== b.length) out.push('objects ' + a.length + '/' + b.length);
        else a.forEach((e, i) => { for (const o of [X, Y, SPEED, TYPE & ~3, OBJ_HP, STATE, ROOM]) if (wide.u32(e.p + o) !== s.u32(b[i].p + o)) out.push('object ' + hex(e.type) + ' +' + hex(o) + ' ' + hex(wide.u32(e.p + o)) + '/' + hex(s.u32(b[i].p + o))); });
        return out;
    };
    plans.files = plans.menus;
    const step = plans[scene](), rooms = new Set(), raw = ['demo', 'menus', 'load', 'files', 'items', 'endurance', 'collection', 'idle', 'filemenu'].includes(scene);
    let bad = 0, pictures = 0, f = 0, lost = 0, alone = false;
    for (; f < frames; f++) {
        const k = next(f);
        if (tape) tape.next();
        if (PLAYERS > 1 && f === START) link();
        if (PLAYERS > 1 ? f > START + 100 : raw || f > 2700) step(f, k);
        k.forEach((v, i) => { if ((v & 15) === 15 || PLAYERS > 1 && f < START + 120) k[i] &= ~12; });
        if (PLAYERS > 1 && f >= START) buttons(k);
        try { r.frame(k); } catch (e) { console.log(String(e), 'at frame', f, 'room', room()); bad++; break; }
        if (scan) { scan.watch(true); scan.frame = f; }
        for (const x of ways) ourFrame(x, k);
        const no = f % 8 || f <= START ? [] : Array.from({ length: 1 + (f >> 3) * 7 % 12 }, () => wrong());
        if (tape) tape.before();
        views.forEach((v, i) => { if (i && no.length) { quiet(() => v.save(v.at)); for (const w of no) v.frame(w, 0, 3); quiet(() => v.load(v.at)); } v.frame(k, 0, 1); });
        if (tape && f >= START) tape.frame(k);
        if (VIEWS && f > START && !lost) { const d = apart(f), odd = d.length && objects(wide).some((e) => { const q = wide.u32(e.p + 0x6C); return (e.type === 7 || e.type === 0x0E) && q > 0x02000000 && wide.u8(q) > 1; });
            // A Snooter that touches a hitbox takes a byte behind it for a type; a session has another heap there and leaves it alone. From here on only the views are compared.
            // In a session anyone skips the credits, and they are the same for all. The original leaves that to each console.
            if (!alone && tasks(wide).some((e) => fn(e.main) === 'sub_0802BA6C')) { alone = true; note('credits: only the views compared'); }
            else if (odd && !alone && !/^(hash|tasks)/.test(d[0])) { alone = true; note('Snooter and a hitbox: only the views compared from frame ' + f); } else if (d.length) { lost = f; console.log('the session parts at frame', f, 'room', room(), d.slice(0, 8).join('; ')); } }
        rooms.add(room());
        const p = cmp.picture();
        let d = cmp.state();
        const tiles = d.filter((e) => e.label === 'gCurLevelInfo' && /unk5FC/.test(e.field));
        if (tiles.length) { note('counters of animated tiles differ at frame ' + f); for (const e of tiles) for (let i = 0; i < 2; i++) c.m.HEAPU8[e.at + i] = r.u8(e.at + i); d = d.filter((e) => !tiles.includes(e)); }
        d = d.filter((e) => e.field !== '.unk2AD'); // pace of the cable while somebody saves; ours lets every console save
        cmp.follow();
        if (p.length && pictures++ < 4) console.log('picture, frame', f, 'room', room(), p.join('; ').slice(0, 300));
        if (d.length) {
            console.log('frame', f, 'room', room(), d.length, 'differences:', d.slice(0, 8).map((e) => e.label + ' ' + e.field + ' ' + hex(e.ref) + '/' + hex(e.ours)).join('; '));
            if (++bad >= 3) break;
        }
    }
    if (tape) tape.close(process.env.RECORD, seed, (1 << PLAYERS) - 1);
    const saved = [r.m.HEAPU8.slice(r.base[6], r.base[6] + 0x10000), c.m.HEAPU8.slice(0x09000000, 0x09010000)], other = saved[0].findIndex((v, i) => v !== saved[1][i]);
    console.log('save memory', other < 0 ? 'equal' : 'differs from 0x' + other.toString(16) + ', ' + saved[0].filter((v, i) => v !== saved[1][i]).length + ' bytes', 'used', saved[0].filter((v) => v !== 0xFF && v).length);
    if (scene === 'saves' || process.env.KEEP) fs.writeFileSync(SAVE, saved[0]);
    if (cmp.loose.size) console.log('pointers to blocks that never were a pair:', [...cmp.loose].map((a) => a.join(' x')).join('; '));
    if (cmp.reached) console.log('note a task of the original lies in gCurLevelInfo[0xFF] in', cmp.reached, 'frames');
    if (r.unsetReads(1).length) console.log('the original reads memory it never set:', r.unsetReads(1).join(', '));
    console.log([...notes].map((e) => e.join(' x')).join(', '));
    if (scan && scan.report()) bad++;
    if (lost) bad++;
    for (const s of r.outside()) console.log('original outside memory:', s);
    console.log(bad || pictures ? 'FAIL' : 'ok', scene, 'seed', seed, f, 'game frames,', rooms.size, 'rooms,', pictures, 'frames with another picture');
    process.exit(bad || pictures ? 1 : 0);
})();
