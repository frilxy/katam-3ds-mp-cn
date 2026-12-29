// The smaller snapshots of katam_lean.c against whole ones. Needs a build with LEAN=1.
//   KATAM_CORE=<folder> node lean.js stores [seed] [frames] [player mask, 0 = offline] [full]
//       every store to a part that a snapshot may leave out must have been noticed (katam-scan.wasm). For video memory
//       also those that change nothing
//   KATAM_CORE=<folder> node lean.js ring [seed] [frames] [player mask, 0 = offline] [control]
//       goes back to any of the last 13 frames through a ring of slots that is never cleared. After each
//       load all memory must equal the whole snapshot of that frame.
//   KATAM_CORE=<folder> node lean.js rooms [frames in each] [control]    the same in every room
// "full" as last argument: sprite memory runs out, so the game unpacks tiles at ewram_end.
// Negative controls, which must fail, spoil one byte behind the back of the code: heap level end vram solid shape map1 map2 map3 demo.
'use strict';
const { Core, doors, tourist, players, offline, cpuPlan, tasks, scanFile } = require('./core.js');
const HEAP = 0x02000000, HEAP_END = 0x02020000, LEVEL = 0x02028EE0, LEVEL_END = 0x020382A0, REST_END = 0x0203AE00, END = 0x02040000,
    VRAM = 0x06000000, MAPS = 0x0600B000, MAPS_END = 0x06010000, VRAM_END = 0x06018000, BLOCK = 0x400;
const [mode = 'ring', ...rest] = process.argv.slice(2), SLOTS = 13;
// The parts of EWRAM with a number of their own, as kPart in katam_lean.c.
const PARTS = [[0x02024EE0, 0x02026D40], [0x02026D60, 0x02028BE0],
    [LEVEL, 0x0202CBC0], [0x0202CBC0, 0x020308C0], [0x020308C0, 0x020345A0], [0x020345A0, LEVEL_END], [0x020389A0, 0x0203A9A0]];
const PART_AT = (MAPS - VRAM) / BLOCK;
const fail = (...s) => { console.log('FAIL', mode, ...s); process.exit(1); };
const lean = (c) => { const p = c.m._NodeLean(); return { top: c.u32(p + 4), end: c.u32(p + 8), level: c.u32(p + 12), vram: Array.from({ length: (VRAM_END - VRAM) / BLOCK }, (_, i) => c.u32(p + 16 + i * 4)) }; };

// Leaves the game with little memory for sprites from now on. A full heap is no test: the game breaks by itself.
const squeeze = (c) => { c.m.HEAPU16[0x03002488 >> 1] = 160; }; // gVramHeapMaxTileSlots

async function stores([seed = 1, frames = 6000, mask = 15], full) {
    let on = false, top = 0, level = '', end = '', blocks = 0;
    const part = PARTS.map(() => ''), parts = PARTS.map(() => 0);
    const vram = new Map(); // block: who wrote to it first in this frame
    const where = () => [...new Error().stack.matchAll(/at (?:\S+\.)?(\w+) \(wasm/g)].map((m) => m[1]).slice(0, 5).join(' < ');
    const store = (id, bytes, offset, ptr) => {
        const a = (ptr >>> 0) + offset;
        if (on && a + bytes > VRAM && a < VRAM_END && (a < MAPS || a >= MAPS_END)) {
            const b = Math.max(0, a - VRAM) / BLOCK | 0;
            if (!vram.has(b)) vram.set(b, where());
        }
        if (!on || a < HEAP || a >= END) return ptr;
        PARTS.forEach(([from, to], i) => { if (!part[i] && a + bytes > from && a < to) part[i] = where(); });
        if (a < HEAP_END) top = Math.max(top, a + bytes);
        else if (a + bytes > LEVEL && a < LEVEL_END) level = level || where();
        else if (a + bytes > REST_END) end = end || where();
        return ptr;
    };
    Error.stackTraceLimit = 20;
    const wasm = await WebAssembly.compile(scanFile());
    const c = await Core.open(null, null, { instantiateWasm: (imports, done) => {
        for (const { module, name } of WebAssembly.Module.imports(wasm)) {
            if (name === 'store_ptr') imports[module][name] = store;
            else if (name === 'load_ptr') imports[module][name] = (id, bytes, offset, ptr) => ptr;
            else if (imports[module][name] === undefined) imports[module][name] = (id, v) => v;
        }
        WebAssembly.instantiate(wasm, imports).then((i) => done(i));
        return {};
    } });
    const list = doors(c), next = mask ? players(seed) : offline(seed), cpu = cpuPlan(mask ? seed : 0), seen = new Set();
    let last = lean(c), levels = 0, f = 0;
    const step = (what, run) => {
        level = end = '', vram.clear(), part.fill('');
        on = true; run(); on = false;
        const now = lean(c);
        if (top > now.top) fail(what, 'frame', f, 'heap written up to', top.toString(16), 'mark', now.top.toString(16));
        if (level && now.level === last.level) fail(what, 'frame', f, 'level map written unnoticed by', level);
        if (end && !now.end) fail(what, 'frame', f, 'end of EWRAM written unnoticed by', end);
        part.forEach((who, i) => { if (who && now.vram[PART_AT + i] === last.vram[PART_AT + i]) fail(what, 'frame', f, 'part', i, 'written unnoticed by', who); parts[i] += !!who; });
        for (const [b, who] of vram) if (now.vram[b] === last.vram[b]) fail(what, 'frame', f, 'video memory', (VRAM + b * BLOCK).toString(16), 'written unnoticed by', who);
        levels += !!level, blocks += vram.size;
        last = now;
    };
    const frame = () => { step('play', () => c.frame(next(), cpu())); f++; for (let i = 0; i < 4; i++) seen.add(c.u16(0x02020EE0 + i * 0x1A8 + 0x60)); };
    if (mask) step('start', () => c.start(mask, seed & 3, seed));
    const tour = mask ? tourist(seed, list) : () => {};
    while (f < frames) { if (full && f >= 600) squeeze(c); tour([c]); frame(); }
    if (mask) for (const d of new Map(list.map((d) => [d[0], d])).values()) { // and into every room
        for (let i = 0; i < 4; i++) for (let t = 0; !c.m._NodeWarp(i, ...d) && t < 200; t++) frame();
        for (let i = 0; i < 60; i++) frame();
    }
    // The goal game: everyone stands on the star until it leaves, and rides it to the next room.
    if (mask) for (const room of [980, 981, 982]) {
        const kirby = (i) => 0x02020EE0 + i * 0x1A8, here = () => [0, 1, 2, 3].filter((i) => mask >> i & 1);
        for (let i = 0; i < 4; i++) for (let t = 0; !c.m._NodeWarp(i, room, 7, 71) && t < 200; t++) frame();
        let on_it = false, inside = 0;
        for (let i = 0; i < 2400; i++) {
            const star = !on_it && tasks(c).find((t) => c.u8(t.p + 0x82) === 0x85 && c.u16(t.p + 0x60) === room);
            if (star) for (const k of here()) for (const at of [0x40, 0x44]) c.m.HEAPU32[kirby(k) + at >> 2] = c.u32(star.p + at);
            on_it = on_it || here().some((k) => c.u16(kirby(k) + 0x60) === room && c.u16(kirby(k) + 0xD4) >= 90);
            frame();
            if (c.u16(kirby(here()[0]) + 0x60) === room) inside++; else if (on_it) break;
        }
        if (!on_it) fail('the star of room', room, 'never left');
        console.log('   goal game', room, 'left the ground, frames in the room', inside, 'then room', c.u16(kirby(here()[0]) + 0x60));
    }
    if (full && !last.end) fail('sprite memory never ran out');
    console.log('ok stores: seed', seed, 'mask', mask, f, 'frames,', seen.size, 'rooms, level maps written in', levels, 'frames,', blocks, 'blocks of video memory, heap mark', last.top.toString(16), 'end', last.end, 'each part written in', parts.join(' '), 'frames');
}

async function ring(seed, frames, mask, control, every) {
    const c = await Core.open(), size = c.m._KatamStateSize(), H = c.m.HEAPU8, room = every && [...new Map(doors(c).map((d) => [d[0], d])).values()];
    const slots = [], whole = [], now = c.m._malloc(size), seen = new Set();
    for (let i = 0; i < SLOTS; i++) { slots.push(c.m._calloc(1, size + c.m._NodeLeanHead())); whole.push(c.m._malloc(size)); }
    let x = seed * 7919 + 1, back = 0, loads = 0, saved = 0, loaded = 0, spoilt = false, least = 1e9, most = 0;
    const r = (n) => { x = (Math.imul(x, 1103515245) + 12345) & 0x7fffffff; return (x >> 8) % n; };
    if (mask) c.start(mask, seed & 3, seed);
    const next = mask ? players(seed) : offline(seed), tour = mask && !every ? tourist(seed, doors(c)) : () => {}, cpu = cpuPlan(mask ? seed : 0);
    const total = every ? room.length * every : frames;
    let turns = 0, first = 0; // the oldest frame that is still in the ring
    for (let f = 0; f < total; f++) {
        if (every) { const d = room[f / every | 0]; if (f % every < 60) for (let i = 0; i < 4; i++) if (c.u16(0x02020EE0 + i * 0x1A8 + 0x60) !== d[0]) c.m._NodeWarp(i, ...d); }
        turns++;
        tour([c]);
        c.m._NodeLeanMoved();
        c.m._NodeLeanSave(slots[f % SLOTS]); const n = c.m._NodeLeanMoved(); saved += n; least = Math.min(least, n); most = Math.max(most, n);
        c.m._KatamStateSave(whole[f % SLOTS]);
        if (control === 'full' && f >= 600) squeeze(c);
        c.frame(next(), cpu(), 3);
        for (let i = 0; i < 4; i++) seen.add(c.u16(0x02020EE0 + i * 0x1A8 + 0x60));
        const spoil = control && control !== 'full' && f > total / 2 && !spoilt;
        if (spoil) { H[{ heap: HEAP_END - 100, level: LEVEL + 5000, end: END - 100, vram: VRAM + 0x4321, solid: 0x02025000, shape: 0x02027000, map1: 0x0202D000, map2: 0x02031000, map3: 0x02035000, demo: 0x02039000 }[control]] ^= 1; spoilt = true; }
        if (!spoil && r(12)) continue;
        const to = Math.max(first, f - r(SLOTS)); // any frame still in the ring
        c.m._NodeLeanLoad(slots[to % SLOTS]); loaded += c.m._NodeLeanMoved(); loads++; back += f + 1 - to;
        c.save(now);
        if (c.m._NodeLeanMissed()) fail('seed', seed, 'turn', turns, 'video memory changed unnoticed at', c.m._NodeLeanMissed().toString(16));
        const a = Buffer.from(H.buffer, now, size), b = Buffer.from(H.buffer, whole[to % SLOTS], size);
        if (!a.equals(b)) { let o = 0; while (a[o] === b[o]) o++; fail('seed', seed, 'turn', turns, 'frame', f, 'back to', to, 'first difference at snapshot offset 0x' + o.toString(16)); }
        first = Math.max(first, f - SLOTS + 1);
        f = to - 1; // the next turn plays this frame again, with other buttons
    }
    if (control === 'full' && !lean(c).end) fail('sprite memory never ran out');
    const kb = (n) => (n / 1024).toFixed(1) + ' KB';
    console.log('ok', mode + ': seed', seed, 'mask', mask, total, 'frames in', turns, 'turns,', seen.size, 'rooms,', loads, 'loads,', (back / loads).toFixed(1), 'frames back; EWRAM and video memory copied by a save', kb(saved / turns),
        '(' + kb(least), 'to', kb(most) + '), by a load', kb(loaded / loads), 'of 352 KB; heap mark', lean(c).top.toString(16), 'end', lean(c).end);
}
(async () => {
    if (mode === 'stores') await stores(rest.slice(0, 3).map(Number), rest[3] === 'full');
    else if (mode === 'ring') await ring(...[1, 8000, 15].map((d, i) => rest[i] === undefined ? d : Number(rest[i])), rest[3]);
    else if (mode === 'rooms') await ring(2, 0, 15, rest[1], Number(rest[0] || 150));
    else throw Error('no mode ' + mode);
})();
