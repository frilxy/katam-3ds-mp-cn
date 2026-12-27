// Every room of the game with a hook on every load and store, as in memory.js: a GBA ignores an
// access outside its memory, a 3DS stops the program. Random play does not reach every object.
//   node rooms.js [first room] [last room]        all of them: a few minutes, JOBS=4 at a time
//   node rooms.js one <room> <way>                one visit, to repeat a finding
// Eight ways to visit a room: 1 or 4 people, without or with an ability, early or late in the
// story. In each, a Kirby goes next to every object and to both sides of every door, plays there
// and goes through the doors.
'use strict';
const fs = require('fs'), path = require('path'), crypto = require('crypto');
const { fork } = require('child_process');
const { Core, doors, offline, tasks, fn, OUT } = require('./core.js');
const WASM = path.join(OUT, 'katam-scan.wasm'), WAYS = 8, PARTS = +process.env.JOBS || 4, LIMIT = 1500; // frames of play in a visit
const TOP = [0, 0, 0x02040000, 0x03008000, 0x04001000, 0x05001000, 0x06018000, 0x07001000, 0x09000000, 0x09020000];
// Stands in for gCurLevelInfo[0xFF], see the port's tools/gba_reads.py: always zero.
const NO_LEVEL = [0x0203B590, 0x0203BBF8];
const ROOMS = 983, LEVELS = 0x08D6CD0C, ATTRIBUTES = 0x082D88B8;
const KIRBY = 0x02020EE0, LEVEL = 0x02023530, TILES = 0x02024ED0, SLOTS = 0x02023388;
const A = 1, B = 2, RIGHT = 0x10, LEFT = 0x20, UP = 0x40, DOWN = 0x80;
const wayName = (w) => (w & 1 ? '4 people' : '1 person') + (w & 2 ? ', abilities' : ', no ability') + (w & 4 ? ', late' : ', early');
const inRom = (p) => p >= 0x08000000 && p < 0x09000000;

const hash = (b) => crypto.createHash('sha1').update(b).digest('hex').slice(0, 12);

let c, on = false, frame = 0, hits = new Map();
function check(id, bytes, offset, ptr, write) {
    const a = (ptr >>> 0) + offset;
    if (a >= 0x0A000000 || !on) return;
    const r = a >>> 24, readOnly = r === 8 || a >= NO_LEVEL[0] && a < NO_LEVEL[1];
    if (r > 1 && a + bytes <= TOP[r] && !(write && readOnly)) return;
    let h = hits.get(id);
    if (!h) {
        const at = [...new Error().stack.matchAll(/at (?:\S+\.)?(\w+) \(wasm/g)].map((m) => m[1]);
        hits.set(id, h = { id, n: 0, frame, text: `${write ? 'write' : 'read'} of ${bytes} at 0x${a.toString(16)} in ${at.slice(0, 6).join(' < ')}` });
    }
    h.n++;
}
// The hooks as a WebAssembly module: a call from there to JavaScript is slow, and nearly every
// access is a good one. Only those that may be bad are handed to check().
function hooks() {
    const leb = (n) => { const o = []; for (;;) { const b = n & 127; n >>= 7; if (n === 0 && !(b & 64) || n === -1 && b & 64) { o.push(b); return o; } o.push(b | 128); } };
    const vec = (l) => [...leb(l.length), ...l.flat()], str = (t) => vec([...Buffer.from(t)].map((x) => [x]));
    const section = (id, body) => [id, ...leb(body.length), ...body];
    const I32 = 0x7F, IF = 0x04, END = 0x0B, RETURN = 0x0F, AND = 0x71, NONE = 0x40, LT = 0x49, GE = 0x4F;
    const get = (i) => [0x20, i], num = (n) => [0x41, ...leb(n | 0)], back = [...get(3), RETURN, END];
    const within = (from, to) => [...get(4), ...num(from), GE, ...get(4), ...num(to - 8), LT, AND, IF, NONE, ...back];
    // (id, bytes, offset, ptr) with the address in local 4
    const access = (write) => [1, 1, I32, ...get(2), ...get(3), 0x6A, 0x22, 4, ...num(0x0A000000), GE, IF, NONE, ...back,
        ...(write ? [...within(0x02000000, NO_LEVEL[0]), ...within(NO_LEVEL[1], TOP[2])] : [...within(0x02000000, TOP[2]), ...within(0x08000000, TOP[8])]),
        ...within(0x03000000, TOP[3]), ...within(0x06000000, TOP[6]),
        ...get(0), ...get(1), ...get(2), ...get(3), 0x10, write, ...get(3), END];
    const same = [0, ...get(1), END], kinds = [['i32', I32], ['i64', 0x7E], ['f32', 0x7D], ['f64', 0x7C]];
    const types = [[0x60, 4, I32, I32, I32, I32, 0], [0x60, 4, I32, I32, I32, I32, 1, I32], ...kinds.map(([, t]) => [0x60, 2, I32, t, 1, t])];
    const names = [['load_ptr', 2], ['store_ptr', 3], ...kinds.map(([k], i) => ['load_val_' + k, 4 + i]), ...kinds.map(([k], i) => ['store_val_' + k, 4 + i])];
    const code = [access(0), access(1), same, same, same, same];
    const module = new WebAssembly.Module(new Uint8Array([0, 0x61, 0x73, 0x6D, 1, 0, 0, 0,
        ...section(1, vec(types)), ...section(2, vec([[...str('m'), ...str('load'), 0, 0], [...str('m'), ...str('store'), 0, 0]])),
        ...section(3, vec([[1], [1], [2], [3], [4], [5]])), ...section(7, vec(names.map(([n, i]) => [...str(n), 0, i]))),
        ...section(10, vec(code.map((x) => [...leb(x.length), ...x])))]));
    return new WebAssembly.Instance(module, { m: {
        load: (id, bytes, offset, ptr) => check(id, bytes, offset, ptr, false),
        store: (id, bytes, offset, ptr) => check(id, bytes, offset, ptr, true),
    } }).exports;
}
async function open(bytes) {
    const wasm = await WebAssembly.compile(bytes), hook = hooks();
    return Core.open(null, null, { instantiateWasm: (imports, done) => {
        for (const { module, name } of WebAssembly.Module.imports(wasm)) {
            if (hook[name]) imports[module][name] = hook[name];
            else if (imports[module][name] === undefined) imports[module][name] = (id, v) => v;
        }
        WebAssembly.instantiate(wasm, imports).then((i) => done(i));
        return {};
    } });
}

// One console with a saved start for one person (from the title screen, without a session) and
// one for four people.
async function boot(bytes) {
    c = await open(bytes);
    const starts = [0, 0], none = [0, 0, 0, 0], next = offline(1);
    for (let i = 0; i < 2600; i++) c.frame(i < 1500 ? next() : none);
    starts[0] = c.save();
    c.start(15, 0, 1);
    for (let i = 0; i < 90; i++) c.frame(none);
    starts[1] = c.save();
    return starts;
}

// The state in which a Kirby gets the ability it has swallowed, as an index of the function table.
let state = 0;
const swallowed = () => { for (let i = 1; !state; i++) if (fn(i) === 'sub_0805C618') state = i; return state; };

const room = (s) => c.u16(KIRBY + s * 0x1A8 + 0x60);
const loaded = (s) => c.u16(LEVEL + s * 0x668 + 0x5F8);
const h8 = () => c.m.HEAPU8, h16 = () => c.m.HEAPU16, h32 = () => c.m.HEAPU32;
const s16 = (a) => c.u16(a) << 16 >> 16;

function story(late) {
    h32()[0x0203AD2C >> 2] = late ? 9999 : 300;
    if (!late) return;
    h16().fill(0xFFFF, 0x02028CA0 >> 1, 0x02028CA0 + 0x23E >> 1); // rooms visited, chests opened
    h8().fill(0xFF, 0x02038960, 0x02038970);                      // what was in them
    h32()[0x02038970 >> 2] = 0xFF;                                 // shards
    h32()[0x02038974 >> 2] = 0x3FFF;                               // spray paints
    h32()[0x02038978 >> 2] = 0x7FF;                                // music
    h32()[0x0203897C >> 2] = 0x3FF;                                // big chests
    h32().fill(1, 0x02028C10 >> 2, 0x02028C90 >> 2);               // mirrors and switches of the world
}

// Objects and doors of the loaded room, in tiles of 16 pixels.
function contents(s) {
    const L = LEVEL + s * 0x668, objects = [], out = [];
    let p = inRom(c.u32(L + 0x1E4)) ? c.u32(c.u32(L + 0x1E4)) : 0;
    for (let n = 0; n < 300 && inRom(p) && c.u8(p + 1); n++, p += c.u8(p + 1))
        objects.push({ p, x: s16(p + 6) >> 4, y: s16(p + 8) >> 4, type: c.u8(p) + ':' + c.u8(p + 12).toString(16) });
    p = c.u32(L + 0x1E0);
    for (let n = 0; n < 500 && inRom(p); n++) {
        const t = c.u8(p), len = c.u16(p + 4);
        if (t < 1 || t > 3 || !len) break;
        const d = { x: c.u8(p + 2), y: c.u8(p + 3) };
        if (t === 3 && !out.some((e) => Math.abs(e.x - d.x) < 3 && Math.abs(e.y - d.y) < 3)) out.push(d);
        p += len;
    }
    return { objects, doors: out, w: c.u16(L + 0xBC) >> 4, h: c.u16(L + 0xBE) >> 4 };
}
// The free tile next to a place: no collision attributes.
function free(s, map, x, y) {
    const t = TILES + 1950 * c.u8(LEVEL + s * 0x668 + 0x65E);
    x = Math.max(1, Math.min(map.w - 2, x)); y = Math.max(1, Math.min(map.h - 2, y));
    for (let d = 0; d < 6; d++) for (let j = -d; j <= d; j++) for (let i = -d; i <= d; i++) {
        if (Math.max(Math.abs(i), Math.abs(j)) !== d) continue;
        const u = x + i, v = y + j;
        if (u > 0 && v > 0 && u < map.w - 1 && v < map.h - 1 && !c.u32(ATTRIBUTES + 4 * c.u8(t + v * map.w + u))) return [u, v];
    }
    return [x, y];
}
function put(s, [x, y]) {
    const k = KIRBY + s * 0x1A8;
    h32()[k + 0x40 >> 2] = (x * 16 + 8) * 256;
    h32()[k + 0x44 >> 2] = (y * 16 + 8) * 256;
}

// Returns the objects that were never made, or null if the room cannot be entered.
function visit(starts, r, target, way) {
    const four = way & 1, people = four ? [0, 1, 2, 3] : [0], keys = [0, 0, 0, 0], made = new Set();
    frame = 0;
    hits = new Map();
    c.load(starts[four]);
    story(way & 4);
    const healthy = () => people.forEach((s) => { h8()[KIRBY + s * 0x1A8 + 0x100] = 6; h8()[KIRBY + s * 0x1A8 + 0x102] = 3; });
    let list = new Map(), switched = false;
    const step = (weak) => {
        healthy();
        for (const t of tasks(c)) {
            if (t.p < 0x02000000 || t.size < 0x88) continue;
            for (let i = 0; i < Math.min(t.size, 0x120); i += 4) { const o = list.get(c.u32(t.p + i)); if (o) made.add(o); }
            // Weak enemies: each one can be beaten in the time there is.
            const hp = s16(t.p + 0x80);
            if (weak && c.u8(t.p) === 1 && hp > 1) h16()[t.p + 0x80 >> 1] = 1;
        }
        frame++;
        c.frame(keys, 0, frame % 16 ? 1 : 0);
    };
    on = true;
    const left = new Set(people);
    for (let i = 0; i < 900 && (left.size || people.some((s) => room(s) !== r || loaded(s) !== r)); i++) {
        for (const s of left) if (c.m._NodeWarp(s, ...target)) left.delete(s);
        step(false);
    }
    if (people.some((s) => room(s) !== r)) { on = false; return null; }
    for (let i = 0; i < 40; i++) step(false);
    if (people.some((s) => room(s) !== r)) { on = false; return null; }
    if (way & 2) { // through that state, so that the game sets up all that belongs to it
        people.forEach((s) => {
            const k = KIRBY + s * 0x1A8;
            h8()[k + 0xDD] = 1 + (r * 5 + way + s * 7) % 26;
            h32()[k + 0x0C >> 2] |= 0x420; // no dimmed picture
            h16()[k + 0xD6 >> 1] = 0;
            h32()[k + 0x78 >> 2] = swallowed();
        });
        for (let i = 0; i < 70; i++) step(false);
    }
    const map = contents(0);
    homeAt = c.save(homeAt);
    const again = () => { on = false; c.load(homeAt); on = true; if (switched) switches(); };
    list = new Map(map.objects.map((o) => [o.p, o]));

    // A stay at one place per person. If somebody has left the room, everybody starts again.
    const stay = (places, frames, play) => {
        if (people.some((s) => room(s) !== r || loaded(s) !== r)) again();
        const at = people.map((s) => free(s, map, places[s % places.length].x, places[s % places.length].y));
        for (let i = 0; i < frames; i++) {
            if (i < 3) people.forEach((s, j) => { if (room(s) === r) put(s, at[j]); });
            people.forEach((s) => { keys[s] = play(i, s, places[s % places.length]); });
            step(way & 2 && i > frames / 2);
        }
    };
    const switches = () => { switched = true; const a = SLOTS + 0x40 * c.u8(LEVEL + 0x65E) >> 2; for (let i = 0; i < 16; i++) h32()[a + i] = 1; };
    // Towards the object: inhale or attack, let go, jump with an attack, crouch, run.
    const fight = (i, s, p) => {
        const to = p.side < 0 ? RIGHT : LEFT, f = i + s * 5;
        if (i < 4) return to;
        if (f < 18) return to | B;
        if (f < 24) return i & 2 ? B : 0;
        if (f < 32) return A | to;
        if (f < 38) return (i & 2 ? B : 0) | to;
        return f < 41 ? DOWN | A : to | (i & 4 ? B : A);
    };
    const near = (o, side) => ({ x: o.x + side * 2, y: o.y, side });
    const sweep = (frames) => {
        // Objects close to each other share a visit.
        const todo = [];
        for (const o of map.objects) if (!todo.some((q) => Math.abs(q.x - o.x) < 4 && Math.abs(q.y - o.y) < 3)) todo.push(o);
        const places = todo.map((o, i) => near(o, i + (way >> 1) & 1 ? 1 : -1));
        for (let i = 0; i < 9; i++) places.push({ x: 8 + (map.w - 16) * (i % 3) / 2 | 0, y: 5 + (map.h - 10) * (i / 3 | 0) / 2 | 0, side: i & 1 ? 1 : -1 });
        for (let i = 0; i < places.length && frame < LIMIT; i += people.length) stay(places.slice(i, i + people.length), frames, fight);
    };
    sweep(44);
    // At the top edge: fly against it, then attack. The original also looks for tiles above the room.
    for (const x of [3, map.w >> 1, map.w - 4]) stay(people.map((s) => ({ x: x + s, y: 1 })), 60, (i) => i < 30 ? (i % 6 < 3 ? A : 0) | UP : i % 10 < 5 ? B | UP : 0);
    if (way & 4) { // what the switches of the room do
        if (people.some((s) => room(s) !== r)) again();
        switches();
        sweep(24);
    }
    // The original makes an object once per visit, so look again for those that are missing.
    for (const o of map.objects) if (!made.has(o) && frame < 2 * LIMIT) { again(); stay([near(o, -1)], 16, () => 0); }
    for (const d of map.doors) {
        if (frame > 3 * LIMIT) break;
        again();
        for (const side of [-1, 1]) stay([near(d, side)], 14, (i) => i > 5 ? side < 0 ? RIGHT : LEFT : 0);
        stay([d], 60, (i) => i > 4 && i % 8 < 4 ? UP : 0);
    }
    on = false;
    return map.objects.filter((o) => !made.has(o));
}
let homeAt = 0;

// What the people are doing, for a visit that ends the program.
const people = () => [0, 1, 2, 3].map((s) => { const k = KIRBY + s * 0x1A8; return `room ${room(s)} at ${c.u32(k + 0x40) >> 12},${c.u32(k + 0x44) >> 12} ability ${c.u8(k + 0x103)} state ${c.u16(k + 0xD4)}`; }).join('; ');
function guarded(...a) {
    try { return visit(...a); } catch (e) {
        const at = [...e.stack.matchAll(/at (?:\S+\.)?(\w+) \(wasm/g)].map((m) => m[1]);
        return { error: `${e.message} in ${at.slice(0, 6).join(' < ')}, frame ${frame}: ${people()}` };
    }
}

async function part() { // a process that gets one visit after the other
    const bytes = fs.readFileSync(WASM);
    if (hash(bytes) !== process.env.ROOMS_BUILD) { process.send({ error: 'the build changed during the test' }); return; }
    const starts = await boot(bytes);
    process.on('message', ([r, target, way]) => {
        const missing = guarded(starts, r, target, way);
        if (missing && missing.error) { fs.writeSync(1, missing.error); process.exit(1); }
        process.send({ hits: [...hits.values()], entered: !!missing, frames: frame, missing: missing && missing.map((o) => o.p + ' ' + o.type) });
    });
    process.send({});
}

async function lists() {
    const core = await Core.open(), targets = new Map(), rest = [];
    for (const d of doors(core)) if (!targets.has(d[0])) targets.set(d[0], d);
    const reachable = [...targets.values()];
    for (let r = 0; r < ROOMS; r++) if (!targets.has(r) && inRom(core.u32(LEVELS + 4 * r))) rest.push([r, 4, 4]);
    return { reachable, rest };
}

async function all(first, last) {
    const bytes = fs.readFileSync(WASM), env = { ...process.env, ROOMS_BUILD: hash(bytes) }, began = Date.now();
    const { reachable, rest } = await lists();
    const jobs = [], found = new Map(), closed = new Map(), missing = new Map(), stuck = [], ended = new Set();
    for (const [group, list] of [['reachable', reachable], ['unreachable', rest]]) for (const target of list)
        if (target[0] >= first && target[0] <= last) for (let w = 0; w < WAYS; w++) jobs.push({ room: target[0], target, way: w, group });
    let next = 0, frames = 0, broken = '';
    const run = () => new Promise((done) => {
        if (next >= jobs.length || broken) return done();
        const p = fork(__filename, ['part'], { env, stdio: ['ignore', 'pipe', 'pipe', 'ipc'], execArgv: ['--stack-trace-limit=20'] });
        let job = null, text = '';
        const give = () => { while (jobs[next] && jobs[next].group === 'unreachable' && ended.has(jobs[next].room)) next++;
            job = broken ? null : jobs[next++]; if (job) p.send([job.room, job.target, job.way]); else p.kill(); };
        p.stdout.on('data', (d) => { text = (text + d).slice(-2000); });
        p.stderr.on('data', (d) => { text = (text + d).slice(-2000); });
        p.on('message', (m) => {
            if (m.error) broken = m.error;
            if (job && m.hits) {
                frames += m.frames;
                for (const h of m.hits) {
                    const k = h.text.replace(/ of .*? in (\w+).*/, ' $1');
                    if (!found.has(k)) found.set(k, { ...h, job, ids: new Set(), rooms: new Set(), ways: new Set(), groups: new Set() });
                    const f = found.get(k);
                    f.ids.add(h.id); f.rooms.add(job.room); f.ways.add(job.way); f.groups.add(job.group);
                }
                if (!m.entered) closed.set(job.room, (closed.get(job.room) || 0) + 1);
                else {
                    const old = missing.get(job.room);
                    missing.set(job.room, old ? old.filter((x) => m.missing.includes(x)) : m.missing);
                }
            }
            give();
        });
        p.on('exit', () => {
            if (job) ended.add(job.room);
            if (job) stuck.push({ job, text: text.trim().split('\n').slice(-6).join('\n    ') });
            else if (next < jobs.length && !broken) broken = 'a part did not start: ' + text;
            run().then(done);
        });
    });
    await Promise.all(Array.from({ length: PARTS }, run));
    for (const group of ['reachable', 'unreachable']) {
        const list = [...found.values()].filter((f) => f.groups.has('reachable') === (group === 'reachable'));
        const rooms = new Set(jobs.filter((j) => j.group === group).map((j) => j.room));
        console.log(`${group}: ${rooms.size} rooms, ${list.length} functions leave the memory`);
        for (const f of list.sort((a, b) => b.rooms.size - a.rooms.size))
            console.log(`  room ${f.job.room} way ${f.job.way} (${wayName(f.job.way)}) frame ${f.frame}: ${f.text}\n    ${f.ids.size} places in this function, in ${f.rooms.size} rooms (${[...f.rooms].slice(0, 12).join(' ')}), ways ${[...f.ways].sort().join('')}`);
        for (const s of stuck.filter((x) => x.job.group === group)) console.log(`  room ${s.job.room} way ${s.job.way} (${wayName(s.job.way)}) ended the program:\n    ${s.text}`);
        const no = [...rooms].filter((r) => closed.get(r) === WAYS), some = [...rooms].filter((r) => closed.get(r) && closed.get(r) < WAYS);
        if (no.length) console.log('  not entered:', no.join(' '));
        if (some.length) console.log('  not entered in some ways:', some.join(' '));
        const never = [...rooms].filter((r) => (missing.get(r) || []).length);
        if (never.length) console.log('  objects never made:', never.map((r) => r + ' (' + missing.get(r).map((x) => x.split(' ')[1]).join(' ') + ')').join(', '));
    }
    const bad = found.size + stuck.length || broken;
    console.log(bad ? 'FAIL' : 'ok', broken || `build ${env.ROOMS_BUILD}, ${jobs.length} visits, ${frames} frames, ${found.size} functions leave the memory, ${stuck.length} programs ended, ${Math.round((Date.now() - began) / 1000)} s`);
    process.exit(bad ? 1 : 0);
}

async function one(r, way) {
    const { reachable, rest } = await lists(), target = [...reachable, ...rest].find((d) => d[0] === r);
    const missing = guarded(await boot(fs.readFileSync(WASM)), r, target, way);
    if (missing && missing.error) console.log('  ended:', missing.error);
    for (const h of hits.values()) console.log('  frame', h.frame, 'x' + h.n, h.text);
    console.log(hits.size || !missing || missing.error ? 'FAIL' : 'ok', 'room', r, 'way', way, '(' + wayName(way) + ')', frame, 'frames,', hits.size, 'places outside memory,',
        !missing ? 'not entered' : missing.error ? 'program ended' : 'objects never made: ' + (missing.map((o) => `${o.type} at ${o.x},${o.y}`).join(' ') || 'none'));
    process.exit(hits.size || !missing || missing.error ? 1 : 0);
}

Error.stackTraceLimit = 20;
const [mode, ...rest] = process.argv.slice(2);
if (mode === 'part') part();
else if (mode === 'one') one(+rest[0], +(rest[1] || 0));
else all(+(mode || 0), +(rest[0] || mode || ROOMS));
