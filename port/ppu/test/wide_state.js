// The wide view may not touch the game or delay the picture.
//   node wide_state.js state [seed] [frames]     state after every frame: wide on, wide off, and most frames not drawn. Without
//                                                a picture the list of sprites for OAM is left out (see ppu_wide_game.c), so
//                                                there that list may differ, and OAM until the next drawn frame. SPOIL=address: see wide.js
//   node wide_state.js rollback [seed] [frames]  a console that rolls back all the time against one that
//                                                never does: same state, same wide picture
//   node wide_state.js latency [seed] [presses]  a button shows in the wide picture in the same frame as
//                                                in the classic one
//   node wide_state.js jump [seed] [frames]      states loaded in random order, as after a rollback over a
//                                                change of rooms: the same wide picture as the first time.
//                                                Without objects shown early, which depend on the frames before
//   node wide_state.js still [seed] [frames]     gliding switched on, but nothing replayed: the same pictures
//   node wide_state.js bottom [seed] [loops]    the ability slides up and down: in every frame the lower part
//                                                of the display is the original's, at the lower edge
//   node wide_state.js empty [seed] [frames]     frames without any sprite, also drawn afterwards
//   node wide_state.js switch [seed] [frames]    the wide view on and off at any time, also between frames that
//                                                are not drawn and replays: always the picture drawn last
//   node wide_state.js list [seed] [frames]      frames of random sprites with and without the list for OAM, see wide_list.c
'use strict';
const { Wide, players, doors, tourist, differs } = require('./wide.js');
const [mode, seed = 1, count = 3000] = [process.argv[2], ...process.argv.slice(3).map(Number)];
const NO_VIDEO = 1;
const fail = (...a) => { console.log('FAIL', ...a); process.exit(1); };

function image(c) { // of the last drawn frame, as bytes, and its description
    const p = c.picture();
    return { ...p, bytes: Buffer.from(c.m.HEAPU8.buffer, p.pixels, p.stride * p.height * 2) };
}
const same = (a, b) => a.width === b.width && a.left === b.left && a.top === b.top && a.bytes.equals(b.bytes);

async function state() {
    const c = [await Wide.open(1), await Wide.open(0), await Wide.open(1)];
    for (const x of c) x.start(15, seed % 4, seed);
    const next = players(seed), tour = tourist(seed, doors(c[0])), size = c[0].m._KatamStateSize();
    const p = c.map((x) => x.save()), bytes = (i) => Buffer.from(c[i].m.HEAPU8.buffer, p[i], size);
    let wide = 0, drawn = 0, left = 0;
    for (let f = 1; f <= count; f++) {
        const k = next(), skip = f % 7 ? NO_VIDEO : 0;
        tour(c);
        c.forEach((x, i) => { x.frame(k, 0, i === 2 ? skip : 0); });
        c.forEach((x, i) => x.save(p[i]));
        wide += c[0].picture().reason === 'ok';
        if (!bytes(0).equals(bytes(1))) fail('seed', seed, 'frame', f, 'the wide view changed the state');
        if (!skip) drawn++;
        if (!skip && !same(image(c[0]), image(c[2]))) fail('seed', seed, 'frame', f, 'the picture after frames without one');
        const at = differs(bytes(0), bytes(2), !skip);
        if (at >= 0) fail('seed', seed, 'frame', f, 'drawing changed the state at snapshot offset 0x' + at.toString(16));
        if (skip && !bytes(0).equals(bytes(2))) left++;
    }
    if (!left) fail('the list was made in every frame');
    console.log(`ok state: seed ${seed}, ${count} frames, ${wide} of them wide, ${size} bytes equal after each; ${drawn} of the third game drawn, ${left} times without the list`);
}

async function list() {
    const c = await Wide.open(1), info = c.m._malloc(32);
    c.start(15, 0, seed);
    for (let i = 0; i < 60; i++) c.frame([0, 0, 0, 0], 0, 0);
    const f = c.m._WideTestList(seed, count, info), [pictures, tiles, full, menus, many, sprites] = c.m.HEAP32.subarray(info >> 2, (info >> 2) + 6);
    if (f) fail('seed', seed, 'frame', f, 'differs without the list');
    if (pictures < 1000 || !tiles || !full || !menus || !many) fail('something was never tried:', pictures, tiles, full, menus, many);
    console.log(`ok list: seed ${seed}, ${count} frames, ${sprites} sprites out of ${pictures} pictures, ${tiles} with new tiles, ${full} times all 128 places used, ${menus} menus, ${many} times more than the notes hold`);
}
async function rollback() {
    const a = await Wide.open(1), b = await Wide.open(1), next = players(seed), wrong = players(seed + 1000);
    const slot = seed % 4;
    a.start(15, slot, seed);
    b.start(15, slot, seed);
    const tour = tourist(seed, doors(a)), size = a.m._KatamStateSize(), depth = 8;
    const ring = [], keys = [], pa = a.save(), pb = b.save();
    for (let i = 0; i < depth; i++) ring.push(a.save());
    let wide = 0, frames = 0, late = 0, warped = 0, now = 0;
    const warp = a.m._NodeWarp;
    a.m._NodeWarp = (...x) => { const ok = warp(...x); if (ok) warped = now; return ok; };
    for (let f = 0; f < count; f++) {
        // Warps change the state from outside, so they go to both before the frame is saved, and
        // the rollback does not reach back over one.
        now = f;
        tour([a, b]);
        a.save(ring[f % depth]);
        keys[f] = next();
        const back = Math.min(f - warped, f % depth);
        if (back) {
            // Play on with guesses, find out that they were wrong, go back, and play it again.
            a.frame(wrong(), 0, 0);
            a.load(ring[(f - back) % depth]);
            for (let g = f - back; g < f; g++) { a.frame(keys[g], 0, NO_VIDEO); frames++; }
        }
        if (f % 5 === 3) { // drawn after it was simulated
            a.m._WideTestAlwaysList(1); // only here a picture is made of a frame that was simulated without one
            a.frame(keys[f], 0, NO_VIDEO);
            a.m._WideTestAlwaysList(0);
            a.save(pa);
            a.m._WideTestRedraw();
            late++;
        } else {
            a.frame(keys[f], 0, 0);
            a.save(pa);
        }
        b.frame(keys[f], 0, 0);
        b.save(pb);
        const x = image(a), y = image(b);
        if (differs(Buffer.from(a.m.HEAPU8.buffer, pa, size), Buffer.from(b.m.HEAPU8.buffer, pb, size)) >= 0)
            fail('seed', seed, 'frame', f, 'state after a rollback of', back);
        if (!same(x, y)) fail('seed', seed, 'frame', f, 'picture after a rollback of', back, x.reason, y.reason);
        wide += x.reason === 'ok';
    }
    console.log(`ok rollback: seed ${seed}, ${count} frames, ${wide} wide, ${frames} replayed, ${late} drawn afterwards; state and picture equal`);
}

async function still() {
    for (const view of [1, 0]) {
        const a = await Wide.open(view), b = await Wide.open(view), next = players(seed), tour = tourist(seed, doors(a));
        for (const x of [a, b]) x.start(15, seed % 4, seed);
        b.m._WideTestGlide(1, 8);
        for (let f = 0; f < count; f++) {
            const k = next(), skip = f % 11 === 5 ? NO_VIDEO : 0;
            tour([a, b]);
            for (const x of [a, b]) x.frame(k, 0, skip);
            if (!same(image(a), image(b))) fail('seed', seed, 'frame', f, 'gliding changes the picture');
        }
    }
    console.log(`ok still: seed ${seed}, ${count} frames wide and ${count} classic: same pictures with gliding on and off`);
}

async function latency() {
    const a = await Wide.open(1), b = await Wide.open(1), next = players(seed), slot = seed % 4;
    const classic = (c) => { const p = c.m._WideTestClassic(); return Buffer.from(c.m.HEAPU8.buffer, p, 240 * 160 * 2); };
    a.start(15, slot, seed);
    b.start(15, slot, seed);
    const tour = tourist(seed, doors(a)), at = a.save(), delay = {};
    let done = 0, cameraOnly = 0, rounding = 0;
    for (let f = 0; done < count && f < 200000; f++) {
        const k = next();
        tour([a]);
        a.frame(k, 0, 0);
        if (f % 97 || a.picture().reason !== 'ok') continue;
        a.save(at);
        b.m.HEAPU8.set(a.m.HEAPU8.subarray(at, at + a.m._KatamStateSize()), b.back = b.back || b.save());
        b.load(b.back);
        a.frame(k, 0, 0); // so that both have drawn the same
        b.frame(k, 0, 0);
        let c1 = -1, w1 = -1;
        for (let n = 1; n <= 12 && (c1 < 0 || w1 < 0); n++) {
            const p = k.slice();
            p[slot] = k[slot] ^ 0x31; // another direction, and A
            a.frame(k, 0, 0);
            b.frame(p, 0, 0);
            const x = image(a), y = image(b);
            if (x.reason !== 'ok' || y.reason !== 'ok') break;
            const differs = !classic(a).equals(classic(b)), camera = (c) => c.u32(0x02023530 + slot * 0x668 + 12) + ',' + c.u32(0x02023530 + slot * 0x668 + 16);
            // Near the end of a room the original camera can move while the wide one has stopped.
            if (c1 < 0 && differs && same(x, y) && camera(a) !== camera(b)) { cameraOnly++; break; }
            // The original takes the difference from the camera and then rounds it, the wide picture rounds the place in
            // the room. A Kirby that has moved by less than a pixel can show that in the one before the other.
            const pixel = (c) => [0x40, 0x44].map((o) => c.u32(0x02020EE0 + slot * 0x1A8 + o) >> 8).join();
            if (c1 < 0 && differs && same(x, y) && pixel(a) === pixel(b)) { rounding++; break; }
            if (c1 < 0 && differs) c1 = n;
            if (w1 < 0 && !same(x, y)) w1 = n;
        }
        a.load(at);
        if (c1 < 0) continue;
        if (w1 < 0 || w1 > c1) fail('seed', seed, 'frame', f, 'seen in classic frame', c1, 'and wide frame', w1);
        delay[c1 + '/' + w1] = (delay[c1 + '/' + w1] || 0) + 1;
        done++;
    }
    console.log(`ok latency: seed ${seed}, ${done} presses; first frame that shows it, classic/wide:`, JSON.stringify(delay),
        `; ${cameraOnly} times only the original camera moved, ${rounding} times by less than a pixel`);
}
async function jump() {
    const a = await Wide.open(1), b = await Wide.open(1), next = players(seed), slot = seed % 4, list = [];
    a.start(15, slot, seed);
    b.start(15, slot, seed);
    const tour = tourist(seed, doors(a)), size = a.m._KatamStateSize(), at = a.save(), to = b.save();
    for (let f = 0; f < count; f++) {
        const k = next();
        tour([a]);
        const keep = f % 37 === 0;
        if (keep) a.save(at);
        // While the game keeps the last sprites on the screen, their list is from an earlier frame.
        const frozen = a.u32(0x03002440) & 0x800;
        const state = keep && !frozen && Buffer.from(a.m.HEAPU8.subarray(at, at + size));
        a.frame(k, 0, 0);
        if (state) { const x = image(a); list.push({ f, k, state, picture: { ...x, bytes: Buffer.from(x.bytes) } }); }
    }
    let x = seed, wide = 0, other = 0, last;
    for (let n = 0; n < 6 * list.length; n++) {
        x = (Math.imul(x, 1103515245) + 12345) & 0x7fffffff;
        const l = list[(x >> 8) % list.length];
        b.m.HEAPU8.set(l.state, to);
        b.load(to);
        b.frame(l.k, 0, 0);
        const p = image(b);
        if (!same(p, l.picture)) fail('seed', seed, 'frame', l.f, 'first', l.picture.reason, 'now', p.reason, 'after', last);
        wide += p.reason === 'ok';
        other += last !== p.reason;
        last = p.reason;
    }
    console.log(`ok jump: seed ${seed}, ${6 * list.length} jumps between ${list.length} frames, ${wide} to wide ones, ${other} changes; same pictures`);
}

// A frame in which the game displays no sprite, simulated without drawing and drawn afterwards.
// Such frames are rare, so make them: hide everything in the state before the frame.
async function empty() {
    const a = await Wide.open(1), next = players(seed), slot = seed % 4;
    a.start(15, slot, seed);
    const tour = tourist(seed, doors(a)), at = a.save();
    let done = 0, undrawn = 0;
    for (let f = 0; f < count; f++) {
        const k = next();
        tour([a]);
        a.frame(k, 0, 0);
        if (f % 53 || a.picture().reason !== 'ok' || a.u32(0x03002440) & 0xC00) continue;
        a.save(at);
        for (const way of [0, 1]) {
            a.load(at);
            a.m._WideTestNoSprites(1); // the game's two display functions do nothing
            if (way) { a.frame(k, 0, NO_VIDEO); a.m._WideTestRedraw(); undrawn++; } else a.frame(k, 0, 0);
            a.m._WideTestNoSprites(0);
            const p = a.picture();
            if (p.reason === 'ok') { if (a.m._WideTestSprites() !== 0) fail('seed', seed, 'frame', f, 'sprites of an earlier frame'); done++; }
            // The frame can also go through a door or open a menu.
            else if (p.reason !== 'screen' && p.reason !== 'room') fail('seed', seed, 'frame', f, way, p.reason, a.stats().wrong);
        }
        a.load(at);
        a.frame(k, 0, 0); // and the next one is right again
        if (a.picture().reason === 'trouble') fail('seed', seed, 'frame', f, 'the frame after it');
    }
    console.log(`ok empty: seed ${seed}, ${done} wide frames without a sprite, ${undrawn} drawn afterwards`);
}

async function bottom() {
    const c = await Wide.open(1), next = players(seed), loops = process.argv[4] ? count : 6, seen = [{}, {}];
    c.start(1, 0, seed);
    const go = (n) => { for (let i = 0; i < n; i++) c.frame(next(), 0, 0); };
    go(60);
    const list = doors(c), icons = 0x0203AD20;
    let frames = 0, moved = 0, tiles = 0, sprites = 0;
    for (let i = 0; i < loops; i++) {
        const d = list[(seed * 31 + i * 17) % list.length];
        for (let t = 0; !c.m._NodeWarp(0, ...d) && t < 600; t++) go(1);
        go(60);
        if (!c.m._WideTestHud()) continue;
        c.m.HEAPU32[icons >> 2] = c.u32(icons) & ~8 | (i & 1) * 8; // the other Kirbys at the top or the bottom
        const hud = 0x03000000 + c.u16(c.u32(0x03000010) + 6);
        let rows = c.m.HEAPU8[hud + 0x14], way = 0;
        c.m.HEAPU16[hud + 4 >> 1] = 0;
        for (let f = 0; f < 0x84; f++) {
            c.m.HEAPU8[0x02020EE0 + 0x100] = 6; // health
            c.m._WideTestWorld(2);
            go(1);
            c.m._WideTestWorld(0);
            if (c.picture().reason !== 'ok' || c.picture().height !== 240) continue;
            const now = c.m.HEAPU8[hud + 0x14];
            if (now !== rows) { way = now > rows ? 0 : 1; moved++; }
            rows = now;
            seen[way][now] = 1;
            for (const what of [0, 1]) {
                const r = c.m._WideTestBottom(what, c.at), at = c.m.HEAP32[c.at >> 2];
                if (r < -1) fail('seed', seed, 'room', c.room(), 'frame', f, rows, 'rows,', what ? 'sprites:' : 'tiles:', -2 - r, 'pixels, first at', at & 0xffff, at >> 16);
                if (what) sprites += r > 0; else tiles += r > 0;
            }
            frames++;
        }
    }
    const up = Object.keys(seen[0]).join(''), down = Object.keys(seen[1]).join('');
    if (up !== '23456' && up !== '3456' || down !== '2345' || !tiles || !sprites) fail('not everything was seen: up', up, 'down', down, tiles, sprites);
    console.log(`ok bottom: seed ${seed}, ${frames} frames, ${moved} steps of the ability, rows up ${up} and down ${down}, tiles in ${tiles}, sprites in ${sprites}`);
}

async function switching() {
    // a switches; b is always wide and c always classic.
    const a = await Wide.open(1), b = await Wide.open(1), c = await Wide.open(0), all = [a, b, c], next = players(seed);
    for (const x of all) x.start(15, seed % 4, seed);
    const tour = tourist(seed, doors(a)), ring = [0, 1, 2, 3].map(() => a.save()), keys = [];
    let r = seed * 7919 + 1, on = 1, last = null, warped = 0, now = 0, switches = 0, waited = 0, replayed = 0;
    const random = (n) => (r = Math.imul(r, 1103515245) + 12345 >>> 0, (r >>> 16) % n);
    const warp = a.m._NodeWarp;
    a.m._NodeWarp = (...x) => { const ok = warp(...x); if (ok) warped = now; return ok; };
    const set = () => {
        const was = on;
        on = random(2);
        switches += was !== on;
        a.m._WideTestSet(on);
        check('switched ' + (on ? 'on' : 'off'));
    };
    const check = (what) => {
        if (!last) return;
        const p = image(a), q = last;
        if (!same(p, q) || p.height !== q.height || (p.reason === 'ok') !== (q.width === 400)) fail('seed', seed, 'frame', now, 'room', a.room(), what + ':', p.reason, p.width + 'x' + p.height, 'instead of the last', q.width + 'x' + q.height);
    };
    const drawn = () => { const p = image(on ? b : c); last = { ...p, bytes: Buffer.from(p.bytes) }; };
    for (let f = 0; f < count; f++) {
        now = f;
        tour(all);
        a.save(ring[f % 4]);
        const k = keys[f] = next();
        if (!random(6)) set();
        if (!random(12)) set();
        const skip = random(3) === 0;
        for (const x of [b, c]) x.frame(k, 0, 0);
        a.frame(k, 0, skip ? NO_VIDEO : 0);
        if (skip) waited++; else drawn();
        check(skip ? 'not drawn' : 'drawn');
        if (!random(5) && f - 3 > warped && f > 3) {
            const from = f - 1 - random(3), show = random(2);
            a.load(ring[from % 4]);
            for (let i = from; i <= f; i++) {
                a.save(ring[i % 4]);
                if (!random(4)) set();
                a.frame(keys[i], 0, i === f && show ? 0 : NO_VIDEO);
                if (i === f && show) drawn();
                check('replayed');
                replayed++;
            }
        }
    }
    console.log(`ok switch: seed ${seed}, ${count} frames, ${switches} switches, ${waited} frames not drawn, ${replayed} replayed; always the picture drawn last`);
}

({ state, list, rollback, latency, still, jump, empty, bottom, switch: switching })[mode]();
