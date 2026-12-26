// How much of what stands around the original screen is a copy that can be seen? Two numbers in pixels:
//   mirror: what is the mirror image, at one of the four old borders, of the picture on the other side
//   piece:  the largest piece that stands there and in the original screen or elsewhere, moved or mirrored
// Only blocks of 8x8 pixels with something to see in them count; plain and dithered ones do not.
//   node port/ppu/test/screens_copies.js     for one frame of each screen; screens.js uses copies(), too
'use strict';
const W = 400, H = 240, X0 = 80, Y0 = 40;

// px: W * H colours, one number each
function copies(px, vivid) {
    const at = new Map(), votes = new Map(), power = [];
    const M = 0x01000193;
    const block = (x, y, dx, dy) => { let h = 0x811c9dc5; for (let b = 0; b < 8; b++) for (let a = 0; a < 8; a++) h = Math.imul(h ^ px[(dy > 0 ? y + b : y + 7 - b) * W + (dx > 0 ? x + a : x + 7 - a)], M); return h >>> 0; };
    const level = (c) => (c >> 16 & 255) * 0.3 + (c >> 8 & 255) * 0.6 + (c & 255) * 0.1;
    const seen = (x, y) => { // something to see: calm means after a blur of 4x4
        const m = [0, 0, 0, 0]; for (let b = 0; b < 8; b++) for (let a = 0; a < 8; a++) m[(b >> 2) * 2 + (a >> 2)] += level(px[(y + b) * W + x + a]) / 16;
        return Math.max(...m) - Math.min(...m) > (vivid || 14);
    };
    const inside = (x, y) => x >= X0 && x + 8 <= X0 + 240 && y >= Y0 && y + 8 <= Y0 + 160;
    for (let y = 0; y + 8 <= H; y++) for (let x = 0; x + 8 <= W; x++) {
        if (!inside(x, y) || !seen(x, y)) continue;
        const h = block(x, y, 1, 1); let l = at.get(h); if (!l) at.set(h, l = []); if (l.length < 12) l.push(x, y);
    }
    let blocks = 0;
    for (let y = 0; y + 8 <= H; y += 4) for (let x = 0; x + 8 <= W; x += 4) {
        if (x + 8 > X0 && x < X0 + 240 && y + 8 > Y0 && y < Y0 + 160 || !seen(x, y)) continue;
        blocks++;
        for (let how = 0; how < 4; how++) {
            const l = at.get(block(x, y, how & 1 ? -1 : 1, how & 2 ? -1 : 1));
            for (let i = 0; l && i < l.length; i += 2) { // mirrored: the sum of both places is the same for the whole piece
                const k = `${how} ${how & 1 ? l[i] + x + 7 : x - l[i]} ${how & 2 ? l[i + 1] + y + 7 : y - l[i + 1]}`;
                votes.set(k, (votes.get(k) || 0) + 16);
            }
        }
    }
    let mirror = 0, piece = 0, which = '';
    for (const [k, n] of votes) {
        const [how, a, b] = k.split(' ').map(Number);
        const edgeX = Math.abs(a - (2 * X0 - 1)) < 3 || Math.abs(a - (2 * (X0 + 240) - 1)) < 3 || Math.abs(a - (2 * (X0 + 256) - 1)) < 3;
        const edgeY = Math.abs(b - (2 * Y0 - 1)) < 3 || Math.abs(b - (2 * (Y0 + 160) - 1)) < 3 || Math.abs(b - (2 * (Y0 + 176) - 1)) < 3;
        if (how === 1 && edgeX && !b || how === 2 && edgeY && !a || how === 3 && edgeX && edgeY) mirror += n;
        if (n > piece) piece = n, which = k;
    }
    return { mirror, piece, which, seen: blocks * 16 };
}
const colours = (rgb) => { const o = new Int32Array(rgb.length / 3); for (let i = 0; i < o.length; i++) o[i] = rgb[i * 3] << 16 | rgb[i * 3 + 1] << 8 | rgb[i * 3 + 2]; return o; };

// name: part, frame
const FRAMES = {
    title: ['menu1', 160], 'file select': ['menu8', 330], 'transmitting': ['menu1', 1200], 'film: sky': ['idle', 1500], 'film: tunnel': ['idle', 1850], 'film: clouds': ['idle', 2500], 'film: meadow': ['idle', 3050],
    'mirror shards': ['scene1', 460], 'new mirror': ['scene9', 460], 'ending: air': ['ending1', 5550], 'the end': ['ending3', 10750], 'area 1': ['menu13', 1646], 'world map': ['menu13', 3850],
    'boss endurance': ['endurance', 720], 'crackity hack': ['menu8', 2100], 'wave ride': ['ride', 1600], 'arena': ['menu8', 2560], 'dining room': ['menu2', 1100],
};
module.exports = { copies, colours, FRAMES };
if (require.main === module) (async () => {
    if (process.argv[2] === '--one') {
        const [part, frame] = FRAMES[process.argv[3]], p = require('./screens.js').PARTS[part], c = await p.open();
        for (let f = 0; f <= frame; f++) { if (p.before) p.before(c, f); c.frame([p.keys(f), 0, 0, 0], p.cpu || 0, f + 3 > frame ? 0 : 1); }
        const q = c.picture(), r = copies(colours(c.rgb(q.pixels, W, H, q.stride)));
        console.log(process.argv[3].padEnd(16), String(r.mirror).padStart(6), String(r.piece).padStart(6), '  of', r.seen, ' ', r.which);
        process.exit(0);
    }
    console.log('screen           mirror  piece');
    for (const n of Object.keys(FRAMES)) process.stdout.write(require('child_process').execFileSync(process.execPath, [__filename, '--one', n]));
})();
