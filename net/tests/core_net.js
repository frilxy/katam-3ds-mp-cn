// The real game online: up to four game cores (build/core), each joined to the real client, session
// and rollback code (build/net/core_net.js), over bad links on simulated time.
//   node core_net.js                    every case, two tables, exit code 1 if anything is wrong
//   node core_net.js <part of a name>   only the cases with that in their name
//   PLAY=300 JOBS=2 SEED=7 ...          seconds of play per case, processes at a time, other buttons and links
// Every frame of every console must end up equal to a run of the same buttons without any network.
// The calls to the game come in the order of ctr/source/net_real.c.
'use strict';
const path = require('path'), cp = require('child_process'), dgram = require('dgram');
const { Core, doors, player, tasks, fn, ROOT } = require('../../port/core/tests/core.js');
const createNet = require(path.join(process.env.KATAM_NET_BUILD || path.join(__dirname, '../../build/net'), 'core_net.js'));
const SECONDS = +process.env.PLAY || 90, JOBS = Math.min(4, +process.env.JOBS || 3), RUN_SEED = +process.env.SEED || 1;
const TICK = 1000 / 59.7275, MARK = 0x300; // MARK: L+R, which the game itself does not use here, ask for the next door
const WORDS = 14; // of a hash: the total, then 12 parts
const [STATE, SLOT, PRESENT, CAN_START, FRAME, CONFIRMED, PACE, ROLLBACKS, REPLAYED, DEEPEST, , CHECKSUMS, BAD, FLUSHED, DESYNC] = Array(15).keys();
const PLAYING = 6, ADVANCED = 1, STALLED = 2, TR_CPU = 1, INPUT = 12;
const X = 0x40, Y = 0x44, FLAGS = 8, ROOM = 0x60, OBJ_HP = 0x80, TYPE = 0x82, HP = 0x100;
const ENEMIES_END = 0x5E, BOSSES = [0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x4B, 0x4E, 0x4F, 0x50, 0x51, 0x52], LAST_FORM = 0x51;
const kirby = (i) => 0x02020EE0 + i * 0x1A8, s8 = (v) => v << 24 >> 24;

// --- Cases ------------------------------------------------------------------
// ms: one way from player to player, half of it on each side of the server. Every hop also varies by
// +-10 ms and has stragglers of up to 40 ms. loss: from player to player.
const CASES = [];
for (const players of [2, 3, 4]) for (const ms of [50, 100, 150, 200]) CASES.push({ name: `${players} players, ${ms} ms`, players, ms, plan: 'together' });
CASES.push(
    { name: 'one bad link', players: 4, ms: 60, plan: 'together', bad: { who: 2, ms: 90, jitter: 60, loss: 0.08 } },
    { name: 'different rooms', players: 4, ms: 100, plan: 'apart' },
    { name: 'doors all the time', players: 4, ms: 100, plan: 'doors' },
    { name: 'bosses', players: 4, ms: 100, plan: 'bosses' },
    { name: 'last fights', players: 4, ms: 100, plan: 'last' },
    { name: 'last fights, 3 players', players: 3, ms: 150, plan: 'last' },
    { name: 'leave in last fights', players: 4, ms: 100, plan: 'last', faults: [{ who: 1, kind: 'bye', after: 2500 }, { who: 3, kind: 'silent', after: 4500 }] },
    { name: 'deaths', players: 4, ms: 100, plan: 'deaths' },
    { name: 'with picture', players: 2, ms: 100, plan: 'together', draw: true },
    { name: 'leave in a door', players: 4, ms: 100, plan: 'doors', faults: [{ who: 3, kind: 'bye', after: 900, when: 'door' }, { who: 0, kind: 'silent', after: 2400, when: 'door' }] },
    { name: 'leave in a boss fight', players: 4, ms: 150, plan: 'bosses', faults: [{ who: 1, kind: 'silent', after: 700 }, { who: 2, kind: 'bye', after: 2300 }] },
    { name: 'leave while dying', players: 4, ms: 100, plan: 'deaths', faults: [{ who: 1, kind: 'bye', after: 400, when: 'dead' }, { who: 2, kind: 'silent', after: 1200, when: 'dead' }] },
    { name: 'leave in the menu', players: 3, ms: 100, plan: 'together', pause: 1, faults: [{ who: 1, kind: 'bye', after: 600, when: 'menu' }] },
    { name: 'all but one leave', players: 4, ms: 100, plan: 'together', faults: [{ who: 0, kind: 'bye', after: 1000 }, { who: 1, kind: 'bye', after: 1003 }, { who: 3, kind: 'silent', after: 1500 }] },
    { name: 'frozen for 3 s', players: 4, ms: 100, plan: 'together', faults: [{ who: 2, kind: 'freeze', ms: 3000, after: 1500 }] },
    { name: 'real server', players: 4, ms: 100, plan: 'together', real: true, seconds: 30 },
    // Always these buttons and links: near frame 4948 a player in room 918 holds the camera limits with an
    // ability while a menu closes. The flag for that was once lost on that player's own console.
    { name: 'ability in room 918', players: 4, ms: 100, plan: 'last', fixed: [9, 16], seconds: 90 },
    { name: 'planted desync', players: 3, ms: 100, plan: 'together', plant: { who: 1, frame: 1500 }, seconds: 40 });
// A console that stands still for 0.2 s now and then, far away enough to work at the rollback limit.
for (const ms of [100, 180]) CASES.push({ name: `stops of 0.2 s, ${ms} ms`, players: 2, ms, plan: 'together',
    faults: [1121, 1161, 1201, 1361, 1391, 1451, 1521].map((after) => ({ who: 0, kind: 'freeze', ms: 200, after })).concat([1137, 2000, 2010].map((after) => ({ who: 1, kind: 'freeze', ms: 200, after }))) });

// Consoles that can go back less far than the others; 408: up to 8 frames, but the others hear of 4. Equal ones with the same buttons and links beside them.
for (const [ms, limits] of [[6, 0], [6, [0, 4]], [50, 0], [50, [0, 4]], [75, 0], [75, [0, 4]], [75, [0, 2]], [100, [0, 4]], [6, [0, 408]], [75, [0, 408]], [100, [408, 408]]])
    CASES.push({ name: `${ms} ms, ${limits ? (limits[0] || 12) + ' and ' + limits[1] : 'equal'}`, players: 2, ms, plan: 'together', limits, fixed: [30, 5] });
CASES.push({ name: '75 ms, 12 12 12 4', players: 4, ms: 75, plan: 'doors', limits: [0, 0, 0, 4] },
    { name: '75 ms, 12 12 408 408, boss', players: 4, ms: 75, plan: 'bosses', limits: [0, 0, 408, 408] },
    { name: '25 ms, 12 12 4 4, boss', players: 4, ms: 25, plan: 'bosses', limits: [0, 0, 4, 4] },
    { name: '50 ms, 4 leads, leaves', players: 3, ms: 50, plan: 'together', limits: [4], faults: [{ who: 0, kind: 'silent', after: 1500 }] });

// --- What happens in the game ------------------------------------------------
// Places and pokes are functions of the frame and the state only, so every console does the same in
// every replay. The door itself hangs on a button, so the others learn of it as late as of any button.
function rooms(c) {
    const LISTS = 0x08d637ac, PROPS = 0x089331ac, inRom = (a) => a >= 0x08000000 && a < 0x09000000, live = [], boss = [];
    for (const d of doors(c)) {
        const at = c.u16(PROPS + d[0] * 0x28 + 0x20), a = at < 287 ? c.u32(LISTS + at * 4) >>> 0 : 0;
        let enemies = 0, big = false;
        if (!inRom(a)) continue;
        for (let o = c.u32(a) >>> 0, n = 0; inRom(o) && n < 200 && c.u8(o + 1); n++, o += c.u8(o + 1)) {
            enemies += c.u8(o + 12) < 0x38;
            big = big || BOSSES.includes(c.u8(o + 12));
        }
        if (big) boss.push(d); else if (enemies > 2) live.push([...d, enemies]);
    }
    const last = []; // Dark Meta Knight and Dark Mind; no door leads there
    for (let q = 909; q <= 919; q++) {
        const a = c.u32(LISTS + c.u16(PROPS + q * 0x28 + 0x20) * 4) >>> 0, o = inRom(a) ? c.u32(a) >>> 0 : 0;
        if (inRom(o) && BOSSES.includes(c.u8(o + 12))) last.push([q, c.u16(o + 6) >> 4, c.u16(o + 8) >> 4]);
    }
    return { live, boss, last, crowded: [...live].sort((a, b) => b[3] - a[3]).slice(0, 12) };
}
class Script {
    constructor(k, seed, frames, c) {
        const { live, boss, crowded, last } = rooms(c);
        this.k = k; this.list = k.plan === 'bosses' ? boss : k.plan === 'deaths' ? crowded : k.plan === 'last' ? last : live; this.seed = seed;
        this.every = { together: 900, apart: 900, doors: 200, bosses: 1500, last: 700, deaths: 900 }[k.plan];
        this.keys = [0, 1, 2, 3].map((s) => {
            const next = player(seed * 16 + s + 1), out = new Uint16Array(frames + 1);
            for (let f = 0; f <= frames; f++) {
                const t = (f + this.shift(s)) % this.every;
                out[f] = next() | (f > 60 && t < 240 && t % 30 < 6 ? MARK : 0);
                if (k.pause === s && f >= 600 && f < 1500) out[f] = f % 100 < 4 ? 8 : 0;
            }
            return out;
        });
    }
    shift(s) { return this.k.plan === 'doors' ? s * 57 : 0; }
    place(s, f) {
        const n = Math.floor((f + this.shift(s)) / this.every), own = ['apart', 'doors'].includes(this.k.plan) ? s * 37 : 0;
        if (this.k.plan === 'last') return this.list[n % this.list.length]; // one after the other
        return this.list[(Math.imul(n + own + this.seed * 101, 2654435761) >>> 8) % this.list.length];
    }
    run(c, f, keys, cpu, flags, note) {
        for (let i = 0; i < 4; i++) if ((keys[i] & MARK) === MARK) {
            const d = this.place(i, f);
            if (c.u16(kirby(i) + ROOM) !== d[0] && c.m._NodeWarp(i, d[0], d[1], d[2]) && note) note('door', i);
        }
        const plan = this.k.plan;
        for (let i = 0; i < 4; i++) {
            const hp = s8(c.u8(kirby(i) + HP));
            if (plan === 'deaths' ? hp > 1 && f % 120 === i * 20 : hp > 0 && hp < 3 && i !== 3) c.m.HEAPU8[kirby(i) + HP] = plan === 'deaths' ? 1 : 6;
        }
        if (plan === 'bosses' && f % this.every === 1000)
            for (const o of objects(c)) if (BOSSES.includes(o.type) && c.u16(o.p + OBJ_HP) > 8 && c.u16(o.p + OBJ_HP) < 0x8000) c.m.HEAPU16[o.p + OBJ_HP >> 1] = 8;
        if (plan === 'last') for (const o of objects(c)) if (BOSSES.includes(o.type)) {
            const hp = c.u16(o.p + OBJ_HP), i = f / 60 % 4;
            if (o.type !== LAST_FORM && f % this.every > 300 && f % 10 === 0 && hp > 1 && hp < 0x8000) c.m.HEAPU16[o.p + OBJ_HP >> 1] = 1;
            if (Number.isInteger(i) && c.u16(kirby(i) + ROOM) === c.u16(o.p + ROOM)) for (const at of [X, Y]) c.m.HEAPU32[kirby(i) + at >> 2] = c.u32(o.p + at); // so that somebody hits it
        }
        c.frame(keys.map((v) => v & ~MARK), cpu, flags);
    }
}
let mains;
function objects(c) {
    mains = mains || new Set(Array.from({ length: 5000 }, (_, i) => i).filter((i) => ['ObjectMain', 'sub_0810B1F4'].includes(fn(i)))); // the second: Dark Mind
    const out = [];
    for (let t = c.u32(0x03002560), n = 0; t !== 0x03000000 && n < 200; t = 0x03000000 + c.u16(t + 4), n++) {
        if (!mains.has(c.u32(t + 8))) continue;
        const off = c.u16(t + 6), p = c.u16(t + 18) & 0x10 ? 0x02000000 + off * 4 : 0x03000000 + off;
        out.push({ p, type: c.u8(p + TYPE) });
    }
    return out;
}

// --- What a player sees -------------------------------------------------------
// Positions in whole pixels, as drawn. After a correction the same frame is looked at again: what moved
// between the two is a jump that no motion of the game explains.
function look(c, me) {
    const at = (p) => ({ room: c.u16(p + ROOM), x: c.u32(p + X) >> 8, y: c.u32(p + Y) >> 8, seen: !(c.u32(p + FLAGS) & 0x400) });
    const cam = 0x02023530 + me * 0x668 + 0xC, s = { x: c.u32(cam) >> 8, y: c.u32(cam + 4) >> 8, kirbys: [0, 1, 2, 3].map((i) => at(kirby(i))), others: new Map() };
    for (const o of objects(c)) if (o.type < ENEMIES_END) s.others.set(o.p * 256 + o.type, at(o.p));
    return s;
}
function compareLooks(a, b, me, out) {
    const room = b.kirbys[me].room;
    if (a.kirbys[me].room !== room) return;
    out.looks++;
    // The wide view: 400x240 around the middle of the original's 240x160.
    const inView = (o) => o && o.seen && o.room === room && o.x >= b.x - 80 && o.x < b.x + 320 && o.y >= b.y - 40 && o.y < b.y + 200;
    const pair = (p, q, kind) => {
        const v = inView(p), w = inView(q);
        if (!v && !w) return;
        if (kind === 'enemy') out.enemies++;
        if (!p || !q || p.room !== q.room || p.seen !== q.seen) { out[kind + 'Pops']++; return; }
        const d = Math.hypot(p.x - q.x, p.y - q.y);
        if (d >= 1) out[kind].push(d);
    };
    b.kirbys.forEach((q, i) => pair(a.kirbys[i], q, i === me ? 'own' : 'kirby'));
    for (const id of new Set([...a.others.keys(), ...b.others.keys()])) pair(a.others.get(id), b.others.get(id), 'enemy');
}

// --- One case -----------------------------------------------------------------
function random(seed) { let a = seed * 0x9E3779B1 >>> 0; return () => { a = a + 0x6D2B79F5 >>> 0; let t = Math.imul(a ^ a >>> 15, 1 | a); t = t + Math.imul(t ^ t >>> 7, 61 | t) ^ t; return ((t ^ t >>> 14) >>> 0) / 4294967296; }; }

async function runCase(k, number) {
    let SEED = RUN_SEED;
    if (k.fixed) [SEED, number] = k.fixed;
    const frames = Math.round((k.seconds || SECONDS) * 60), rnd = random(SEED * 1000 + number), real = k.real ? await realServer() : null;
    const net = await createNet(), io = net._net_io(), save = new Uint8Array(32768).fill(0xFF), problems = [];
    const problem = (s) => { if (problems.length < 5) problems.push(s); };
    let T = 0, script, seed = 0, mask = 0;
    const cpuFrom = [Infinity, Infinity, Infinity, Infinity], relayBox = [];
    const cl = [];
    const now = () => Math.floor(T) >>> 0;
    const hop = (who) => { // when a packet between this player and the server arrives, or -1
        const bad = k.bad && k.bad.who === who ? k.bad : null, loss = bad ? bad.loss : 1 - Math.sqrt(0.98);
        if (rnd() < loss) return -1;
        let d = (bad ? bad.ms : k.ms / 2) + (rnd() - 0.5) * (bad ? bad.jitter : 20);
        if (rnd() < 0.005) d += rnd() * 40;
        return T + Math.max(0.1, d);
    };
    const put = (box, at, from, data) => { let i = box.length; while (i && box[i - 1].at > at) i--; box.splice(i, 0, { at, from, data }); };
    const bytes = (p, n) => net.HEAPU8.slice(p, p + n);

    net.host = {
        save(who, slot) {
            const g = cl[who];
            g.core.save(g.ring[slot]);
            g.slotFrame[slot] = g.live;
            if (g.live % 60 === 0) g.slotHash[slot] = g.hash(); // of the live state, at once
        },
        load(who, slot) { const g = cl[who]; g.core.load(g.ring[slot]); g.live = g.slotFrame[slot]; },
        advance(who, keys, cpu, replay, last) {
            const g = cl[who], at = net._net_get(who, FRAME);
            if (!replay) {
                g.advanced++;
                if (keys[g.slot] !== g.key || !g.sent) g.delayed++;
            }
            const show = k.draw && (!replay || (last && g.live + 1 === at));
            script.run(g.core, g.live, keys, cpu, show ? 0 : 1, (what, i) => { if (i === g.slot && !replay) g.door = g.live; });
            if (k.plant && k.plant.who === who && g.live >= k.plant.frame && g.live < k.plant.frame + 120) g.core.m.HEAPU32[kirby(0) + X >> 2] += 256;
            g.live++;
            g.log.set(g.hash(), g.live * WORDS);
            if (replay && g.live === at && g.shown) { const s = look(g.core, g.slot); compareLooks(g.shown, s, g.slot, g.see); g.shown = s; }
        },
        checksum(who, slot, out) { const h = cl[who].slotHash[slot]; net.HEAPU32[out >> 2] = h[0]; net.HEAPU32[(out >> 2) + 1] = h[1]; },
        start(who, p, len, sd, slot, m) {
            const g = cl[who];
            if (slot !== who) problem('slots are out of order');
            if (Buffer.compare(bytes(p, len), save)) problem(`player ${who + 1} got another save`);
            if (g.started) problem('started twice');
            Object.assign(g, { started: true, slot, live: 0 });
            seed = sd; mask = m;
            g.core.start(m, slot, sd);
            script = script || new Script(k, SEED * 100 + number, frames, g.core);
            g.ring = Array.from({ length: net._net_slots(who) || 14 }, () => g.core.save());
            g.log.set(g.hash(), 0);
            return 0;
        },
        send(who, p, n) {
            const data = bytes(p, n);
            if (data[5] === INPUT) cl[who].sent = true;
            const at = hop(who);
            if (at >= 0) put(real ? cl[who].out : relayBox, at, who, data);
        },
        relaySend(to, p, n) { const at = hop(to); if (at >= 0) put(cl[to].box, at, -1, bytes(p, n)); },
        trace(who, type, frame, slot) {
            if (type !== TR_CPU) return;
            if (cpuFrom[slot] !== Infinity && cpuFrom[slot] !== frame) problem(`slot ${slot + 1} is CPU from ${cpuFrom[slot]} and from ${frame}`);
            cpuFrom[slot] = frame;
        },
    };
    for (let i = 0; i < k.players; i++) {
        const core = await Core.open(save), g = {
            core, box: [], out: [], alive: true, next: i * 300 + rnd() * TICK, // apart, so that player and slot are the same
             period: TICK * (1 + (i - 1.5) * 4e-5), // clocks differ a little
            slotFrame: [], slotHash: [], log: new Uint32Array((frames + 2) * WORDS), live: 0, door: -1e9,
            ticks: 0, advanced: 0, delayed: 0, stalls: 0, stallRun: 0, longest: 0, confirmed: 0,
            see: { own: [], kirby: [], enemy: [], ownPops: 0, kirbyPops: 0, enemyPops: 0, looks: 0, enemies: 0 },
            hash() { core.hp = core.hp || core.m._malloc(4 * WORDS); core.m._NodeHash(core.hp); return core.m.HEAPU32.slice(core.hp >> 2, (core.hp >> 2) + WORDS); },
        };
        cl.push(g);
        if (real) { g.socket = await real.connect((data) => { const at = hop(i); if (at >= 0) put(g.box, at, -1, data); }); }
    }
    const t0 = performance.now();
    if (!real) net._relay_begin(SEED * 7 + number);
    if (real) T = performance.now() - t0;

    const faultDue = (g, i) => (k.faults || []).find((x) => {
        if (x.who !== i || x.done || g.live < x.after) return false;
        const c = g.core;
        if (g.live > frames * 0.8) x.missed = true;
        return !x.when || x.missed || (x.when === 'door' && g.live - g.door >= 3 && g.live - g.door < 20)
            || (x.when === 'dead' && s8(c.u8(kirby(g.slot) + HP)) <= 0) || (x.when === 'menu' && tasks(c).some((t) => fn(t.main) === 'PauseMenuMain'));
    });
    const tick = (g, i) => {
        if (!g.joined && cl.slice(0, i).some((x, j) => net._net_get(j, SLOT) < 0)) { g.next += g.period; return; }
        if (!g.joined) { g.joined = true; if (net._net_join(i, 1000 + i * 17 + number, now(), (k.limits || [])[i] || 0)) problem('join failed'); }
        const was = net._net_get(i, STATE) === PLAYING;
        for (let n = 0; n < 64 && g.box.length && g.box[0].at <= T; n++) {
            const { data } = g.box.shift();
            net.HEAPU8.set(data, io);
            net._net_recv(i, data.length, now());
            if (!was && g.started) break; // the game begins before anything more is read
        }
        net._net_update(i, now());
        g.next += g.period;
        if (g.leaving) { if (net._net_get(i, FLUSHED)) g.alive = false; return; }
        const state = net._net_get(i, STATE);
        if (state > PLAYING) { problem(`player ${i + 1} lost the session, state ${state}, frame ${g.live}`); g.alive = false; return; }
        if (state !== PLAYING) {
            let p = net._net_get(i, PRESENT), n = 0;
            for (; p; p &= p - 1) n++;
            if (net._net_get(i, CAN_START) && n === k.players) { net.HEAPU8.set(save, io); net._net_begin(i, save.length, now()); }
            return;
        }
        const fault = faultDue(g, i);
        if (fault) {
            fault.done = true; fault.frame = g.live;
            if (fault.kind === 'silent') { g.alive = false; g.gone = true; return; }
            if (fault.kind === 'bye') { net._net_leave(i, now()); g.leaving = g.gone = true; return; }
            g.next += fault.ms;
            return;
        }
        const f = net._net_get(i, FRAME), hold = f >= frames;
        g.key = hold ? 0 : script.keys[g.slot][f];
        g.sent = false;
        const r = net._net_frame(i, now(), g.key, hold ? 1 : 0);
        g.confirmed = net._net_get(i, CONFIRMED);
        if (hold) return;
        if (g.live === 0 && r !== ADVANCED) return;
        if (g.begun === undefined) g.begun = T;
        g.ended = T;
        g.ticks++;
        if (r === STALLED) { g.stalls++; g.longest = Math.max(g.longest, ++g.stallRun); } else g.stallRun = 0;
        if (r === ADVANCED) g.shown = look(g.core, g.slot);
        // As in ctr/source/pacing.h.
        g.next += g.period * Math.max(-1700, Math.min(20000, net._net_get(i, PACE))) / 1e6;
    };

    const limit = frames * TICK * 3 + 30000;
    for (let relayNext = 0; ;) {
        const alive = cl.filter((g) => g.alive && !g.gone);
        if (!alive.length) { problem('nobody is left'); break; }
        if (alive.every((g) => g.started && g.confirmed >= frames)) break;
        if (T > limit) { problem('did not finish: frames ' + cl.map((g) => g.live)); break; }
        let who = -1, t = real ? Infinity : relayNext;
        cl.forEach((g, i) => { if (g.alive && g.next < t) { t = g.next; who = i; } });
        if (real) {
            T = performance.now() - t0;
            cl.forEach((g) => { while (g.out.length && g.out[0].at <= T) g.socket.send(g.out.shift().data); });
            if (t > T) { await new Promise((r) => setImmediate(r)); continue; }
            tick(cl[who], who);
        } else if (relayBox.length && relayBox[0].at <= t) {
            const p = relayBox.shift();
            T = p.at;
            net.HEAPU8.set(p.data, io);
            net._relay_in(p.from, p.data.length, now());
        } else {
            T = t;
            if (who >= 0) tick(cl[who], who);
            else { net._relay_tick(now()); relayNext += 5; }
        }
    }

    // --- The same buttons without a network
    const ref = await Core.open(save), seen = { rooms: new Set(), last: new Set(), doors: 0, deaths: 0, boss: 0 }, dead = [0, 0, 0, 0], still = { at: '', since: 0, longest: 0 };
    ref.start(mask, 0, seed);
    const end = Math.max(...cl.map((g) => g.confirmed)), names = Array.from({ length: 12 }, (_, i) => ref.m.UTF8ToString(ref.m._NodeHashRegionName(i)));
    const hp = ref.m._malloc(4 * WORDS), found = cl.map(() => 0);
    for (let f = 0; f <= Math.min(end, frames); f++) {
        if (ref.m._KatamSessionOver()) { seen.over = f; break; } // the game has been won
        ref.m._NodeHash(hp);
        const h = ref.m.HEAPU32.subarray(hp >> 2, (hp >> 2) + WORDS);
        cl.forEach((g, i) => {
            if (found[i] || f > g.confirmed || (g.gone && f > cpuFrom[g.slot])) return;
            const mine = g.log.subarray(f * WORDS, (f + 1) * WORDS);
            if (mine[0] === h[0] && mine[1] === h[1]) return;
            found[i] = f;
            problem(`DESYNC: player ${i + 1} at frame ${f}: ${names.filter((_, j) => mine[j + 2] !== h[j + 2]).join(' ')}`);
        });
        const cpu = cpuFrom.reduce((m, at, s) => m | (f >= at || !(mask >> s & 1) ? 1 << s : 0), 0);
        script.run(ref, f, [0, 1, 2, 3].map((s) => (cpu >> s & 1 || f >= frames ? 0 : script.keys[s][f])), cpu, 1, () => seen.doors++);
        for (let i = 0; i < 4; i++) {
            const d = s8(ref.u8(kirby(i) + HP)) <= 0;
            if (d && !dead[i]) seen.deaths++;
            dead[i] = d;
            seen.rooms.add(ref.u16(kirby(i) + ROOM));
            if (ref.u16(kirby(i) + ROOM) >= 909 && ref.u16(kirby(i) + ROOM) <= 919) seen.last.add(ref.u16(kirby(i) + ROOM));
        }
        const at = [0, 1, 2, 3].map((i) => ref.u32(kirby(i) + X) + ',' + ref.u32(kirby(i) + Y)).join();
        if (at !== still.at || f === frames) { still.longest = Math.max(still.longest, f - still.since); still.at = at; still.since = f; } // the ending, which nothing follows, does not count
        if (f % 60 === 0 && objects(ref).some((o) => BOSSES.includes(o.type))) seen.boss++;
    }
    // People press buttons all the time, so somebody moves, unless a menu waits for one who has left.
    if (still.longest > 1200) problem(`the game stands still for ${Math.round(still.longest / 60)} s`);
    const reported = cl.some((g, i) => net._net_get(i, DESYNC)) || (!real && net._relay_get(0) > 0);
    if (k.plant) {
        const hit = problems.find((p) => /^DESYNC: player 2 /.test(p));
        if (!hit || !reported || found.some((f, i) => i !== k.plant.who && f) || found[k.plant.who] !== k.plant.frame + 1)
            problem(`planted desync not caught properly: reported ${reported}, first frames ${found}`);
        else problems.splice(0, 9);
        k.caught = hit + ', and the server reported it';
    } else if (reported) problem('the server reported a desync');
    cl.forEach((g, i) => { if (net._net_get(i, BAD)) problem(`player ${i + 1} got unusable packets`); if (g.delayed) problem(`player ${i + 1}: ${g.delayed} frames with old buttons`); });
    if (!real && (net._relay_get(2) || (!net._relay_get(1)))) problem('the relay complained, or compared nothing');
    for (const x of k.faults || []) if (!x.done) problem(`the fault "${x.kind} ${x.when || ''}" never happened`);
    if (real) problem.log = await real.stop(cl);

    const sum = (f) => cl.reduce((a, g, i) => a + f(g, i), 0), minutes = sum((g) => (g.ended - g.begun) / 60000), get = (what) => sum((g, i) => net._net_get(i, what));
    const jumps = (kind) => {
        const all = cl.flatMap((g) => g.see[kind]).filter((d) => d >= 2).sort((a, b) => a - b), n = all.length;
        return { perMin: n / minutes, avg: n ? all.reduce((a, b) => a + b) / n : 0, p95: n ? all[Math.floor(n * 0.95)] : 0, worst: n ? all[n - 1] : 0, pops: sum((g) => g.see[kind + 'Pops']) / minutes };
    };
    return {
        name: k.name, problems, caught: k.caught, seconds: Math.round(frames / 60), rate: 100 * get(ROLLBACKS) / sum((g) => g.ticks), depth: get(REPLAYED) / Math.max(1, get(ROLLBACKS)),
        deepest: Math.max(...cl.map((_, i) => net._net_get(i, DEEPEST))), stalls: sum((g) => g.stalls) / minutes, longest: Math.max(...cl.map((g) => g.longest)) * TICK,
        delayed: sum((g) => g.delayed), speed: 100 * sum((g) => g.advanced) * TICK / (minutes * 60000), enemy: jumps('enemy'), kirby: jumps('kirby'), own: jumps('own'), inView: sum((g) => g.see.enemies) / Math.max(1, sum((g) => g.see.looks)),
        rooms: seen.rooms.size, over: seen.over, last: k.plan === 'last' ? [...seen.last].sort().join(' ') : '', doors: seen.doors, deaths: seen.deaths, boss: seen.boss, faults: (k.faults || []).map((x) => x.frame + (x.when ? (x.missed ? ' not ' : ' ') + x.when : '')), still: still.longest, took: (performance.now() - t0) / 1000,
    };
}

// The real server on loopback, one socket per player. The links are still simulated, on real time.
async function realServer() {
    const child = cp.spawn('python3', ['-u', path.join(ROOT, 'server/katam_server.py'), '--port', '0', '--bind', '127.0.0.1'], { stdio: ['ignore', 'pipe', 'pipe'] });
    let text = '';
    process.on('exit', () => child.kill());
    const port = await new Promise((ok, no) => {
        const read = (d) => { text += d; const m = /port\D{0,12}(\d{4,5})/i.exec(text) || /127\.0\.0\.1:(\d+)/.exec(text); if (m) ok(+m[1]); };
        child.stdout.on('data', read); child.stderr.on('data', read);
        child.on('exit', () => no(Error('server ended: ' + text)));
    });
    return {
        connect: (receive) => new Promise((ok) => { const s = dgram.createSocket('udp4'); s.on('message', receive); s.connect(port, '127.0.0.1', () => ok(s)); }),
        stop: (cl) => new Promise((ok) => { cl.forEach((g) => g.socket.close()); child.removeAllListeners('exit'); child.on('exit', () => ok(text)); child.kill('SIGINT'); }),
    };
}

// --- All cases ----------------------------------------------------------------
async function main() {
    if (process.argv[2] === '--case') {
        const n = +process.argv[3], r = await runCase(CASES[n], n);
        process.stdout.write('RESULT ' + JSON.stringify(r) + '\n', () => process.exit(0));
        return;
    }
    const want = CASES.map((k, i) => i).filter((i) => CASES[i].name.includes(process.argv[2] || '')), results = [], todo = [...want];
    await Promise.all(Array.from({ length: JOBS }, async () => {
        for (let n; (n = todo.shift()) !== undefined;) {
            const r = await new Promise((ok) => cp.execFile(process.execPath, [__filename, '--case', n], { maxBuffer: 1 << 26 }, (e, out, err) => {
                const m = /^RESULT (.*)$/m.exec(out);
                ok(m ? JSON.parse(m[1]) : { name: CASES[n].name, problems: ['crashed: ' + (out + err).slice(-600)] });
            }));
            results[n] = r;
        }
    }));
    const p = (v, w, d = 0) => (typeof v === 'number' ? v.toFixed(d) : String(v)).padStart(w);
    const ok = want.map((n) => results[n]), full = ok.filter((r) => r.took);
    console.log('case                    desync | rollbacks  replays  deepest | stalls/min  longest | added delay | speed | rooms doors deaths boss s');
    for (const r of full) console.log(r.name.padEnd(22), p(r.caught ? 'caught' : r.problems.some((x) => /desync/i.test(x)) ? 'YES' : 'no', 7), '|',
        p(r.rate, 7), '% ', p(r.depth, 6, 1), p(r.deepest, 9), '|', p(r.stalls, 9, 1), p(r.longest, 6), 'ms |', p(r.delayed, 11), '|', p(r.speed, 4, 1) + '%', '|', p(r.rooms, 5), p(r.doors, 5), p(r.deaths, 6), p(r.boss, 6));
    console.log('\nJumps of 2 pixels or more after a correction, per minute and player, in pixels; "in/out": appeared or vanished.');
    console.log('                       |            enemies              |          other Kirbys           |       own Kirby     | enemies');
    console.log('case                   | /min   avg   95%  worst in/out  | /min   avg   95%  worst in/out  | /min   avg  worst  | in view');
    const j = (x) => [p(x.perMin, 5, 1), p(x.avg, 5, 1), p(x.p95, 5), p(x.worst, 6), p(x.pops, 6, 1)].join(' ') + '  ';
    for (const r of full.filter((x) => !x.caught)) console.log(r.name.padEnd(22), '|' + j(r.enemy) + '|' + j(r.kirby) + '|' + p(r.own.perMin, 5, 1), p(r.own.avg, 5, 1), p(r.own.worst, 6), ' |', p(r.inView, 6, 1));
    for (const r of full.filter((x) => x.last)) console.log(`${r.name}: rooms ${r.last}${r.over ? ', won at frame ' + r.over : ''}`);
    for (const r of full.filter((x) => x.faults.length)) console.log(`${r === full.find((x) => x.faults.length) ? '\n' : ''}${r.name}: at frames ${r.faults.join(', ')}`);
    for (const r of ok) { if (r.caught) console.log(`\n${r.name}: caught. ${r.caught}`); for (const x of r.problems) console.log(`FAIL ${r.name}: ${x}`); }
    const bad = ok.filter((r) => r.problems.length).length;
    console.log(bad ? `${bad} of ${ok.length} cases failed` : `ok, ${ok.length} cases`);
    process.exit(bad ? 1 : 0);
}
main();
