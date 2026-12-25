// Plays the game under node with made-up button presses.
//   node play.js MODULE ROM FRAMES LOG [RECORDS | reference]
// LOG gets a hash of the picture and the port's own memory hashes for every frame, so that two
// builds can be compared. RECORDS gets frames in the format of record.h: every 25th, and each
// one whose display set-up has not been seen before. "reference" draws with the old renderer.
const fs = require('fs');
const [, , modulePath, romPath, framesArg, log, out] = process.argv;
const FRAMES = Number(framesArg);
const LINE = 104, LINES = 160 * LINE;

let frame = 0, game, records = 0;
const fd = out && out !== 'reference' ? fs.openSync(out, 'w') : -1;
const seen = new Set();
const lines = [];
const say = console.log;
console.log = console.error = (...a) => { lines.push(a.join(' ')); }; // the port logs through these

// Buttons. SEED=1 gets through the menus, then runs about, mostly to the right. Other seeds
// wander through the menus too, open the pause screens more often and try more doors. SEED=0
// presses nothing, for the intro; SEED=100 to 102 play one of the
// three sub-games.
const SEED = Number(process.env.SEED || 1);
let s = 12344 + SEED;
const rnd = (n) => { s = (Math.imul(s, 1103515245) + 12345) >>> 0; return (s >>> 8) % n; };
let held = 0, until = 0;
function keys() {
    if (SEED === 0) return 0;
    if (SEED >= 100 && frame >= 165) {
        // Choose the file, go down to the sub-games, enter, go down to one of them, start it.
        const taps = [[200, 1], [320, 0x80], [380, 1], [440, SEED > 100 ? 0x80 : 0], [470, SEED > 101 ? 0x80 : 0], [520, 1]];
        if (frame < 600) return (taps.find(([at]) => frame >= at && frame < at + 4) || [0, 0])[1];
        if (frame < until) return held;
        held = held ? 0 : [1, 1, 1, 1, 0x80, 0x10, 0x20, 0x40][rnd(8)];
        until = frame + 4 + rnd(16);
        return held;
    }
    if (frame < (SEED === 1 ? 2400 : 900)) return frame % 12 < 3 ? (frame % 240 < 12 ? 8 : 1) : 0;
    if (frame < until) return held;
    if (SEED > 1 && (frame < 3000 || rnd(12) === 0)) { // short taps, as in a menu
        held = held ? 0 : [1, 1, 1, 8, 0x40, 0x80, 0x10, 0x20, 0x100, 0x200, 2][rnd(11)];
        until = frame + 4 + rnd(12);
        return held;
    }
    const way = [0x10, 0x10, 0x10, 0x20, 0x40, SEED > 1 ? 0x40 : 0x80, 0][rnd(7)];
    held = way | [0, 0, 1, 2, 3, 1][rnd(6)] | (rnd(SEED > 1 ? 25 : 60) === 0 ? 8 : 0);
    until = frame + 4 + rnd(50);
    return held;
}

function hash(b) {
    let h = 2166136261;
    for (let i = 0; i < b.length; i++) h = Math.imul(h ^ b[i], 16777619);
    return (h >>> 0).toString(16);
}

function finish() {
    fs.writeFileSync(log, lines.join('\n') + '\n');
    if (fd >= 0) {
        const p = game._malloc(8);
        game._PpuPortCounts(p, p + 4);
        say(`${records} frames recorded; ${game.HEAPU32[p >> 2]} drawn from a capture, ` +
            `${game.HEAPU32[(p >> 2) + 1]} line by line`);
        fs.closeSync(fd);
    }
    process.exit(0);
}

global.requestAnimationFrame = (cb) => setImmediate(cb);
let romIn;
game = {
    portRomReady: new Promise((r) => { romIn = r; }),
    portAudioRate: 0,
    arguments: [], // they would shift the game's stack, whose addresses end up in its memory
    print: (t) => { lines.push(t); },
    printErr: (t) => { lines.push(t); },
    onCapture(c, vram) {
        const b = game.HEAPU8.buffer;
        const first = new Uint16Array(b, c, 44), last = new Uint16Array(b, c + 100 * LINE, 44);
        // Display control, layer set-up, windows and blending, but not the scrolling.
        const pick = (a) => [0, 4, 5, 6, 7, 36, 37, 40, 41, 42].map((i) => a[i]).join();
        const kind = pick(first) + '/' + (pick(last) === pick(first) && last[8] === first[8] && last[12] === first[12]);
        if (fd < 0 || (frame % 25 && seen.has(kind))) return;
        seen.add(kind);
        const io = Buffer.alloc(160 * 88);
        for (let y = 0; y < 160; y++) Buffer.from(b, c + y * LINE, 88).copy(io, y * 88);
        const n = Buffer.alloc(4);
        n.writeUInt32LE(frame);
        fs.writeSync(fd, Buffer.concat([n, io, Buffer.from(b, c + LINES, 2048), Buffer.from(b, vram, 0x18000)]));
        records++;
    },
    portPresent(ptr, w, h) {
        lines.push(`f ${frame} ${hash(game.HEAPU8.subarray(ptr, ptr + w * h * 4))}`);
        game._PortSetKeys(keys());
        if (++frame >= FRAMES) finish();
    },
    onRuntimeInitialized() {
        const rom = fs.readFileSync(romPath);
        game.HEAPU8.set(rom, 0x08000000);
        if (out === 'reference') game._UseReference();
        game._PortSetStateTrace(1);
        game._PortRomLoaded(rom.length);
        romIn();
    },
};
require(require('path').resolve(modulePath))(game).catch((e) => { say(e); process.exit(1); });
