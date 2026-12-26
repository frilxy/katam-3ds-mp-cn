// Online with the real netcode and bad links (net/tests/core_net.js), each console with the wide view:
// how the other players' Kirbys move on the screen from one drawn frame to the next.
//   node wide_glide.js [part of a case's name] [frames to glide: 8, 0 is off]
//   VIEW=classic    the classic picture; PLAY, SEED as in core_net.js
//   SHOTS=folder    pictures of the frames around one correction
//   PIXELS=1        compares the classic picture with the wide one, too
// Every frame's state is compared with a run that neither draws nor glides nor has a network.
'use strict';
const path = require('path'), fs = require('fs');
const { Wide, ROOT } = require('./wide.js');
const corePath = require.resolve(path.join(ROOT, 'port/core/tests/core.js')), net = path.join(ROOT, 'net/tests/core_net.js');
const [name = '4 players, 100 ms', length = 8] = [process.argv[2], ...process.argv.slice(3).map(Number)];
const KIRBY = 0x02020EE0, SIZE = 0x1A8, LEVEL = 0x02023530, players = parseInt(name, 10) || 4;
const cases = [...fs.readFileSync(net, 'utf8').matchAll(/name: '([^']+)'/g)].map((m) => m[1]);
const all = [2, 3, 4].flatMap((p) => [50, 100, 150, 200].map((ms) => `${p} players, ${ms} ms`)).concat(cases);
const s = { frames: 0, wrong: 0, extra: [], extraBefore: [], step: [], stepBefore: [], away: 0, seen: 0, distance: 0, moved: [0, 0], rest: [0, 0], pixels: 0 };
let opened = 0;

class Console extends Wide {
    static async open(save) {
        const c = Object.setPrototypeOf(await Wide.open(process.env.VIEW === 'classic' ? 0 : 1, save), Console.prototype);
        if (process.env.PIXELS) c.m._WideTestWorld(1);
        c.plays = opened++ < players; // the last one is the run without a network
        c.m._WideTestGlide(length ? 1 : 0, length || 1);
        Object.assign(c, { made: new Map(), now: 0, newest: 0, two: c.m._malloc(8), old: [], id: opened - 1 });
        return c;
    }
    save(p) { const at = super.save(p); this.made.set(at, this.now); return at; }
    load(p) { super.load(p); this.now = this.made.get(p); }
    frame(keys, cpu) {
        const fresh = ++this.now > this.newest, slot = this.m.HEAPU8[0x0203AD3C];
        super.frame(keys, cpu, this.plays && fresh ? 0 : 3);
        if (!this.plays) return;
        const w = this.m.HEAP32, place = (i) => { const k = KIRBY + i * SIZE; return { x: w[k + 0x40 >> 2] >> 8, y: w[k + 0x44 >> 2] >> 8, room: this.u16(k + 0x60), there: !(this.u32(k + 8) & 0x400) && (this.u8(k + 0x100) << 24) > 0 }; };
        if (!fresh) { // the frame drawn last, simulated again
            if (this.now === this.newest) this.old.forEach((o, i) => { if (o) o.real = place(i); });
            return;
        }
        this.newest = this.now;
        s.frames++;
        const cam = LEVEL + slot * 0x668 + 12, view = [w[cam >> 2] >> 8, w[cam + 4 >> 2] >> 8];
        const next = [0, 1, 2, 3].map((i) => {
            const p = place(i), o = this.old[i];
            if (i === slot || !p.there || p.room !== this.room() || p.x < view[0] - 80 || p.x > view[0] + 320 || p.y < view[1] - 40 || p.y > view[1] + 200) return null;
            this.m._WideTestGlideOffset(i, this.two);
            p.dx = w[this.two >> 2]; p.dy = w[(this.two >> 2) + 1]; p.real = p;
            s.seen++;
            const away = Math.hypot(p.dx, p.dy);
            if (away) { s.away++; s.distance += away; }
            if (o) {
                const own = [p.x - o.real.x, p.y - o.real.y], drawn = [p.x + p.dx - o.x - o.dx, p.y + p.dy - o.y - o.dy], jumped = [p.x - o.x, p.y - o.y];
                if (Math.hypot(...own) <= 48) {
                    s.step.push(Math.hypot(...drawn)); s.stepBefore.push(Math.hypot(...jumped));
                    s.extra.push(Math.hypot(drawn[0] - own[0], drawn[1] - own[1])); s.extraBefore.push(Math.hypot(jumped[0] - own[0], jumped[1] - own[1]));
                }
            }
            return p;
        });
        if (this.picture().reason === 'ok') { // the picture agrees
            if (process.env.PIXELS) { // both pictures of the original view, without background and display
                const v = this.compare(), moved = next.some((p) => p && (p.dx || p.dy));
                s[moved ? 'moved' : 'rest'][v.n ? 1 : 0]++;
                if (moved) s.pixels = Math.max(s.pixels, v.n);
            }
            const at = this.m._WideTestDrawn(this.at) >> 2, n = w[this.at >> 2];
            for (let i = 0; i < n; i++) {
                const k = ((w[at + i * 3] >>> 0) - KIRBY - 0x10) / SIZE, p = next[k];
                if (p && w[at + i * 3 + 1] + w[(this.at >> 2) + 1] !== (this.u16(KIRBY + k * SIZE + 0x20) << 16 >> 16) + view[0] + p.dx) s.wrong++;
            }
        }
        if (process.env.SHOTS) {
            const v = this.picture();
            next.forEach((p) => { if (p) { p.sx = p.x - view[0] + v.left; p.sy = p.y - view[1] + v.top; } });
            shots(this, next, this.old);
        }
        this.old = next;
    }
}
let roll = [], after = 0, done = false;
function shots(c, next, old) {
    const p = c.picture();
    if (done || c.id) return;
    // A clear correction of a Kirby in the middle of the picture. The same one with and without gliding.
    const who = next.findIndex((k, i) => k && old[i] && old[i].real !== old[i] && Math.hypot(old[i].real.x - old[i].x, old[i].real.y - old[i].y) > 20
        && Math.hypot(old[i].real.x - old[i].x, old[i].real.y - old[i].y) < 40);
    roll.push({ rgb: c.rgb(p.pixels, p.width, p.height, p.stride), w: p.width, h: p.height, k: next });
    if (after) { if (!--after) { done = true; save(); } return; }
    if (roll.length > 3) roll.shift();
    if (who >= 0 && p.width === 400 && s.frames > 2000) { after = 9; roll.who = who; }
}
function save() {
    roll.forEach((r, i) => fs.writeFileSync(`${process.env.SHOTS}/g${length ? 1 : 0}_${String(i).padStart(2, '0')}.ppm`, Buffer.concat([Buffer.from(`P6\n${r.w} ${r.h}\n255\n`), r.rgb])));
    fs.writeFileSync(`${process.env.SHOTS}/g${length ? 1 : 0}.json`, JSON.stringify({ who: roll.who, k: roll.map((r) => r.k[roll.who] && [r.k[roll.who].sx, r.k[roll.who].sy, r.k[roll.who].dx, r.k[roll.who].dy]) }));
}

const nCase = all.indexOf(name), write = process.stdout.write.bind(process.stdout);
if (nCase < 0) throw new Error('cases: ' + all.join('; '));
require.cache[corePath].exports.Core = Console;
let problems = ['no result'];
process.stdout.write = (t, ...a) => { const m = /^RESULT (.*)$/m.exec(t); if (m) { problems = JSON.parse(m[1]).problems; t = ''; } return write(t, ...a); };
process.on('exit', () => {
    if (!s.frames || !s.seen) problems.push('nothing was drawn');
    const at = (list, q) => { list.sort((a, b) => a - b); return list.length ? list[Math.min(list.length - 1, Math.floor(list.length * q))].toFixed(1) : '-'; };
    const minutes = s.frames / 3600, row = (l) => [2, 4, 8, 16].map((d) => (l.filter((v) => v >= d).length / minutes).toFixed(1).padStart(6)).join('') + '  | ' + [0.99, 0.999, 1].map((q) => at(l, q).padStart(5)).join(' ');
    write(`${name}, ${process.env.VIEW || 'wide'}, glide ${length}: ${s.frames} frames drawn, a Kirby is away from his place in ${(100 * s.away / Math.max(1, s.seen)).toFixed(1)}% of them, ${(s.distance / Math.max(1, s.away)).toFixed(1)} pixels on average\n` +
        '                                 per minute: >=2   >=4   >=8  >=16 |   99% 99.9% worst\n' +
        '  not from the game, before          ' + row(s.extraBefore) + '\n  not from the game, now             ' + row(s.extra) + '\n' +
        '  whole step on the screen, before   ' + row(s.stepBefore) + '\n  whole step on the screen, now      ' + row(s.step) + '\n');
    write(`${problems.length || s.wrong ? 'FAIL' : 'ok'} glide: state ${problems.length ? problems.join('; ') : 'equal after every frame'}; sprites not where they should be: ${s.wrong}\n`);
    if (process.env.PIXELS) write(`  classic and wide picture: gliding ${s.moved[0]} frames equal, ${s.moved[1]} differ, by ${s.pixels} pixels at most; otherwise ${s.rest[0]} equal, ${s.rest[1]} differ\n`);
    if (problems.length || s.wrong) process.exitCode = 1;
});
process.argv = [process.argv[0], net, '--case', String(nCase)];
require(net);
