// One session seen from all four slots, with rollback. After every frame the state hash and the
// shared tasks (place, function, struct) must be equal in all views; tasks of the local view are left out.
//   node four.js <seed> [frames] [player mask] [cpu] [pause]
//   node four.js <file.bin>       a session recorded by port/ctr/test/tour.js
// With the word "fields" it also lists what differs outside the hash, apart from the part of a sprite
// that only says where and how it is drawn.
// Every 8 frames each view but the first runs up to 12 frames with wrong buttons and goes back.
'use strict';
const fs = require('fs'), path = require('path');
const { Core, players, tourist, doors, cpuPlan, tasks, fn, symbol } = require('./core.js');
const LOCAL_TASKS = 0x03006F00, HUD_TASK = 0x03000010;
const file = /\.bin$/.test(process.argv[2]) && fs.readFileSync(process.argv[2]), words = process.argv.slice(3);
const [seed, frames, mask] = file ? [8, 4, 12].map((o) => file.readUInt32LE(o)) : [+process.argv[2], +words[0] || 20000, +words[1] || 15];
const size = file ? (file.length - 16) / frames : 0, name = file ? path.basename(process.argv[2]) : 'seed ' + seed;
const fields = words.includes('fields'), wantCpu = words.includes('cpu'), pause = words.includes('pause');

// Opens the pause menu now and then; everybody presses buttons in it.
function menus(seed) {
    let x = seed * 31 + 7, f = 0, who = 0, held = [0, 0, 0, 0];
    const r = (n) => { x = (Math.imul(x, 1103515245) + 12345) & 0x7fffffff; return (x >> 8) % n; };
    return (keys) => {
        const t = f++ % 700;
        if (t < 400) return keys;
        if (t === 400) who = r(4);
        if (t < 440) return [0, 1, 2, 3].map((i) => i === who && t % 20 < 4 ? 8 : 0);
        if (t < 640) { if (t % 6 === 0) held = held.map(() => r(3) ? 0 : [1, 4, 4, 0x10, 0x20, 0x40, 0x80, 0x100, 0x200, 2, 8][r(11)]); return t % 6 < 3 ? held : [0, 0, 0, 0]; }
        return [0, 1, 2, 3].map(() => t % 20 < 4 ? 2 : 0);
    };
}

// Drawing only: tiles, frame, flags but "animation has ended", place, layer, palette.
function drawn(sprite, o, a, b) {
    const at = o - sprite;
    return at === 0 || at === 4 || at === 0x10 || (at === 8 && !((a ^ b) & 0x4000))
        || (at === 0x14 && !((a ^ b) >>> 16)) || (at === 0x1c && !((a ^ b) & 0xff));
}
const differ = new Map();
function compare(c, f) {
    const note = (key, a, b) => { const e = differ.get(key); if (e) e.n++; else differ.set(key, { f, n: 1, ex: a.toString(16) + ' / ' + b.toString(16) }); };
    for (const t of tasks(c[0])) if (t.t < LOCAL_TASKS && t.size) {
        const kind = c[0].u8(t.p), name = fn(t.main), dtor = fn(c[0].u32(t.t + 12)), base = /^Object(Base)?Destroy$/.test(dtor);
        const sprite = base ? (kind === 3 ? 0xc : 0x10) : 1e9, type = name === 'ObjectMain' ? '.' + c[0].u8(t.p + 0x82).toString(16) : '';
        if (t.t === c[0].u32(HUD_TASK)) continue;
        for (let i = 1; i < c.length; i++) for (let o = 0; o < t.size; o += 4) {
            const a = c[0].u32(t.p + o), b = c[i].u32(t.p + o);
            if (a !== b && !drawn(sprite, o, a, b)) note(name + (o >= 0xb4 ? type : '') + '+0x' + o.toString(16), a, b);
        }
    }
    for (const [from, to] of [[0x02020080, 0x0203F000], [0x03000000, 0x03003a20], [0x03006030, LOCAL_TASKS]]) {
        const ref = new Uint32Array(c[0].m.HEAPU8.buffer, from, (to - from) >> 2);
        for (let i = 1; i < c.length; i++) {
            const o = new Uint32Array(c[i].m.HEAPU8.buffer, from, (to - from) >> 2);
            for (let j = 0; j < ref.length; j++) if (ref[j] !== o[j]) {
                const a = from + j * 4;
                if (a >= 0x02020EE0 && a < 0x02021580) { const k = (a - 0x02020EE0) % 0x1A8; if (!drawn(0x10, k, ref[j], o[j]) && !drawn(0x7c, k, ref[j], o[j]) && !drawn(0xa4, k, ref[j], o[j])) note('gKirbys+0x' + k.toString(16), ref[j], o[j]); }
                else if (a >= 0x02023530 && a < 0x02024ed0) note('gCurLevelInfo+0x' + ((a - 0x02023530) % 0x668).toString(16), ref[j], o[j]);
                else note(symbol(a).split('+')[0], ref[j], o[j]);
            }
        }
    }
}

(async () => {
    const c = [];
    for (let s = 0; s < 4; s++) if (mask >> s & 1) { const x = await Core.open(); x.start(mask, s, seed); x.at = x.save(); c.push(x); }
    const next = players(seed), wrong = players(seed + 1000), tour = file ? null : tourist(seed, doors(c[0]));
    const cpu = wantCpu ? cpuPlan(seed) : () => ~mask & 15, menu = menus(seed), rooms = new Set();
    const bad = { hash: 0, tasks: 0, palette: 0 }, first = {}, note = (k, f) => { if (!bad[k]++) first[k] = f; };
    let kept = 0, regions = '', paused = 0, inMenu = false;
    for (let f = 1; f <= frames; f++) {
        const at = file && file.subarray(16 + (f - 1) * size, 16 + f * size);
        let k = file ? [0, 1, 2, 3].map((i) => at.readUInt16LE(i * 2)) : next();
        const away = file ? at[8] : cpu();
        if (pause) k = menu(k);
        if (tour) tour(c);
        const depth = 1 + (f >> 3) * 7 % 12;
        const no = f % 8 ? [] : Array.from({ length: depth }, () => wrong());
        c.forEach((x, n) => {
            if (file) {
                for (let i = 0; i < 4; i++) if (at.readUInt16LE(12 + i * 4) !== 0xFFFF) x.m._NodeWarp(i, at.readUInt16LE(12 + i * 4), at[14 + i * 4], at[15 + i * 4]);
                for (let o = 76; o < size; o += 8) if (at.readUInt32LE(o)) x.m.HEAPU32[at.readUInt32LE(o) >> 2] = at.readUInt32LE(o + 4);
            }
            if (n && no.length) { x.save(x.at); for (const w of no) x.frame(w, away, 3); x.load(x.at); }
            x.frame(k, away, 1);
        });
        const h = c.map((x) => x.hash());
        if (h.some((x) => x.total !== h[0].total)) {
            if (!bad.hash) regions = h[0].regions.map((v, i) => (h.some((x) => x.regions[i] !== v) ? c[0].m.UTF8ToString(c[0].m._NodeHashRegionName(i)) : '')).filter(Boolean).join();
            note('hash', f);
        }
        // The heart display of a player who has died looks different on that player's console.
        const lists = c.map((x) => { const hud = x.u32(HUD_TASK); return tasks(x).filter((t) => t.t < LOCAL_TASKS).map((t) => t.t + ':' + (t.t === hud ? 'hud' : t.main) + ':' + t.p).join(); });
        if (lists.some((x) => x !== lists[0])) note('tasks', f);
        const has = tasks(c[0]).some((t) => fn(t.main) === 'PauseMenuMain');
        if (has && !inMenu) paused++;
        inMenu = has;
        if (!has && !tasks(c[0]).some((t) => fn(t.main) === 'UpdatePaletteEffects')) note('palette', f);
        if (fields && f % 3 === 0 && !has) compare(c, f);
        for (let i = 0; i < 4; i++) rooms.add(c[0].u16(0x02020EE0 + i * 0x1A8 + 0x60));
        if (f % 8 === 1) { let n = 0; for (let p = 0x02000000; p; p = c[0].u32(p) >>> 0) if ((c[0].u32(p + 4) | 0) < 0 && c[0].u32(p + 4) & 1) n++; kept = Math.max(kept, n); }
    }
    for (const [k, e] of [...differ].sort((a, b) => (a[0] < b[0] ? -1 : 1))) console.log('  ' + k, 'x' + e.n, 'from frame', e.f, e.ex);
    const fail = bad.hash || bad.tasks;
    console.log(fail ? 'FAIL' : 'ok', name, 'mask', mask, frames, 'frames,', c.length, 'views,', rooms.size, 'rooms,', paused, 'pauses, most structs kept', kept,
        '| frames that differ: hash', bad.hash, first.hash ? `(from ${first.hash}: ${regions})` : '', 'tasks', bad.tasks, first.tasks ? `(from ${first.tasks})` : '', '| without palette task', bad.palette, first.palette || '');
    process.exit(fail ? 1 : 0);
})();
