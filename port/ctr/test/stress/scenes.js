// Plays scenes that are meant to be heavy and records them for model.c.
//   node scenes.js OUT.rec SCENE [players 0-4, default 4] [seed] [option...]
// Scenes: room ROOM,X,Y            everybody in it, random play
//         ability N ROOM,X,Y       everybody has ability N and uses it all the time
//         magic K ROOM,X,Y [one]   everybody casts Magic at once and gets outcome K (0 to 4; 4 = Meta Knight); one: only the first player,
//                                  busy: the first half; the others play
//         boss N ROOM,X,Y          a fight with ability N (0 = as they come); the boss is weak from the middle on
//         doors ROOM,X,Y           in and out of rooms: everybody goes to another one every 60 frames
//         pause ROOM,X,Y           the pause menu and the maps
//         opening                  from the title screen on, with 0 players: waits, then goes through the menus into the first room
//         mix                      chance: rooms, abilities, doors and buttons by the seed
// It writes only to memory of the game that holds plain numbers: ability, health, place. The rest is the game's own doing.
'use strict';
const path = require('path');
const { Core, players, doors, tasks, fn } = require('../../../core/tests/core.js');
const { Recorder } = require('./record.js');
const K = (i) => 0x02020EE0 + i * 0x1A8, X = 0x40, Y = 0x44, ROOM = 0x60, HP = 0x100, ABILITY = 0x103, ANIM = 0xD4, D9 = 0xD9, TYPE = 0x82, OBJ_HP = 0x80;
const s8 = (v) => v << 24 >> 24, [A, B, SEL, START, R, L, U, D] = [1, 2, 4, 8, 16, 32, 64, 128], MAGIC = 21;

async function play(scene, args, count, seed, file) {
    const c = await Core.open(), mask = (1 << count) - 1, list = doors(c), next = players(seed), r = new Recorder(c, mask, seed);
    const who = [...Array(Math.max(1, count)).keys()], place = (s) => s.split(',').map(Number), at = args.find((a) => /,/.test(a)), to = at && place(at);
    const n = Number(args[0]), keys = [0, 0, 0, 0], most = { objects: 0, tasks: 0 };
    let seen = {};
    const objects = () => tasks(c).filter((t) => t.p && t.size >= 0xB4 && c.u8(t.p) === 1).map((t) => ({ p: t.p, type: c.u8(t.p + TYPE), room: c.u16(t.p + ROOM) }));
    const heal = () => { for (const i of who) { const h = s8(c.u8(K(i) + HP)); if (h > 0 && h < 4) r.poke(K(i) + HP, 6, 1); } };
    const step = () => {
        r.frame(keys);
        const all = tasks(c);
        most.tasks = Math.max(most.tasks, all.length);
        most.objects = Math.max(most.objects, all.filter((t) => t.p && c.u8(t.p) >= 1 && c.u8(t.p) <= 3 && t.size >= 0x50).length);
    };
    const send = (where) => { // one place for all, or one for each
        const left = new Set(who);
        for (let f = 0; f < 400 && left.size; f++) {
            for (const i of left) if (r.warp(i, Array.isArray(where[0]) ? where[i % where.length] : where)) left.delete(i);
            keys.fill(0); step();
        }
        if (left.size) throw new Error('nobody gets into ' + where);
        for (let f = 0; f < 45; f++) step();
    };
    const lacks = (i, ability) => ability && c.u8(K(i) + ABILITY) !== ability;
    const give = (ability, to = who) => { // before a scene; who loses it gets it back while standing still
        for (let f = 0; f < 200 && (f < 60 || to.some((i) => lacks(i, ability) || c.u16(K(i) + ANIM))); f++) { keys.fill(0); heal(); for (const i of to) if (lacks(i, ability)) r.gain(i, ability); step(); }
    };
    for (let f = 0; f < 120; f++) step();
    r.begin = 0;
    const attack = (f, i) => { // all ways to use the button, everybody the same one at the same time
        const t = f % 40, way = Math.floor(f / 40) % 8, side = Math.floor(f / 320) % 2 === (i & 1) ? R : L;
        switch (way) {
        case 0: return t < 4 ? B : 0;
        case 1: return t < 34 ? B : 0;
        case 2: return (t < 12 ? side : t < 34 ? side | B : 0);
        case 3: return t < 10 ? A : t < 30 ? B : 0;
        case 4: return t < 4 ? U : t < 34 ? U | B : 0;
        case 5: return t < 4 ? D : t < 34 ? D | B : 0;
        case 6: return t < 3 || t > 5 && t < 9 ? side : t < 30 ? side | B : 0;
        default: return t % 6 < 3 ? B : side;
        }
    };
    const strike = () => objects().filter((o) => o.type <= 0x52);
    if (scene === 'room') {
        send(to); r.begin = r.rows.length;
        for (let f = 0; f < 200; f++) { next().forEach((k, i) => { keys[i] = k & ~(START | SEL); }); heal(); step(); }
    } else if (scene === 'ability') {
        send(to); give(n); r.begin = r.rows.length;
        let has = 0;
        for (let f = 0; f < 330; f++) { heal(); for (const i of who) { const no = lacks(i, n); if (no) r.gain(i, n); else has++; keys[i] = no ? 0 : attack(f, i); } step(); }
        seen = { has: Math.round(has / 3.3 / who.length) + '%' };
    } else if (scene === 'magic') {
        send(to); r.begin = r.rows.length;
        const casters = args.includes('one') ? [0] : args.includes('busy') ? who.slice(0, who.length + 1 >> 1) : who; let hits = 0;
        give(MAGIC, casters); const before = strike().length;
        for (let f = 0; f < 420; f++) {
            heal();
            const free = next();
            for (const i of who) keys[i] = casters.includes(i) ? f >= 4 && f < 8 ? B : 0 : args.includes('busy') ? free[i] & ~(START | SEL) : 0;
            for (const i of casters) if (f > 10 && f < 400 && c.u8(K(i) + ABILITY) === MAGIC && c.u8(K(i) + D9) !== n && c.u16(K(i) + ANIM) === 52) r.poke(K(i) + D9, n, 1);
            step();
            const mk = tasks(c).filter((t) => fn(t.main) === 'sub_08083B04').length;
            if (mk) hits = Math.max(hits, mk);
        }
        seen = { meta: hits, enemies: before, left: strike().length };
    } else if (scene === 'boss') {
        send(to); r.begin = r.rows.length;
        const arm = n; if (arm) give(arm); let least = 999;
        for (let f = 0; f < 900; f++) {
            heal(); for (const i of who) if (lacks(i, arm)) r.gain(i, arm);
            const all = objects().filter((o) => o.type >= 0x38 && o.type <= 0x52);
            for (const o of all.slice(0, 4)) { const h = c.u16(o.p + OBJ_HP) << 16 >> 16; least = Math.min(least, h); if (f > 450 && h > 1) r.poke(o.p + OBJ_HP, 1, 2); }
            if (all[0] && f % 90 === 30) for (const i of who) { r.poke(K(i) + X, c.u32(all[0].p + X) + (i - 1) * 0x1000); r.poke(K(i) + Y, c.u32(all[0].p + Y)); }
            for (const i of who) keys[i] = lacks(i, arm) && f % 80 < 40 ? 0 : attack(f, i);
            step();
        }
        seen = { least };
    } else if (scene === 'doors') {
        const near = !to ? 0 : list.findIndex((d) => d[0] === to[0]);
        r.begin = r.rows.length;
        for (let f = 0; f < 600; f++) {
            if (f % 60 === 0) for (const i of who) r.want = Object.assign(r.want || [], { [i]: list[(near + 7 * i + f / 60 * 3) % list.length] });
            for (const i of who) if (r.want[i] && r.warp(i, r.want[i])) r.want[i] = null;
            heal(); next().forEach((k, i) => { keys[i] = k & ~(START | SEL); }); step();
        }
    } else if (scene === 'mix') {
        let x = seed * 7919 + 13; const rnd = (m) => { x = Math.imul(x, 1103515245) + 12345 & 0x7fffffff; return (x >> 8) % m; };
        const spot = () => list[rnd(list.length)], together = rnd(3); let base = spot();
        send(together ? base : who.map(spot)); r.begin = r.rows.length;
        const has = who.map(() => 1 + rnd(26)), want = who.map(() => null), way = who.map(() => rnd(2));
        for (let f = 0; f < 600; f++) {
            if (f % 150 === 149) { base = spot(); if (together) want.fill(base); else want[rnd(who.length)] = base; }
            for (const i of who) if (want[i] && r.warp(i, want[i])) want[i] = null;
            heal();
            for (const i of who) { if (lacks(i, has[i])) r.gain(i, has[i]); if (f % 120 === 119) has[i] = 1 + rnd(26); }
            const free = next();
            for (const i of who) keys[i] = lacks(i, has[i]) && f % 60 < 20 ? 0 : way[i] ? attack(f, i) : free[i] & ~(START | SEL);
            step();
        }
    } else if (scene === 'opening') {
        for (let f = 0; f < 7000; f++) { keys[0] = f < 2500 ? 0 : f % 60 < 4 ? [A, START, A, A, B, A][Math.floor(f / 60) % 6] : f > 5000 && f % 200 < 100 ? R : 0; step(); }
    } else if (scene === 'pause') {
        send(to); r.begin = r.rows.length;
        r.poke(0x0203897C, 0x3FF, 4); // the maps of all areas
        for (let f = 0; f < 700; f++) { keys.fill(0); keys[0] = f < 4 || f >= 640 && f < 644 ? START : f > 60 && f < 600 && f % 40 < 4 ? [R, R, R, SEL, L, R, SEL, R, U, SEL, D, 256, 512][Math.floor(f / 40)] || 0 : 0; step(); }
    } else throw new Error('no scene ' + scene);
    r.save(file);
    return { frames: r.rows.length, begin: r.begin, ...most, ...seen };
}
module.exports = { play };
if (require.main === module) {
    const [file, scene, ...rest] = process.argv.slice(2), at = rest.findIndex((a) => /,/.test(a)), args = rest.slice(0, at + 1), more = rest.slice(at + 1);
    const nums = more.filter((a) => /^\d+$/.test(a)).map(Number);
    play(scene, [...args, ...more.filter((a) => !/^\d+$/.test(a))], nums[0] ?? 4, nums[1] ?? 1, file).then((o) => { console.log(path.basename(file), scene, rest.join(' '), JSON.stringify(o)); process.exit(0); }, (e) => { console.log('FAIL', scene, rest.join(' '), e.message); process.exit(1); });
}
