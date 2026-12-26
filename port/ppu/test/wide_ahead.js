// What appears and disappears inside the wide picture, in all rooms, with the camera going both ways.
//   WIDE_BUILD=build/ppu/ahead node wide_ahead.js [mode] [part parts] [detail]
// mode: 0 nothing drawn ahead, 1 objects to come, 3 also objects that are gone (default).
// Counted: a sprite whose middle is more than 8 pixels inside the picture and that was not there, or is not
// there, in the frame next to it; with nothing of the same place (12 pixels) to take over from it.
// "hurries": drawn ahead in both frames, 13 to 40 pixels apart. SPEED=pixels per frame, 2.5 if not given.
'use strict';
const { Wide, doors } = require('./wide.js');
const KIRBY = 0x02020EE0, LEVEL = 0x02023530, STRIDE = 0x668, NEAR = 12, EDGE = 8, WIND = 0x2C2, SPEED = Number(process.env.SPEED || 2.5);
const [mode = 3, part = 0, parts = 1, detail = 0, only = 0] = process.argv.slice(2).map(Number);

(async () => {
    const c = await Wide.open(1), info = c.m._malloc(32), way = new Map(), w = () => c.m.HEAP32;
    const s16 = (a) => c.u16(a) << 16 >> 16, s32 = (a) => w()[a >> 2], frame = () => c.frame([0, 0, 0, 0], 0, 0);
    for (const d of doors(c)) if (!way.has(d[0])) way.set(d[0], d);
    // The objects that the game has, by address.
    const objects = () => {
        const all = new Map();
        for (let n = c.u32(LEVEL + 0x1F0), i = 0; n && i < 64; n = c.u32(n), i++) {
            const o = c.u32(n + 8) - 0x56;
            all.set(o, { o, type: c.u8(o + 0x82), kind: c.u8(o), x: s32(o + 0x40) >> 8, y: s32(o + 0x44) >> 8, from: c.u32(o + 0xB0), hp: s16(o + 0x80), sprite: s32(o + 0x10 + 0) });
        }
        return all;
    };
    const look = () => {
        if (c.picture().reason !== 'ok') return null;
        const at = c.m._WideTestDrawn(info) >> 2, h = w(), n = h[info >> 2], view = [h[(info >> 2) + 1], h[(info >> 2) + 2]];
        const cam = [s32(LEVEL + 12) >> 8, s32(LEVEL + 16) >> 8], list = [];
        for (let i = 0; i < n; i++) {
            const s = h[at + i * 3] >>> 0;
            if (s >= KIRBY && s < KIRBY + 0x1A8 * 4) continue;
            list.push({ s, x: h[at + i * 3 + 1] + view[0], y: h[at + i * 3 + 2] + view[1], anim: s ? c.u16(s + 12) : -1, variant: s ? c.u8(s + 26) : 0 });
        }
        if (list.some((p) => !p.s)) { // which ones of ours
            const size = c.picture(), n = c.m._AheadList(...view, view[0] + size.width, view[1] + size.height), step = c.m._AheadSize();
            for (let i = 0, a = c.m._AheadAt(0) >>> 0; i < n; i++, a += step)
                for (const p of list) if (!p.s && p.anim < 0 && Math.abs(p.x - s16(a + 16)) < 9 && Math.abs(p.y - s16(a + 18)) < 9) { p.anim = c.u16(a + 12); p.variant = c.u8(a + 26); break; }
        }
        return { room: c.room(), view, cam, list, objects: objects(), size: c.picture() };
    };
    const inside = (p, l, by) => p.x >= l.view[0] + by && p.x < l.view[0] + l.size.width - by && p.y >= l.view[1] + by && p.y < l.view[1] + l.size.height - by;
    const original = (p, l) => p.x >= l.cam[0] - 8 && p.x < l.cam[0] + 248 && p.y >= l.cam[1] - 8 && p.y < l.cam[1] + 168;
    const owner = (p, l) => { for (const o of l.objects.values()) if (p.s >= o.o && p.s < o.o + 0xB4) return o; return null; };
    const total = new Map(), rooms = [], add = (k, text) => { const t = total.get(k) || { n: 0, first: text, rooms: new Map() }; t.n++; t.rooms.set(rooms.at(-1), (t.rooms.get(rooms.at(-1)) || 0) + 1); total.set(k, t); };
    const cause = (p, l, other, inTo) => {
        // What the original shows there in the same way: glows, sparks, dust.
        if (original(p, l) && !owner(p, l)) blink.add(p.anim);
        if (original(p, l)) return 'in the original picture too';
        if (!p.s && p.anim === WIND) return 'dust of the wind';
        if (!p.s && other.list.some((q) => !q.s && Math.abs(q.x - p.x) <= 40 && Math.abs(q.y - p.y) <= 40)) return 'hurries';
        if (!p.s) return inTo ? 'back at its start' : 'last picture goes';
        const far = Math.abs(p.x - 120 - l.cam[0]) > 150 || Math.abs(p.y - 80 - l.cam[1]) > 110;
        const o = owner(p, l), kind = !o ? '' : !listed.has(o.from) ? ', made by the game later' : had.has(o.from) ? ', known' : ', first time', name = o ? 'object 0x' + o.type.toString(16) + kind : `sprite ${p.anim}`;
        if (!o) return `${inTo ? 'new' : 'gone'}${far ? ' far' : ''}: ${name}, not an object's own`;
        if (!other.objects.has(o.o)) return `${inTo ? 'created' : 'removed'}: ${name}`;
        return `${inTo ? 'shown' : 'hidden'}${far ? ' far' : ''}: ${name}`;
    };
    const blink = new Set();
    let frames = 0, listed = new Set(), had = new Set();
    c.start(1, 0, 1);
    for (let i = 0; i < 60; i++) frame();
    const start = c.save(), begin = c.save();
    let k = -1;
    for (const [room, d] of way) {
        if (only ? room !== only : ++k % parts !== part) continue;
        c.load(start);
        c.m._AheadMode(mode);
        for (let t = 0; !c.m._NodeWarp(0, ...d) && t < 600; t++) frame();
        for (let i = 0; i < 90; i++) frame();
        if (c.room() !== room || c.picture().reason !== 'ok') continue;
        rooms.push(room);
        const rw = c.u16(LEVEL + 0xBC), rh = c.u16(LEVEL + 0xBE);
        c.save(begin);
        listed = new Set();
        for (let a = c.u32(c.u32(LEVEL + 0x1E4)); c.u8(a + 1); a += c.u8(a + 1)) listed.add(a);
        for (const dir of ['right', 'left', 'down', 'up', 'turns']) {
            const side = dir !== 'down' && dir !== 'up', far = side ? rw - 40 : rh - 60, across = side ? rh : rw, step = side ? 200 : 300;
            if (far < (side ? 440 : 260)) continue;
            for (let lane = Math.min(step / 2, across / 2); lane < Math.max(across - 40, step / 2 + 1); lane += step) {
                let old = null;
                had = new Set(); // what the game had before in this sweep
                c.load(begin);
                c.m._AheadMode(mode);
                c.m._AheadForget();
                // At first from the door to the start of the way.
                const home = [s32(KIRBY + 0x40) >> 8, s32(KIRBY + 0x44) >> 8], back = dir === 'left' || dir === 'up';
                const from = side ? [back ? far : 24, lane] : [lane, back ? far : 24];
                const lead = Math.ceil(Math.max(Math.abs(from[0] - home[0]), Math.abs(from[1] - home[1])) / 4);
                for (let f = -lead; f < 60 + far / SPEED * (dir === 'turns' ? 2 : 1); f++) {
                    c.m.HEAPU8[KIRBY + 0x100] = 6;
                    if (f < 0) {
                        for (const k of [0, 1]) w()[KIRBY + 0x40 + k * 4 >> 2] = Math.round((from[k] + (home[k] - from[k]) * -f / lead) * 256);
                        frame();
                        if (c.room() !== room) break;
                        for (const o of objects().values()) had.add(o.from);
                        continue;
                    }
                    // 'turns': 300 pixels on, 100 back
                    const go = Math.max(0, f - 60) * SPEED, on = dir === 'turns' ? Math.floor(go / 400) * 200 + Math.min(go % 400, 600 - go % 400) : go;
                    const p = Math.min(far, 24 + on), q = back ? far + 24 - p : p;
                    w()[KIRBY + 0x40 >> 2] = Math.round((side ? q : lane) * 256);
                    w()[KIRBY + 0x44 >> 2] = Math.round((side ? lane : q) * 256);
                    frame();
                    if (c.room() !== room) break;
                    const now = look();
                    if (!now || f < 60) { for (const o of objects().values()) had.add(o.from); old = null; continue; }
                    if (old) {
                        frames++;
                        const same = (p, l) => l.list.some((q) => Math.abs(q.x - p.x) <= NEAR && Math.abs(q.y - p.y) <= NEAR && (!p.s || !q.s || p.s === q.s || q.anim === p.anim)) || (p.s && l.list.some((q) => q.s === p.s));
                        for (const [a, b, inTo] of [[now, old, true], [old, now, false]]) for (const p of a.list) {
                            if (!inside(p, a, EDGE) || !inside(p, b, EDGE) || same(p, b)) continue;
                            add((dir === 'turns' ? 'turning ' : '') + cause(p, a, b, inTo), `${room} ${dir} ${lane} frame ${f} at ${p.x},${p.y} picture ${a.view} original ${a.cam} anim ${p.anim}.${p.variant}`);
                        }
                    }
                    if (old) for (const o of old.objects.values()) had.add(o.from);
                    old = now;
                    if (only && process.env.TRACE) for (const p of now.list) if (process.env.TRACE.split(',').every((v, i) => Math.abs([p.x, p.y][i] - v) < 24)) console.log(dir, lane, f, 'view', now.view.join(), 'original', now.cam.join(), 'at', p.x, p.y, p.anim, p.s.toString(16));
                }
            }
        }
    }
    const sum = {};
    for (const [k, t] of [...total]) {
        const m = k.match(/^(?:turning )?(new|gone).*sprite (\d+), not/);
        if (m && blink.has(+m[2])) { total.delete(k); const j = 'effects that come and go in the original picture too'; const o = total.get(j) || { n: 0, first: '', rooms: new Map() }; o.n += t.n; for (const [r, n] of t.rooms) o.rooms.set(r, n); total.set(j, o); }
    }
    for (const [k, t] of total) { const g = k.split(':')[0] + (k.includes('not an') ? ', effects' : (k.match(/, (known|first time|made .*)$/) || [''])[0]); sum[g] = (sum[g] || 0) + t.n; }
    console.log(JSON.stringify({ mode, rooms: rooms.length, frames, sum }));
    for (const [k, t] of [...total].sort((a, b) => b[1].n - a[1].n).slice(0, detail || 0)) console.log(' ', t.n, k, 'rooms', t.rooms.size, [...t.rooms].sort((a, b) => b[1] - a[1]).slice(0, 4).map((r) => r.join(':')).join(' '), '|', t.first);
    process.exit(0);
})();
