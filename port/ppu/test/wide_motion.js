// How things move in the wide view, in rooms played with the pad and crossed at a steady speed.
//   node wide_motion.js [rooms] [first]
// Per axis and frame, against the frame before:
//   a  the view stands still: so does the background
//   b  the background never moves against the view
//   c  equal steps of the view: steps of the background that differ by 1 pixel at most
//   d  the background never moves further than the view
//   e  every object has the same place in the room as in the original; a Laser Ball that waits outside of the original view
//      hovers up to 2 pixels up and down, see wide_hover.js
//   f  the player's Kirby: while he stands still and the view is at an end of the room, so does his picture,
//      apart from where the game makes him hover or tremble
// and over the whole way the speed of the background is the original's.
'use strict';
const { Wide, doors } = require('./wide.js');
const KIRBY = 0x02020EE0, LEVEL = 0x02023530, PROPS = 0x089331AC, RIGHT = 0x10, LEFT = 0x20, A = 1, DOWN = 0x80, LASER_BALL = 0x15;

(async () => {
    const c = await Wide.open(1), info = c.m._malloc(32), wanted = Number(process.argv[2]) || 40, first = Number(process.argv[3]) || 0;
    const list = new Map(), bad = { a: 0, b: 0, c: 0, d: 0, e: 0, f: 0 }, tried = { ...bad }, where = {}, speeds = [], rooms = [];
    const s16 = (a) => c.u16(a) << 16 >> 16;
    for (const d of doors(c)) if (!list.has(d[0])) list.set(d[0], d);
    const look = () => {
        if (c.picture().reason !== 'ok') return null;
        const at = c.m._WideTestDrawn(info) >> 2, w = c.m.HEAP32, n = w[info >> 2], view = [w[(info >> 2) + 1], w[(info >> 2) + 2]];
        const far = [w[(info >> 2) + 3], w[(info >> 2) + 4]], cam = [w[LEVEL + 12 >> 2] >> 8, w[LEVEL + 16 >> 2] >> 8], things = new Map();
        for (let i = 0; i < n; i++) {
            if (!w[at + i * 3]) continue; // the sparkle of a door, only in the picture
            const s = w[at + i * 3] >>> 0, own = s >= KIRBY && s < KIRBY + 0x1A8, drawn = [w[at + i * 3 + 1] + view[0], w[at + i * 3 + 2] + view[1]];
            const game = [s16(s + 0x10) + cam[0], s16(s + 0x12) + cam[1]], real = [w[KIRBY + 0x40 >> 2], w[KIRBY + 0x44 >> 2]];
            things.set(s, own ? { kirby: true, drawn, real, hover: [0, 1].map((k) => s16(s + 0x10 + k * 2) - (real[k] - w[(LEVEL + 12 >> 2) + k] >> 8)) } : { drawn, game, ball: c.u8(s - 0x10) === 1 && c.u8(s + 0x72) === LASER_BALL && (game[0] < cam[0] || game[0] > cam[0] + 240 || game[1] < cam[1] || game[1] > cam[1] + 160) });
        }
        return { room: c.room(), view, far, things };
    };
    // Before the artwork comes its mirror image, at the end of the second copy.
    const behind = (x) => { const size = (c.m._WideTestFarSize() >> 16) * 16; return x >= size - 14 && x < size ? x - size : x; };
    const note = (k, fail, text) => { tried[k]++; if (fail) { bad[k]++; where[k] = where[k] || text; } };
    c.start(1, 0, 1);
    for (let i = 0; i < 60; i++) c.frame([0, 0, 0, 0], 0, 0);
    const start = c.save();
    for (const [room, d] of [...list].slice(first)) {
        if (rooms.length >= wanted) break;
        c.load(start);
        for (let t = 0; !c.m._NodeWarp(0, ...d) && t < 600; t++) c.frame([0, 0, 0, 0], 0, 0);
        for (let i = 0; i < 90; i++) c.frame([0, 0, 0, 0], 0, 0);
        if (c.room() !== room || c.picture().reason !== 'ok') continue;
        rooms.push(room);
        const w = c.u16(LEVEL + 0xBC), h = c.u16(LEVEL + 0xBE), rate = [s16(LEVEL + 0xB8) >> 4, s16(LEVEL + 0xBA) >> 4];
        const size = c.picture(), ends = [[8, w - 8 - size.width], [8, h - 40 - size.height]], own = c.u16(PROPS + room * 0x28 + 0x12) & 4, went = [0, 0], moved = [0, 0], begin = c.save();
        for (const way of ['play', 'right', 'left', 'down', 'up']) {
            let old = null, step = [0, 0], pace = [0, 0];
            c.load(begin);
            for (let f = 0; f < 420; f++) {
                let keys = 0;
                c.m.HEAPU8[KIRBY + 0x100] = 6;
                if (way === 'play') {
                    keys = (f % 240 < 150 ? RIGHT : LEFT) | (f % 37 < 14 ? A : 0) | (f % 200 > 190 ? DOWN : 0);
                } else { // the game's camera follows
                    const far = way === 'right' || way === 'left' ? w - 40 : h - 60, p = Math.min(far, 24 + f * 1.625), q = way === 'left' || way === 'up' ? far + 24 - p : p;
                    const side = way === 'right' || way === 'left';
                    c.m.HEAPU32[KIRBY + 0x40 >> 2] = Math.round((side ? q : w / 2) * 256);
                    c.m.HEAPU32[KIRBY + 0x44 >> 2] = Math.round((side ? h / 2 : q) * 256);
                }
                c.frame([keys, 0, 0, 0], 0, 0);
                const now = look();
                if (now && now.far[0] < 0) { old = null; continue; } // the layer is off for a moment
                if (!now || now.room !== room || f < 30) { old = null; if (now && now.room === room) old = now; if (c.room() !== room) break; continue; }
                if (old) for (const k of [0, 1]) {
                    const v = now.view[k] - old.view[k], b = behind(now.far[k]) - behind(old.far[k]), text = `${room} ${way} frame ${f} ${'xy'[k]}: view ${v}, background ${b}`;
                    if (!own) {
                        if (v === 0) note('a', b !== 0, text);
                        else { note('b', v * b < 0, text); if (v === step[k]) note('c', Math.abs(b - pace[k]) > 1, text + ' after ' + pace[k]); }
                        note('d', Math.abs(b) > Math.abs(v), text);
                        went[k] += v * Math.sign(v || 1); moved[k] += b * Math.sign(v || 1);
                    }
                    step[k] = v; pace[k] = b;
                    for (const [s, t] of now.things) {
                        const u = old.things.get(s);
                        if (!t.kirby) note('e', Math.abs(t.drawn[k] - t.game[k]) > (k && t.ball ? 2 : 0), `${text}, object ${s.toString(16)} at ${t.drawn[k]}, not ${t.game[k]}`);
                        else if (u && !v && now.view[k] === ends[k][now.view[k] > 8 ? 1 : 0] && t.real[k] === u.real[k] && t.hover[k] === u.hover[k]) note('f', t.drawn[k] !== u.drawn[k], `${text}, Kirby ${t.drawn[k] - u.drawn[k]}`);
                    }
                }
                old = now;
            }
        }
        c.m._free(begin.p ?? begin.ptr ?? begin);
        for (const k of [0, 1]) if (went[k] > 400) speeds.push([room, 'xy'[k], rate[k] / 16, moved[k] / went[k]]);
    }
    let fail = 0;
    for (const k in bad) { fail += bad[k]; console.log(`  ${k}: ${bad[k]} of ${tried[k]} wrong${bad[k] ? ', first ' + where[k] : ''}`); }
    const off = speeds.map((s) => Math.abs(s[3] - s[2])), worst = off.indexOf(Math.max(...off));
    console.log('  speed of the background: largest difference from the original', off[worst].toFixed(3), 'in', speeds[worst].map((v) => typeof v === 'number' ? +v.toFixed(3) : v).join(' '));
    if (off[worst] > 0.03) fail++;
    console.log(fail ? 'FAIL' : 'ok', `motion: ${rooms.length} rooms: ${rooms.join(' ')}`);
    process.exitCode = fail ? 1 : 0;
})();
