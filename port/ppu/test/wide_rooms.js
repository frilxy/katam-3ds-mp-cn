// Every room of the game, with the camera in up to nine places.
//   node wide_rooms.js [folder for pictures] [part] [parts]
// Checks in each place: the picture is 400x240 and shows the room, in every frame from the door on; the
// original view against the classic picture (without background and display); the whole room layer
// against a second implementation; around a small room only blocks that the room itself has, or the pieces of ppu_wide_around.c; and no
// empty area there that the room has not got inside. Prints the rooms that fail.
'use strict';
const { Wide, doors } = require('./wide.js');
const [dir, part = 0, parts = 1] = [process.argv[2], ...process.argv.slice(3).map(Number)];
const KIRBY = 0x02020EE0, LEVEL = 0x02023530;

// Rooms that no door of another room leads to: [room, x, y]. The other numbers stand for no room.
function others(c, known) {
    const out = [];
    for (const r of [415, 803, 909, 910, 911, 912, 913, 914, 915, 916, 918, 919, 950, 951, 955, 956, 957, 969]) if (!known.has(r)) out.push([r, 7, 5]);
    return out;
}

(async () => {
    const c = await Wide.open(1), keys = [0, 0, 0, 0], list = new Map(), bad = [], n = () => c.frame(keys, 0, 0);
    let frames = 0, max = 0, small = 0, table = 0, seenRooms = 0, shaken = 0;
    for (const d of doors(c)) if (!list.has(d[0])) list.set(d[0], d);
    for (const d of others(c, list)) list.set(d[0], d);
    c.start(1, 0, 1);
    for (let i = 0; i < 60; i++) n();
    const start = c.save();
    const look = (room, what) => {
        const p = c.picture();
        frames++;
        if (p.reason !== 'ok' || p.width !== 400 || p.height !== 240) bad.push(`${room} ${what}: ${p.reason} ${p.width}x${p.height}`);
        // Some objects open a screen of their own on background 2.
        else if (c.m._WideTestHud() === 1 && !c.m._WideTestIsRoom() && !(c.u16(c.m._PpuPortCapture()) & 0x400)) bad.push(`${room} ${what}: not drawn as a room, ${c.stats().why.join(' ')}, ${c.stats().wrong}`);
        return p;
    };
    // Around the room: cells that no place in the room has, and pixels of the empty colour.
    const around = (room, what, p) => {
        const m = c.m.HEAPU16, bg = LEVEL + 0x100, w = c.u16(bg + 0x14), h = c.u16(bg + 0x16), map = c.u32(bg + 0x10) >> 1, own = new Set();
        const x0 = (c.u16(bg + 0x30) << 16 >> 16) - p.left, y0 = (c.u16(bg + 0x32) << 16 >> 16) - p.top;
        if (x0 >= 0 && y0 >= 0 && x0 + 400 <= w * 8) return;
        small++;
        for (let i = 0; i < w * h; i++) own.add(m[map + i] & ~0x400);
        const sx = x0 >> 3, sy = y0 >> 3, pieces = c.m._WideTestPieces();
        table += pieces ? 1 : 0;
        for (let r = 0; r < 31; r++) for (let k = 0; k < 51; k++) {
            const x = sx + k, y = sy + r, e = m[(c.m._WideTestRoomCells() >> 1) + r * 52 + k];
            if (x * 8 >= x0 + 400 || y * 8 >= y0 + 240 || y >= h - 4) continue;
            // Pieces may show open sky, but not around a room that has none.
            if (pieces ? !e && !own.has(0) : !own.has(e & ~0x400)) { bad.push(`${room} ${what}: cell ${x},${y} is ${e.toString(16)}`); return; }
        }
        const empty = m[0x05000000 >> 1] & 0x7fff, count = [0, 0], all = [0, 0];
        for (let y = 0; y < 240; y += 2) for (let x = 0; x < 400; x += 2) {
            const inside = x0 + x >= 0 && x0 + x < w * 8 && y0 + y >= 0 ? 1 : 0;
            all[inside]++;
            count[inside] += (m[(p.pixels >> 1) + y * 400 + x] & 0x7fff) === empty;
        }
        if (all[0] && count[0] / all[0] > count[1] / all[1] + 0.25) bad.push(`${room} ${what}: ${Math.round(100 * count[0] / all[0])}% empty around, ${Math.round(100 * count[1] / all[1])}% inside`);
    };
    for (const [room, d] of [...list].filter((x, i) => i % parts === part)) {
        let tries = 0;
        c.load(start);
        c.m.HEAPU8[KIRBY + 0x100] = 6; // health
        while (!c.m._NodeWarp(0, ...d) && tries++ < 600) { n(); look(room, 'before the door'); }
        for (tries = 0; c.room() !== room && tries < 300; tries++) { n(); look(room, 'on the way'); }
        if (c.room() !== room) { bad.push(`${room}: not reached`); continue; }
        c.m._WideTestWorld(0);
        for (let i = 0; i < 50; i++) { n(); look(room, `frame ${i}`); }
        seenRooms++;
        const w = c.u16(LEVEL + 0xBC), h = c.u16(LEVEL + 0xBE), seen = new Set();
        for (let place = 0; place < 9 && c.room() === room; place++) {
            // The game's own camera follows the Kirby, so put it somewhere and wait.
            const x = 128 + (w - 256) * [0, 1, 2, 0, 1, 2, 0, 1, 2][place] / 2, y = 88 + (h - 208) * Math.floor(place / 3) / 2;
            for (let i = 0; i < 12 && c.room() === room; i++) {
                c.m.HEAPU32[KIRBY + 0x40 >> 2] = x * 256;
                c.m.HEAPU32[KIRBY + 0x44 >> 2] = y * 256;
                c.m.HEAPU8[KIRBY + 0x100] = 6;
                c.m._WideTestWorld(i >= 6 && i % 2 ? 1 : 0);
                n();
                look(room, `place ${place}`);
                if (!c.m._WideTestIsRoom()) continue;
                const r = c.m._WideTestRoom();
                if (r > 0) bad.push(`${room} place ${place}: room layer, ${r} pixels`);
                if (i >= 6 && i % 2) {
                    let v = c.compare();
                    // While the picture shakes, the original shows a little of the room's outermost tile, and
                    // there objects are behind the ground already. Without that nothing may differ.
                    const sx = c.u16(LEVEL + 0x130), sy = c.u16(LEVEL + 0x132);
                    if (v.n && (sx < 8 || sy < 8 || sx + 240 > w - 8)) {
                        shaken++;
                        c.m._WideTestWalls(0);
                        c.m._WideTestRedraw();
                        v = c.compare();
                        c.m._WideTestWalls(1);
                    }
                    if (v.n) bad.push(`${room} place ${place}: ${v.n} pixels differ, first at ${v.x},${v.y}`);
                }
            }
            const at = [c.u32(LEVEL + 12), c.u32(LEVEL + 16)].join();
            if (seen.has(at)) continue;
            seen.add(at);
            c.m._WideTestWorld(0);
            n();
            const p = look(room, `place ${place}`);
            if (c.m._WideTestIsRoom()) around(room, `place ${place}`, p);
            if (dir) c.write(`${dir}/r${String(room).padStart(3, '0')}_${place}.ppm`, p.pixels, p.width, p.height, 400);
        }
        max = Math.max(max, seen.size);
    }
    // In and out of the same doors again and again, as soon as the game allows it.
    let doorsUsed = 0;
    if (part === 0) {
        c.load(start);
        const pairs = [[141, 142], [142, 143], [101, 102], [191, 194], [910, 912], [919, 803]];
        for (const pair of pairs) for (let i = 0; i < 24; i++) {
            const d = list.get(pair[i & 1]);
            for (let t = 0; t < 400 && !c.m._NodeWarp(0, ...d); t++) { n(); look(d[0], 'door'); }
            for (let t = 0; t < 400 && c.room() !== d[0]; t++) { n(); look(d[0], 'door'); }
            doorsUsed += c.room() === d[0];
            c.m.HEAPU8[KIRBY + 0x100] = 6;
        }
    }
    const s = c.stats(), rooms = new Set(bad.map((b) => b.split(/[ :]/)[0]));
    console.log(`${list.size} rooms, part ${part + 1} of ${parts}: ${seenRooms} reached, ${frames} frames, up to ${max} places each, ${small} places with something around the room, ${table} of them with pieces of other rooms, ${doorsUsed} quick doors, ${shaken} places compared without the ground in front`);
    console.log('  sprites outside the original view', s.culled, 'of', s.sprites, 'with tiles from ROM', s.fromRom, 'doubts', s.why.join(' '));
    console.log(bad.length ? `FAIL in ${rooms.size} rooms\n` + bad.filter((b, i) => i < 10 || b.split(/[ :]/)[0] !== bad[i - 1].split(/[ :]/)[0]).slice(0, 60).join('\n') : 'ok');
    process.exit(bad.length ? 1 : 0);
})();
