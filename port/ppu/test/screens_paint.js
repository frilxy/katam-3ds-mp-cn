// Draws what no piece of the artwork can go on with: the other half of a cloud or a star, a sky whose shades run
// in arcs. The shapes are made here, from circles, arcs and polygons; the table gets palette numbers for them.
// screens_fill.js calls PAINT[name] after it has found the places for the rest.
'use strict';

const rgb = (c) => [(c & 31) * 255 / 31, (c >> 5 & 31) * 255 / 31, (c >> 10 & 31) * 255 / 31];
const clamp = (v, a = 0, b = 1) => v < a ? a : v > b ? b : v;
const smooth = (v) => { v = clamp(v); return v * v * (3 - 2 * v); };
const mix = (a, b, t) => [a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t];
// How much of the second of two colours a pixel of the original's dither patterns needs: a grid of 2x2.
const GRID = [[0.2, 0.7], [0.95, 0.45]];
const second = (x, y, t) => t > GRID[y & 1][x & 1];
const GRID4 = [[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]].map((r) => r.map((v) => (v + 0.5) / 16 - 0.5));

// All coordinates are those of the artwork; 0, 0 is its upper left pixel.
class Paint {
    // src: { w, h, px, pal }; label: a Uint16Array of places, piece: [source, flip, dx, dy, edge]
    constructor(src, W, H, ox, oy, fixed, label, piece) {
        Object.assign(this, { src, W, H, ox, oy, fixed: fixed.slice(), label, piece });
        this.number = new Map(piece.map((p, i) => [p.join(), i]).slice(1)); // 0 is the hole: nothing is drawn
        this.pal = src.pal.map(rgb);
        this.ink = null;
    }
    // The part of the artwork that the tiles draw. What is given up of it stays as it is until something is drawn there.
    // all: also what the search had given up before.
    hole(x, y, w, h, all = true) {
        const old = this.fixed;
        this.each((a, b) => { // places that count from the old hole's edge
            const n = this.label[(b + this.oy) * this.W + a + this.ox], k = this.piece[n][4];
            if (k && k < 254) { const [u, v] = this.back(a, b); this.place(a, b, a - u, b - v); }
        });
        this.fixed = [x + this.ox, y + this.oy, w, h];
        for (let b = 0; b < this.src.h; b++) for (let a = 0; a < this.src.w; a++) if (!this.isHole(a, b) && (all || (a + this.ox >= old[0] && b + this.oy >= old[1] && a + this.ox < old[0] + old[2] && b + this.oy < old[1] + old[3]))) this.place(a, b, 0, 0);
    }
    isHole(x, y) { const f = this.fixed; x += this.ox; y += this.oy; return x >= f[0] && y >= f[1] && x < f[0] + f[2] && y < f[1] + f[3]; }
    each(f) { for (let y = -this.oy; y < this.H - this.oy; y++) for (let x = -this.ox; x < this.W - this.ox; x++) if (!this.isHole(x, y)) f(x, y); }
    put(x, y, p) {
        if (this.isHole(x, y)) return; // never the original
        x += this.ox; y += this.oy;
        if (x < 0 || y < 0 || x >= this.W || y >= this.H) return;
        const k = p.join(); let n = this.number.get(k);
        if (n === undefined) { n = this.piece.length; this.piece.push(p); this.number.set(k, n); }
        this.label[y * this.W + x] = n;
    }
    set(x, y, colour) { this.put(x, y, [0, 0, colour, 0, 254]); }
    // The pixel shows the one that is dx to the left of it and dy above it.
    place(x, y, dx, dy, flip = 0) { this.put(x, y, [0, flip, dx + this.ox, dy + this.oy, 0]); }
    art(x, y) { const s = this.src; return x < 0 || y < 0 || x >= s.w || y >= s.h ? -1 : s.px[y * s.w + x]; }
    // What is there now: a palette number.
    at(x, y) {
        if (this.isHole(x, y)) return this.art(x, y);
        const X = x + this.ox, Y = y + this.oy, s = this.src;
        if (X < 0 || Y < 0 || X >= this.W || Y >= this.H) return -1;
        const p = this.piece[this.label[Y * this.W + X]];
        if (p[4] === 254) return p[2];
        let u = X - p[2], v = Y - p[3];
        if (p[4]) return -2;
        if (this.wrapx) u = (u % s.w + s.w) % s.w;
        if (this.wrapy) v = (v % s.h + s.h) % s.h;
        if (p[1] & 1) u = s.w - 1 - u;
        if (p[1] & 2) v = s.h - 1 - v;
        return this.art(u, v);
    }
    // As at(), with every kind of piece.
    show(x, y) { const v = this.at(x, y); return v === -2 ? this.art(...this.back(x, y)) : v; }
    back(x, y) {
        const X = x + this.ox, Y = y + this.oy, f = this.fixed, p = this.piece[this.label[Y * this.W + X]], k = p[4];
        let u = x, v2 = y;
        if (k === 255) { const a = x - this.about[0], b = y - this.about[1]; u = this.about[0] + (a * p[2] - b * p[3] + 128 >> 8); v2 = this.about[1] + (a * p[3] + b * p[2] + 128 >> 8); }
        else {
            if (X < f[0]) u = f[0] - this.ox + ((f[0] - 1 - X) * k >> 4); else if (X >= f[0] + f[2]) u = f[0] + f[2] - 1 - this.ox - ((X - f[0] - f[2]) * k >> 4);
            if (Y < f[1]) v2 = f[1] - this.oy + ((f[1] - 1 - Y) * k >> 4); else if (Y >= f[1] + f[3]) v2 = f[1] + f[3] - 1 - this.oy - ((Y - f[1] - f[3]) * k >> 4);
        }
        return [u, v2];
    }
    // Leaves out the pieces that nothing shows any more.
    pack() {
        const to = new Map([[0, 0]]), piece = [this.piece[0]];
        for (let i = 0; i < this.label.length; i++) { const n = this.label[i]; if (!to.has(n)) to.set(n, piece.length), piece.push(this.piece[n]); this.label[i] = to.get(n); }
        this.piece = piece;
    }
    // Colours that are drawn as such are put into the nearest one of `from`, with a little dither between two.
    nearest(c, from, x, y, dither = 10) {
        const d = GRID4[y & 3][x & 3] * dither; let best = 1e9, n = from[0];
        for (const i of from) {
            const p = this.pal[i], a = p[0] - c[0] - d, b = p[1] - c[1] - d, e = p[2] - c[2] - d, q = a * a + b * b * 1.5 + e * e * 0.8;
            if (q < best) best = q, n = i;
        }
        return n;
    }
    // f(x, y): a colour, or [colour, how much of it], or null
    shade(from, f, dither) {
        this.each((x, y) => {
            let c = f(x, y); if (!c) return;
            if (Array.isArray(c[0])) {
                if (c[1] <= 0.02) return;
                if (c[1] < 0.98) { const o = this.show(x, y); c = o < 0 ? c[0] : mix(this.pal[o], c[0], c[1]); } else c = c[0];
            }
            this.set(x, y, this.nearest(c, from, x, y, dither));
        });
    }
    // The original's own pixel at its own place, in the hole or beside it
    own(x, y) {
        if (this.isHole(x, y)) return true;
        const X = x + this.ox, Y = y + this.oy; if (X < 0 || Y < 0 || X >= this.W || Y >= this.H) return false;
        const p = this.piece[this.label[Y * this.W + X]]; return p[4] === 0 && !p[1] && p[2] === this.ox && p[3] === this.oy && this.art(x, y) >= 0;
    }
    // What was drawn takes over the shade of the artwork where the two meet, and loses it again over `reach` pixels.
    melt(reach, where = () => true, dither = 6) {
        const W = this.W, H = this.H, seam = [], mean = (x, y, dx, dy, own) => { // three pixels away from the line
            const c = [0, 0, 0]; let n = 0;
            for (let i = 0; i < 3; i++) { const u = x + dx * i, v = y + dy * i, k = this.own(u, v) === own ? this.show(u, v) : -1; if (k < 0) break; for (let j = 0; j < 3; j++) c[j] += this.pal[k][j]; n++; }
            return n ? c.map((v) => v / n) : null;
        };
        for (let y = -this.oy; y < H - this.oy; y++) for (let x = -this.ox; x < W - this.ox; x++) {
            if (this.own(x, y) || !where(x, y)) continue;
            for (const [dx, dy] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) if (this.own(x + dx, y + dy)) {
                const a = mean(x + dx, y + dy, dx, dy, true), b = mean(x, y, -dx, -dy, false);
                if (a && b) seam.push([x + dx / 2, y + dy / 2, a[0] - b[0], a[1] - b[1], a[2] - b[2]]);
            }
        }
        const to = [];
        this.each((x, y) => {
            if (this.own(x, y) || !where(x, y)) return;
            let near = 1e9; for (const s of seam) near = Math.min(near, Math.hypot(s[0] - x, s[1] - y));
            if (near > reach) return;
            const wide = 0.7 + near * 0.6, c = [0, 0, 0]; let sum = 0;
            for (const s of seam) { const d = Math.hypot(s[0] - x, s[1] - y); if (d > near + wide * 3) continue; const w = Math.exp(-(d * d - near * near) / (2 * wide * wide)); sum += w; c[0] += s[2] * w; c[1] += s[3] * w; c[2] += s[4] * w; }
            const t = (1 - smooth(near / reach)) / sum, o = this.pal[this.show(x, y)];
            if (Math.abs(c[0] * t) + Math.abs(c[1] * t) + Math.abs(c[2] * t) > 3) to.push([x, y, o.map((v, i) => clamp(v + c[i] * t, 0, 255))]);
        });
        for (const [x, y, c] of to) this.set(x, y, this.nearest(c, this.colours(), x, y, dither));
    }
    // All colours that the artwork shows, without the first one of each palette.
    colours() { return this.used || (this.used = [...new Set(this.src.px)].filter((i) => i)); }
    // A cloud: a heap of circles with a soft edge; ramp: [depth, colour] from the edge inwards; or a function of depth, x, y
    cloud(list, ramp, soft = 1, where = null) {
        const deep = heap(list), f = typeof ramp === 'function' ? ramp : (d) => along(ramp, d);
        this.shade(this.colours(), (x, y) => { const d = where && !where(x, y) ? -99 : deep(x + 0.5, y + 0.5); return d < -soft ? null : [f(Math.max(d, 0), x, y), clamp(d / soft / 2 + 0.5)]; }, 5);
    }
    // One puff of a cloud, lit from above at the left
    puff(x, y, r, light, dark, soft = 1.5, much = 1) {
        this.shade(this.colours(), (a, b) => {
            const u = a + 0.5 - x, v = (b + 0.5 - y) * 1.12, d = r - Math.hypot(u, v); if (d < -soft) return null;
            return [mix(light, dark, smooth((u * 0.35 + v) / r * 0.62 + 0.42) * much), clamp(d / soft / 2 + 0.5)];
        }, 6);
    }
    // Clouds as in the picture at the end: white along their upper edge, blue in uneven patches further below.
    bank(list, dark, { high = 26, much = 1, seed = 0, soft = 1.2, patch = 0.55 } = {}) {
        const deep = heap(list.map(([x, y, r]) => [x, y, r]));
        this.shade(this.colours(), (a, b) => {
            const x = a + 0.5, y = b + 0.5, d = deep(x, y); if (d < -soft) return null;
            let top = 1e9; for (const [u, v, r] of list) if (Math.abs(x - u) < r) top = Math.min(top, v - Math.sqrt(r * r - (x - u) * (x - u)));
            const n = noise(x / 19 + seed, y / 9 + seed * 3) * 0.7 + noise(x / 7 + seed, y / 5) * 0.3;
            const s = smooth((y - top - 5) / high) * (1 - patch) + smooth((y - top - 3) / 9) * patch * smooth(n * 1.6 + 0.35);
            return [mix([255, 255, 255], dark, clamp(s) * much), clamp(d / soft / 2 + 0.5)];
        }, 2.5);
    }
    // Clouds as on the area maps: circles in one colour
    flat(list, colour, where = () => true) { const deep = heap(list); this.each((x, y) => { if (where(x, y) && deep(x + 0.5, y + 0.5) > 0) this.set(x, y, colour); }); }
    // Three ways to give a straight join a shape. All count in pixels of the wide picture's canvas: the line stands
    // before column (up) or row `at`, from `from` to `to`; side 1: what is drawn anew is behind it, -1: before it.
    // The colour of each pixel is the one that stands across the line in the same row or column.
    across(up, at, from, to, side, deep, f) {
        const get = (d, i) => { const a = side > 0 ? at + d : at - 1 - d; return up ? [a - this.ox, i - this.oy] : [i - this.ox, a - this.oy]; }, todo = [];
        for (let i = from; i < to; i++) { const c = this.show(...get(-1, i)); for (let d = 0; d < deep; d++) if (c >= 0 && f(d + 0.5, i + 0.5)) todo.push([...get(d, i), c]); }
        for (const t of todo) this.set(...t);
    }
    // round: circles [middle, radius] that end at the line stay, the rest between them goes
    round(up, at, side, list) {
        this.across(up, at, Math.min(...list.map((c) => c[0] - c[1])) | 0, Math.ceil(Math.max(...list.map((c) => c[0] + c[1]))), side, 14, (d, i) => {
            const n = list.reduce((a, b) => Math.abs(b[0] - i) < Math.abs(a[0] - i) ? b : a), w = n[1] * n[1] - (i - n[0]) * (i - n[0]);
            return !list.some(([m, r]) => Math.hypot(i - m, d - r) < r) && (w <= 0 || d < n[1]);
        });
    }
    // swell: what stands at the other side grows over the line, with circles [middle, radius, how far they stand out]
    swell(up, at, side, list) {
        this.across(up, at, Math.min(...list.map((c) => c[0] - c[1])) | 0, Math.ceil(Math.max(...list.map((c) => c[0] + c[1]))), side, 24, (d, i) => list.some(([m, r, out]) => Math.hypot(i - m, d - out + r) < r));
    }
    // slant: the line gets a slope
    slant(up, at, from, to, slope) {
        const m = (from + to) / 2;
        for (const side of [1, -1]) this.across(up, at, from, to, side, 14, (d, i) => d < (i - m) * slope * side);
    }
    // A star with n points
    star(x, y, r, colour, turn = 0, n = 5, inner = 0.45) {
        const q = []; for (let i = 0; i < n * 2; i++) { const a = turn + i * Math.PI / n - Math.PI / 2, l = i & 1 ? r * inner : r; q.push([x + Math.cos(a) * l, y + Math.sin(a) * l]); }
        this.poly(q, colour);
    }
    poly(q, colour, from) {
        const inside = (a, b) => { let c = false; for (let i = 0, j = q.length - 1; i < q.length; j = i++) if ((q[i][1] > b) !== (q[j][1] > b) && a < (q[j][0] - q[i][0]) * (b - q[i][1]) / (q[j][1] - q[i][1]) + q[i][0]) c = !c; return c; };
        const x0 = Math.min(...q.map((a) => a[0])) - 1, x1 = Math.max(...q.map((a) => a[0])) + 1, y0 = Math.min(...q.map((a) => a[1])) - 1, y1 = Math.max(...q.map((a) => a[1])) + 1;
        if (typeof colour === 'number') { this.each((x, y) => { if (x >= x0 && x <= x1 && y >= y0 && y <= y1 && inside(x + 0.5, y + 0.5)) this.set(x, y, colour); }); return; }
        this.shade(from || this.colours(), (x, y) => {
            if (x < x0 || x > x1 || y < y0 || y > y1) return null;
            let n = 0; for (const b of [0.17, 0.5, 0.83]) for (const a of [0.17, 0.5, 0.83]) n += inside(x + a, y + b);
            return n ? [colour, n / 9] : null;
        }, 0);
    }
    // Things in these colours that stand alone in a part of the artwork: [x, y, w, h], from left to right
    things(only, x0, y0, w, h) {
        const seen = new Set(), out = [];
        for (let x = x0; x < x0 + w; x++) for (let y = y0; y < y0 + h; y++) {
            if (seen.has(y * 4096 + x) || !only.includes(this.art(x, y))) continue;
            const todo = [[x, y]], b = [x, y, x, y]; seen.add(y * 4096 + x);
            while (todo.length) {
                const [u, v] = todo.pop(); b[0] = Math.min(b[0], u); b[1] = Math.min(b[1], v); b[2] = Math.max(b[2], u); b[3] = Math.max(b[3], v);
                for (let e = -1; e < 2; e++) for (let d = -1; d < 2; d++) { const k = (v + e) * 4096 + u + d; if (!seen.has(k) && only.includes(this.art(u + d, v + e))) seen.add(k), todo.push([u + d, v + e]); }
            }
            out.push([b[0], b[1], b[2] - b[0] + 1, b[3] - b[1] + 1]);
        }
        return out;
    }
    // Small drawings of the artwork again: x0, y0, w, h with the colours in `only`, at x, y
    stamp(x0, y0, w, h, x, y, only, back = false) {
        for (let b = 0; b < h; b++) for (let a = 0; a < w; a++) {
            const u = back ? x0 + w - 1 - a : x0 + a; // mirrored: place() counts from the other side
            if (only.includes(this.art(u, y0 + b))) this.put(x + a, y + b, back ? [0, 1, x + a - (this.src.w - 1 - u) + this.ox, y - y0 + this.oy, 0] : [0, 0, x - x0 + this.ox, y - y0 + this.oy, 0]);
        }
    }
}
// How deep x, y is inside of a heap of circles [x, y, r]; negative: outside
const heap = (list) => (x, y) => { let d = -1e9; for (const [a, b, r] of list) { const e = r - Math.hypot(x - a, y - b); if (e > d) d = e; } return d; };

// Slow, smooth noise, -1 to 1
const hash = (x, y) => { let h = Math.imul(x, 374761393) + Math.imul(y, 668265263) | 0; h = Math.imul(h ^ h >>> 13, 1274126177); return ((h ^ h >>> 16) >>> 0) / 2147483648 - 1; };
const noise = (x, y) => { const a = Math.floor(x), b = Math.floor(y), u = smooth(x - a), v = smooth(y - b), l = (p, q, t) => p + (q - p) * t; return l(l(hash(a, b), hash(a + 1, b), u), l(hash(a, b + 1), hash(a + 1, b + 1), u), v); };

const along = (ramp, v) => { // [at, [r, g, b] of 31]...
    let i = 1; while (i < ramp.length - 1 && ramp[i][0] < v) i++;
    const [a, b] = [ramp[i - 1], ramp[i]], t = clamp((v - a[0]) / (b[0] - a[0]));
    return mix(a[1], b[1], t).map((c) => c * 255 / 31);
};

const WORLD_STARS = [ // which one of the original's, and where
    [2, 158, -31], [0, 181, -52], [1, 176, -17], [4, 199, -26], [5, 214, -49], [3, 221, -14], [6, 236, -33], [9, 251, -55], [0, 249, -17], [8, 268, -38], [2, 289, -57],
    [7, 283, -21], [12, 306, -36], [4, 313, -9], [9, 293, 2], [1, 270, 7], [0, 281, 27], [11, 304, 31], [6, 265, 41], [3, 289, 52], [8, 314, 60], [5, 271, 67], [10, 296, 78], [12, 266, 88], [0, 311, 88],
];

const PAINT = {
    // The sky of the world map. The original's night has rings around a point at its right border; the bands of dusk
    // around it are arcs, too: upright where the upper border cuts them, level at the right border.
    world(p) {
        const X = 255.5, Y = -0.5;
        const arc = (a, b) => (x, y) => { const dx = x - X, dy = y - Y, r = Math.hypot(dx, dy) || 1, e = Math.hypot(dx / a, dy / b); return e ? r - r / e : -99; };
        const bands = [ // from the outside to the inside: distance, how wide the dither is, colour inside
            [arc(255.5 - 88, 134), 5, 0x8c], [arc(255.5 - 112, 119), 5, 0xa2], [arc(255.5 - 135, 103.5), 5, 0xa3],
        ];
        const ring = (r) => (x, y) => Math.hypot(x - X, y - Y) - r;
        const night = [[ring(63.5), 0xa4], [ring(47.5), 0xa5]];
        // Daylight: bright above the line at the left border, which sinks slowly to the side.
        const day = (x, y) => { const dx = x < 0 ? x / 230 : x / 78, dy = y < 0 ? y / 88 : y / 112; const e = Math.hypot(dx, dy), r = Math.hypot(x, y) || 1; return e ? r - r / e : -99; };
        const far = (x, y) => Math.max(-x, -y, x - 255, 0);
        p.each((x, y) => {
            let c = 0x8b;
            const wide = (w) => w * (1 + far(x, y) / 26);
            const d = day(x, y), w0 = wide(5);
            if (!second(x, y, d / w0 / 2 + 0.5)) c = 0x8a;
            for (const [f, w, n] of bands) if (second(x, y, 0.5 - f(x, y) / wide(w) / 2)) c = n;
            for (const [f, n] of night) if (f(x, y) < 0) c = n;
            p.set(x, y, c);
        });
        // The cloud: its white goes on over the rays, with a paler edge below and at the right.
        const line = (x0, y0, x1, y1) => (x, y) => (x1 - x0) * (y - y0) - (y1 - y0) * (x - x0) >= 0; // below or left of it
        const spike = (q, c) => { const f = [line(...q[0], ...q[2]), line(...q[2], ...q[1])]; p.each((x, y) => { if (x >= Math.min(q[0][0], q[1][0]) && x <= q[2][0] && f[0](x, y) && f[1](x, y)) p.set(x, y, c); }); };
        p.each((x, y) => { // the ray that the left border cuts
            const v = y - 0.6 * x; if (x >= 0 || y < 0) return;
            if (v >= 49.6 && v < 58.6) p.set(x, y, 0x88); else if (v >= 58.6 && v < 63.6) p.set(x, y, 0x87);
        });
        spike([[-64, 40], [-60, 56], [-20, 72]], 0x87); spike([[-62, 38], [-52, 50], [-16, 71]], 0x88);
        spike([[-90, 30], [-90, 48], [-52, 62]], 0x87); spike([[-90, 26], [-90, 42], [-50, 60]], 0x88);
        const rim = heap([[63, 8, 15], [50, -9, 20], [28, -23, 24], [0, -31, 21], [-34, -22, 26], [-70, -12, 25], [-2, 22, 28], [-31, 23, 28], [-63, 15, 29], [-84, 10, 26], [0, 0, 30], [-30, 0, 30], [30, 0, 30], [48, 6, 20]]);
        const white = heap([[60.5, 6, 13], [47, -12, 18.5], [25, -26, 22], [-3, -34, 18.5], [-37, -25, 24], [-73, -15, 23], [-4, 15.5, 24], [-34, 18, 25], [-67, 10, 25], [-88, 6, 23], [0, 0, 27], [-30, 0, 27], [30, -2, 27], [45, 3, 18]]);
        p.each((x, y) => { if (white(x, y) > 0) p.set(x, y, 0x89); else if (rim(x, y) > 0) p.set(x, y, 0x87); });
        const fold = (a, b, r, h) => p.each((x, y) => { if (y > b && Math.hypot(x - a, y - b) < r && Math.hypot((x - a) * 0.94, y - b + h) > r) p.set(x, y, 0x87); });
        fold(-46, 2, 12, 4); fold(12, -16, 10, 3.5); fold(-20, -14, 7, 3); fold(-66, -4, 6, 2.5);
        // Stars.
        const gold = [0xa6, 0xa7, 0xa8], pale = [0xaa, ...gold], list = p.things(pale, 146, 0, 110, 96);
        for (const [n, x, y] of WORLD_STARS) { const t = list[n % list.length]; p.stamp(...t, x, y, pale); }
    },
    // The lake: near its upper right corner the original's sky is a shade too dark. Beyond the border that would
    // show as a dark star, so the sky is drawn again from the row's own shade; the clouds stay.
    lake(p) {
        p.hole(24, 0, 208, 136, false);
        p.each((x, y) => {
            if (y < 0) { p.set(x, y, 2); return; }
            if (y >= 32) return;
            const cut = x > -72 && x < -56 && y > 24, u = 100 + ((x + 240) % (cut ? 16 : 60)), sum = (i) => p.pal[i][0] + p.pal[i][1] + p.pal[i][2];
            if (sum(p.show(x, y)) < sum(p.art(u, y)) || cut) p.place(x, y, x - u, 0);
        });
        p.each((x, y) => { if (x >= 240 && x < 264 && y >= 14 && y < 60) p.place(x, y, 238, 0); });
        p.melt(24, (x, y) => x >= 240 && y >= 14 && y < 60, 3);
    },
    // The meadow: each row of the sky has one shade, and the cloud at the left border is drawn to its end.
    meadow(p) {
        const sky = Array.from({ length: 96 }, (_, y) => p.art(132, y)), all = (x, y) => sky.slice(Math.max(0, y - 6), y + 7).includes(p.show(x, y));
        const plain = (x, y) => { for (let b = -1; b < 2; b++) for (let a = -2; a < 3; a++) if (!all(x + a, y + b) && p.show(x + a, y + b) >= 0) return false; return true; }, todo = [];
        const cloud = (x, y) => x < 0 && x > -40 && y > 50 && y < 81;
        p.each((x, y) => { if (y < 0 || y < 90 && (cloud(x, y) || plain(x, y))) todo.push([x, y]); });
        for (const [x, y] of todo) p.set(x, y, sky[Math.max(y, 0)]);
        const light = [226, 246, 255], dark = [172, 224, 255], left = (list) => { const e = p.each; p.each = (f) => e.call(p, (x, y) => { if (cloud(x, y)) f(x, y); }); for (const [x, y, r] of list) p.puff(x, y, r, light, dark, 1.2); p.each = e; };
        left([[-30, 80.5, 2.5], [-24, 78.5, 4.5], [-15, 74, 7], [-1, 63, 7.5], [-8, 68, 7.5], [-7, 76, 7], [-1, 73, 8]]);
        p.melt(8, cloud, 3);
    },
    // The sky at the end of the last fight: below the original's rows no second row of clouds that begins at once.
    air(p) {
        for (let Y = p.oy + 160; Y < p.H; Y++) for (let X = 0; X < p.W; X++) {
            const by = X < 46 ? 256 : X >= 302 ? -256 : 0; if (!by) continue;
            const q = p.piece[p.label[Y * p.W + X + by]], x = X - p.ox, y = Y - p.oy;
            if (q[4]) p.set(x, y, p.show(x + by, y)); else p.put(x, y, [0, q[1], q[2] - by, q[3], 0]);
        }
    },
    // The tunnel: its rings go on over the old border, and end there in tufts of different length.
    tunnel(p) {
        const from = p.label.slice(), W = p.src.w, H = p.src.h;
        p.each((x, y) => {
            const a = x + 0.5 - W / 2, b = y + 0.5 - H / 2, f = Math.max(Math.abs(a) / (W / 2), Math.abs(b) / (H / 2)), r = Math.hypot(a, b), deep = r - r / f;
            const t = Math.atan2(b, a); // a tuft is long along the ring and thin across it
            if (deep > 1 + 15 * clamp(noise(t * r / 7 + 50, r / 2.2 + 9) * 0.75 + noise(t * r / 17 + 90, r / 5) * 0.55 - 0.25)) return;
            const k = (2 / f - 1), u = Math.floor(W / 2 + a * k), v = Math.floor(H / 2 + b * k);
            if (p.art(u, v) >= 0) p.place(x, y, x - u, y - v);
        });
    },
    // How to play Wave Ride: stripes, each row in one colour, and stars with a thick white line around them.
    ride(p) {
        const upper = [0x55, 0x5a], lower = [0x62, 0x61]; // the same colours, in the palettes of the upper and the lower rows
        p.each((x, y) => {
            const v = y < 0 ? y + 143 : y >= 144 ? 143 : y, left = y < 0 || v >= 103 && v < 115 || x < 120 && !(v >= 76 && v < 101); // not where the star is
            p.set(x, y, p.art(left ? 0 : 239, v === 19 || v === 20 ? 21 : v));
        });
        const star = (q, line) => {
            const near = (x, y) => { let d = 1e9; for (let i = 0; i < q.length; i++) { const [a, b] = q[i], [c, e] = q[(i + 1) % q.length], u = c - a, v = e - b, t = clamp(((x - a) * u + (y - b) * v) / (u * u + v * v || 1)); d = Math.min(d, Math.hypot(x - a - u * t, y - b - v * t)); } return d; };
            const white = [], gold = [], inside = (a, b) => { let c = false; for (let i = 0, j = q.length - 1; i < q.length; j = i++) if ((q[i][1] > b) !== (q[j][1] > b) && a < (q[j][0] - q[i][0]) * (b - q[i][1]) / (q[j][1] - q[i][1]) + q[i][0]) c = !c; return c; };
            p.each((x, y) => { if (y >= 144) return; const i = inside(x + 0.5, y + 0.5); if (i) gold.push([x, y]); else if (near(x + 0.5, y + 0.5) < line) white.push([x, y]); });
            for (const [x, y] of white) p.set(x, y, (y < 64 ? upper : lower)[0]);
            for (const [x, y] of gold) p.set(x, y, (y < 64 ? upper : lower)[1]);
        };
        const round = (x, y, r, turn) => { const q = []; for (let i = 0; i < 10; i++) { const a = turn + i * Math.PI / 5 - Math.PI / 2, l = i & 1 ? r * 0.5 : r; q.push([x + Math.cos(a) * l, y + Math.sin(a) * l]); } return q; };
        // More of them where there was nothing before, none like the next
        star(round(-52, 44, 24, 0.25), 6); star(round(-46, 128, 17, -0.2), 5); star(round(293, 86, 30, -0.3), 7); star(round(272, 12, 15, 0.2), 5);
        star(round(72, -26, 18, -0.15), 5); star(round(196, -34, 24, 0.2), 6); star(round(-18, -30, 13, 0.3), 5);
        // The ends of the two that the borders cut
        star([[-8, 83], [6, 83], [6, 95.5]], 7); star([[242, 107], [236, 107], [236, 112.5]], 5);
    },
    // The sky with the round colonnade: beyond the clouds at both sides it stands once more. The clouds, which the
    // borders cut in the middle, are drawn to their end.
    gate(p) {
        const GOLD = [31, 24, 14], PEACH = [31, 22, 16], FIRE = [31, 18, 10];
        const gold = [[0, [31, 31, 24]], [5, [31, 30, 23]], [9, [31, 28, 20]], [13, [31, 25.5, 16.5]], [18, GOLD]];
        const peach = [[0, [31, 29, 22]], [4, [31, 28, 21]], [8, [31, 25, 18]], [13, PEACH], [40, PEACH]];
        const fire = [[0, [31, 31, 21]], [6, [31, 29, 18]], [9, [31, 24, 14]], [13, FIRE], [14, FIRE]];
        p.hole(0, 24, 240, 200);
        p.each((x, y) => { if (x < 0) p.place(x, y, -234, 9); else if (x >= 240) p.place(x, y, 238, 14); });
        const beside = (x, y) => x < 0 || x >= 240 || y >= 240; // what the original has of the clouds stays
        const wide = [[0, [31, 31, 24]], [7, [31, 30, 23]], [11, [31, 28.5, 20.5]], [15, [31, 26, 17]], [20, GOLD]];
        // Left.
        p.cloud([[-2, 26, 40], [-6, 46, 40], [-24, 58, 31], [-2, 92, 46], [-30, 108, 21]], gold, 1, beside);
        p.cloud([[-6, 168, 40], [-31, 163, 23], [-46, 178, 19], [-20, 190, 30]], (d, x) => along(gold, d * (1.45 - 0.45 * smooth(-x / 24))), 1, beside);
        p.cloud([[4, 236, 59], [-44, 236, 42], [-84, 246, 52], [40, 290, 80], [-20, 262, 60], [-60, 270, 60]], wide, 1, beside);
        // Right.
        p.cloud([[238, 30, 34], [252, 60, 33], [238, 94, 37], [266, 103, 18]], peach, 1, beside);
        const body = (d, x, y) => {
            const low = smooth((y - 152) / (2 + (x - 239) * 1.1) / 2 + 0.5), pale = 17 - smooth((y - 128) / 26) * 13;
            const end = [31, 24 - 3 * low, 14 + low];
            return along([[0, [31, 31, 25]], [pale, [31, 31, 25]], [pale + 5, [31, 28, 20]], [pale + 10, end], [pale + 11, end]], d);
        };
        p.cloud([[238, 137, 31], [259, 146, 24], [266, 172, 21], [240, 182, 40]], body, 1, beside);
        p.cloud([[330, 256, 46], [296, 252, 38]], gold, 1, beside);
        p.cloud([[240, 244.5, 50], [272, 240, 33], [218, 240, 28]], fire, 1, beside);
        p.melt(9, (x, y) => (x < 0 || x >= 240) && y < 232 || y >= 240 && x > 180);
        // Stars that the border cuts in the middle.
        p.star(241.5, 83, 5, p.pal[0xcf], -0.1); p.star(242.5, 166.5, 6, p.pal[0xcb], 0.1); p.star(241, 176.5, 5, p.pal[0xca], 0.3);
        p.stamp(233, 138, 7, 13, 240, 138, p.colours().filter((i) => p.pal[i][2] > 150), true);
        // Below: the shade from gold to peach, without the steps of 8 pixels.
        const low = [[122, GOLD], [146, [31, 25, 16]], [166, PEACH], [186, [31, 20, 14]], [200, [31, 20, 14]]], ball = heap([[240, 246, 52], [218, 240, 28]]);
        p.shade(p.colours(), (x, y) => x >= 0 && x < 200 && y >= 224 && ball(x + 0.5, y + 0.5) < 0 && [along(low, x + (y - 224) * 0.3), smooth((y - 223) / 14)], 5);
    },
    // The picture at the end: golden light among clouds. The original shows 120 rows of it, between black bars, and
    // cuts four stars and all clouds.
    end(p) {
        const BLUE = [190, 212, 246], DEEP = [156, 186, 224], SKY = [20, 24, 31];
        p.hole(16, 0, 208, 104);
        const light = [[0, [31, 27, 18]], [0.72, [31, 27, 19]], [0.9, [29, 26, 21]], [1.02, [26, 24, 23]], [1.15, [21, 20, 24]], [1.35, [17, 16, 23]], [2, [17, 16.5, 24.5]], [3.2, [18, 18, 26]]];
        p.each((x, y) => { // the light and the dusk around it, and blue sky at the right
            if (x >= 0 && x < 240 && y < 120) return;
            const n = noise(x / 21 + 5, y / 15 + 3) * 0.12 + noise(x / 8, y / 6) * 0.05, e = Math.hypot((x - 62) / (41 + 46 * smooth((y - 45) / 24)), (y - 62) / 70) + n * smooth(-x / 12);
            const c = y > 108 ? BLUE : x < 120 ? along(light, e) : SKY.map((v) => v * 255 / 31), w = y > 108 ? 0 : (noise(x / 34 + 9, y / 11 + 1) + 0.4) * 11 * smooth(-x / 20);
            p.set(x, y, p.nearest(c.map((v) => v + w), p.colours(), x, y, 7));
        });
        // Clouds at the upper left and at the right.
        p.bank([[-86, -8, 26], [-58, -2, 21], [-37, -8, 25], [-14, -2, 20], [2, -4, 21], [-70, 6, 14], [9, 6, 13]], DEEP, { high: 22, seed: 3 });
        p.bank([[322, 4, 34], [290, 18, 21], [268, 22, 15], [250, 27, 12], [238, 26, 10], [306, 26, 22], [262, 34, 13], [282, 34, 16], [326, 34, 20], [245, 45, 15], [262, 48, 14]], BLUE, { seed: 7, high: 30 });
        // The clouds below, from behind to the front: heaps of different size.
        p.bank([[330, 100, 42], [299, 92, 26], [276, 84, 17], [262, 96, 20], [244, 84, 15], [232, 92, 13], [240, 112, 26], [290, 120, 34]], BLUE, { seed: 11, high: 34 });
        p.bank([[-88, 98, 24], [-62, 92, 15], [-46, 98, 19], [-24, 100, 23], [-8, 84, 17], [5, 82, 12], [12, 98, 13], [0, 104, 14], [-60, 120, 30], [-20, 128, 28]], BLUE, { seed: 13 });
        p.bank([[-70, 158, 38], [-32, 148, 26], [-10, 140, 19], [12, 122, 17], [30, 124, 19], [47, 130, 17], [20, 150, 32], [66, 138, 22], [84, 131, 15], [104, 141, 25], [128, 135, 19], [152, 142, 25], [176, 136, 20], [193, 126, 18], [211, 124, 19], [232, 128, 21], [205, 150, 30], [258, 134, 22], [286, 146, 31], [322, 138, 27], [250, 160, 30]], BLUE, { seed: 17, high: 40 });
        p.bank([[-84, 196, 36], [-52, 176, 21], [-26, 186, 29], [6, 172, 18], [24, 184, 25], [58, 190, 33], [88, 176, 17], [112, 190, 28], [146, 178, 21], [166, 190, 28], [202, 182, 32], [234, 190, 24], [262, 178, 18], [284, 192, 31], [320, 180, 24]], DEEP, { seed: 23, high: 44, much: 0.9 });
        p.bank([[-74, 232, 26], [-42, 224, 33], [-4, 236, 27], [20, 224, 19], [50, 236, 33], [90, 226, 24], [118, 240, 30], [150, 226, 34], [188, 238, 26], [212, 224, 18], [240, 236, 32], [278, 226, 26], [312, 238, 34]], BLUE, { seed: 29, high: 40 });
        p.melt(22);
        // Stars, as the original has them on its clouds.
        const A = [134, 152, 230], B = [165, 184, 240], C = [98, 124, 204];
        for (const [x, y, r, c, t] of [[-47, 5, 9, B, 0.2], [-18, 8, 6, A, -0.2], [236, 40, 9, A, 0.1], [270, 26, 6, B, 0.3], [303, 30, 10, A, -0.1], [262, 88, 7, B, 0], [298, 104, 10, A, 0.2],
            [-50, 101, 7, B, 0.1], [-20, 116, 10, A, -0.2], [29, 128, 8, A, 0.15], [150, 162, 8, B, -0.15], [198, 143, 10, A, 0.2], [236, 128, 6, B, 0],
            [-34, 176, 11, C, 0.1], [60, 176, 8, B, -0.2], [196, 184, 7, B, 0.2], [281, 184, 11, C, -0.1], [-70, 216, 7, B, 0], [104, 205, 11, A, 0.2], [20, 224, 7, B, 0], [159, 216, 11, C, -0.2], [250, 222, 8, B, 0.1]]) p.star(x, y, r, c, t);
    },
    hack(p) { p.slant(false, 12, 160, 236, -0.09); p.slant(true, 75, 153, 175, 0.35); p.slant(true, 37, 46, 59, 0.6); p.slant(false, 48, 18, 37, 0.25);
        const white = p.show(16 - p.ox, 162 - p.oy), pale = p.show(4 - p.ox, 166 - p.oy);
        p.each((x, y) => { const X = x + p.ox, Y = y + p.oy; if (X < 34 && Y > 148 && Y < 170 && p.show(x, y) === white) p.set(x, y, pale); });
    },
    area1(p) {
        p.round(true, 96, -1, [[101, 8], [114, 7], [126, 8], [139, 7], [150, 6]]);
        p.round(true, 373, 1, [[99, 7], [112, 8], [125, 7], [137, 7]]); p.round(true, 124, 1, [[218, 7]]); p.round(true, 339, -1, [[131, 5], [139, 5]]);
        p.swell(false, 215, 1, [[92, 6, 3], [100, 6, 4]]); // the pond
    },
    area2(p) {
        p.each((x, y) => { if (y < -12) p.set(x, y, 0x88); });
        p.swell(true, 328, 1, [[87, 10, 6], [101, 11, 9], [114, 8, 4]]);
    },
    // Area maps: clouds that the upper border cuts get their upper half.
    area4(p) {
        const top = (x, y) => y < 0;
        p.each((x, y) => { if (y < 0 && x > -8 && x < 220) p.set(x, y, 0x8f); });
        p.each((x, y) => { if (x < 0 && x > -32 && y < 36 && [0x8e, 0x8d, 0x8f].includes(p.show(x, y))) p.set(x, y, 0x8f); });
        const left = (x, y) => x < 0 && y < 44 && [0x8e, 0x8d, 0x8f].includes(p.show(x, y));
        p.flat([[-29, 0, 11], [-26, 14, 10], [-22, 29, 13], [-12, 38, 11], [-3, 45, 12], [-20, 46, 16]], 0x8e, left);
        p.round(false, 216, 1, [[224, 6], [235, 6]]); p.round(false, 216, -1, [[292, 6], [304, 7], [315, 5]]);
        const pale = p.show(-66, 40);
        p.flat([[-68, 36, 9], [-52, 38, 8], [-40, 35, 6]], 0x8a, (x, y) => x < -36 && y >= 36 && p.show(x, y) === pale);
        p.flat([[133, -4, 9.5], [187, -4, 9.5], [144, -13, 11], [160, -19, 12], [176, -13, 11], [160, -6, 20]], 0x8a, top);
        p.flat([[146, -3, 9.5], [160, -9, 11], [174, -3, 9.5]], 0x89, top);
        p.swell(true, 68, -1, [[193, 11, 9], [210, 13, 13], [221, 5, 5]]);
    },
    area5(p) {
        const top = (x, y) => y < 0 || (x < 0 || x >= 256) && y < 8;
        p.each((x, y) => { if (top(x, y)) p.set(x, y, 0x91); });
        p.flat([[-56, 8, 13], [-34, 5, 13], [-18, 13, 11], [220, 2, 8.5], [320, 6, 13], [304, 13, 9], [293, 14, 8]], 0x92, top);
        p.flat([[41, 1, 9], [54, -8, 12], [72, -11, 14], [92, -5, 12], [100, 1, 7], [72, 0, 20], [118, -1, 9], [132, -2, 9], [152, 0, 8], [-46, -22, 9], [-34, -26, 11], [-22, -21, 8], [286, -20, 9], [300, -25, 12], [314, -19, 9]], 0x95, top);
        p.flat([[55, 1, 8], [66, -3, 9], [126, 0, 9], [300, -23, 7]], 0x94, top);
    },
};
module.exports = { Paint, PAINT, heap, mix, smooth, clamp, second };
