// Fills what a 400x240 picture shows around the artwork of a screen, without visible repetition: every pixel
// outside gets a place in some artwork (its "label": which source, how far shifted). The joins between two
// labels run where the colours agree, found with minimum cuts (alpha expansion).
//   clang++ -O2 -std=c++17 screens_fill.cc -o fill; fill JOB OUT      (screens_fill.js does that)
// JOB: lines of words, see main(). OUT: for each pixel of the canvas a 16-bit label number, 0 for the original
// part, and OUT.txt: the labels. Only numbers, no artwork.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <queue>
#include <random>
#include <sstream>
#include <string>
#include <vector>
using namespace std;

// ---- Maximum flow on a grid (Boykov and Kolmogorov) ---------------------------------------------------
struct Flow {
    int w, h, n;
    bool wrap, wrapx;
    vector<int> cap, tr, dist, stamp;
    vector<int8_t> parent, tree; // parent: direction to the parent; 4: terminal, 5: orphan, -1: free
    vector<uint8_t> active;
    deque<int> queue_;
    int time = 0;
    Flow(int W, int H, bool wr, bool wx) : w(W), h(H), n(W * H), wrap(wr), wrapx(wx), cap(n * 4), tr(n), dist(n), stamp(n), parent(n), tree(n), active(n) {}
    void clear() { fill(cap.begin(), cap.end(), 0); fill(tr.begin(), tr.end(), 0); }
    int to(int p, int d) const { // 0 right, 1 left, 2 down, 3 up
        int x = p % w;
        if (d == 0) return x + 1 < w ? p + 1 : wrapx ? p + 1 - w : -1;
        if (d == 1) return x ? p - 1 : wrapx ? p - 1 + w : -1;
        if (d == 2) return p + w < n ? p + w : wrap ? p + w - n : -1;
        return p >= w ? p - w : wrap ? p - w + n : -1;
    }
    void wake(int p) { if (!active[p]) active[p] = 1, queue_.push_back(p); }
    void run() {
        queue_.clear(); time = 0;
        for (int p = 0; p < n; p++) {
            active[p] = 0; stamp[p] = 0; dist[p] = 1;
            tree[p] = tr[p] > 0 ? 1 : tr[p] < 0 ? 2 : 0;
            parent[p] = tr[p] ? 4 : -1;
            if (tr[p]) wake(p);
        }
        int cur = -1;
        while (true) {
            int p = cur;
            if (p < 0 || !tree[p]) {
                p = -1;
                while (!queue_.empty()) {
                    p = queue_.front(); queue_.pop_front(); active[p] = 0;
                    if (tree[p]) break;
                    p = -1;
                }
                if (p < 0) break;
            }
            int from = -1, dir = 0; // from in S, step dir into T
            for (int d = 0; d < 4 && from < 0; d++) {
                int q = to(p, d);
                if (q < 0) continue;
                int c = tree[p] == 1 ? cap[p * 4 + d] : cap[q * 4 + (d ^ 1)];
                if (!c) continue;
                if (!tree[q]) {
                    tree[q] = tree[p]; parent[q] = d ^ 1; stamp[q] = stamp[p]; dist[q] = dist[p] + 1; wake(q);
                } else if (tree[q] != tree[p]) {
                    if (tree[p] == 1) from = p, dir = d; else from = q, dir = d ^ 1;
                } else if (stamp[q] <= stamp[p] && dist[q] > dist[p] && parent[q] != 4) {
                    parent[q] = d ^ 1; stamp[q] = stamp[p]; dist[q] = dist[p] + 1;
                }
            }
            time++;
            if (from < 0) { cur = -1; continue; }
            cur = p;
            augment(from, dir);
        }
    }
    vector<int> orphans;
    void augment(int s, int d) {
        int t = to(s, d), f = cap[s * 4 + d];
        for (int p = s; ; p = to(p, parent[p])) {
            if (parent[p] == 4) { f = min(f, tr[p]); break; }
            int q = to(p, parent[p]); f = min(f, cap[q * 4 + (parent[p] ^ 1)]);
        }
        for (int p = t; ; p = to(p, parent[p])) {
            if (parent[p] == 4) { f = min(f, -tr[p]); break; }
            f = min(f, cap[p * 4 + parent[p]]);
        }
        cap[s * 4 + d] -= f; cap[t * 4 + (d ^ 1)] += f;
        orphans.clear();
        for (int p = s; ;) {
            if (parent[p] == 4) { tr[p] -= f; if (!tr[p]) parent[p] = 5, orphans.push_back(p); break; }
            int k = parent[p], q = to(p, k);
            cap[p * 4 + k] += f; cap[q * 4 + (k ^ 1)] -= f;
            if (!cap[q * 4 + (k ^ 1)]) parent[p] = 5, orphans.push_back(p);
            p = q;
        }
        for (int p = t; ;) {
            if (parent[p] == 4) { tr[p] += f; if (!tr[p]) parent[p] = 5, orphans.push_back(p); break; }
            int k = parent[p], q = to(p, k);
            cap[q * 4 + (k ^ 1)] += f; cap[p * 4 + k] -= f;
            if (!cap[p * 4 + k]) parent[p] = 5, orphans.push_back(p);
            p = q;
        }
        for (size_t i = 0; i < orphans.size(); i++) adopt(orphans[i]);
    }
    void adopt(int p) {
        int best = 1 << 30, bestd = -1, side = tree[p];
        for (int d = 0; d < 4; d++) {
            int q = to(p, d);
            if (q < 0 || tree[q] != side || parent[q] < 0) continue;
            if (!(side == 1 ? cap[q * 4 + (d ^ 1)] : cap[p * 4 + d])) continue;
            int r = q, len = 0;
            while (true) { // does q still lead to its terminal?
                if (stamp[r] == time) { len += dist[r]; break; }
                if (parent[r] == 4) { stamp[r] = time; dist[r] = 1; len++; break; }
                if (parent[r] == 5 || parent[r] < 0) { len = 1 << 30; break; }
                len++; r = to(r, parent[r]);
            }
            if (len >= 1 << 30) continue;
            if (len < best) best = len, bestd = d;
            for (r = q; stamp[r] != time; r = to(r, parent[r])) stamp[r] = time, dist[r] = len--;
        }
        if (bestd >= 0) { parent[p] = bestd; stamp[p] = time; dist[p] = best + 1; return; }
        for (int d = 0; d < 4; d++) {
            int q = to(p, d);
            if (q < 0 || tree[q] != side || parent[q] < 0) continue;
            if (side == 1 ? cap[q * 4 + (d ^ 1)] : cap[p * 4 + d]) wake(q);
            if (parent[q] < 4 && to(q, parent[q]) == p) parent[q] = 5, orphans.push_back(q);
        }
        tree[p] = 0; parent[p] = -1;
    }
};

// ---- The job -----------------------------------------------------------------------------------------
struct Source { int w, h; vector<uint8_t> px, ok; vector<uint16_t> pal; vector<int> cost, up, down, lef, rig; vector<float> f, calm; int flip = 0; int of = 0;
    int back(int i) const { int x = i % w, y = i / w; return (flip & 2 ? h - 1 - y : y) * w + (flip & 1 ? w - 1 - x : x); } }; // the pixel before mirroring
struct Label { int s, dx, dy, edge = 0; bool near = false; };
#define ABOUT 255 // edge: turned around the point cx, cy of the source, dx and dy are cosine and sine times 256 / enlargement
static int cx, cy;
static float closed[4] = {1, 1, 1, 1}; // the canvas pixel x, y shows x - dx, y - dy of source s.
// edge: beyond the original part back into it, edge / 16 pixels for each: what is cut off there gets an end.
#define FEAT 6
static const int NEVER = 100000000;
static vector<Source> src;
static vector<Label> label;
static int W, H, fx, fy, fw, fh, ox, oy;
static bool wrapY, wrapX;

static void features(Source &s) { // colours, and colours a little blurred: dither patterns are not lines
    s.f.assign((size_t)s.w * s.h * FEAT, 0);
    vector<float> c((size_t)s.w * s.h * 3);
    for (int i = 0; i < s.w * s.h; i++) {
        int p = s.pal[s.px[i]];
        c[i * 3] = (p & 31) * 0.9f; c[i * 3 + 1] = (p >> 5 & 31) * 1.2f; c[i * 3 + 2] = (p >> 10 & 31) * 0.7f;
    }
    for (int y = 0; y < s.h; y++) for (int x = 0; x < s.w; x++) for (int k = 0; k < 3; k++) {
        float sum = 0; int n = 0;
        for (int b = -1; b <= 1; b++) for (int a = -1; a <= 1; a++) {
            int X = x + a, Y = y + b;
            if (X < 0 || Y < 0 || X >= s.w || Y >= s.h || !s.ok[Y * s.w + X]) continue;
            sum += c[(Y * s.w + X) * 3 + k]; n++;
        }
        s.f[(y * s.w + x) * FEAT + k] = c[(y * s.w + x) * 3 + k] * 0.4f;
        s.f[(y * s.w + x) * FEAT + 3 + k] = n ? sum / n : 0;
    }
}
// 1: a plain surface, 0: full of detail
static void calmness(Source &s) {
    s.calm.assign(s.w * s.h, 0);
    for (int y = 0; y < s.h; y++) for (int x = 0; x < s.w; x++) {
        float lo = 99, hi = -99;
        for (int b = -3; b <= 3; b++) for (int a = -3; a <= 3; a++) {
            int X = min(max(x + a, 0), s.w - 1), Y = min(max(y + b, 0), s.h - 1);
            const float *f = &s.f[(size_t)(Y * s.w + X) * FEAT + 3];
            float v = f[0] + f[1] + f[2]; lo = min(lo, v); hi = max(hi, v);
        }
        s.calm[y * s.w + x] = max(0.f, 1 - (hi - lo) / 10);
    }
}
static int at(const Label &l, int x, int y) { // -1: the source has nothing there
    const Source &s = src[l.s];
    int X = x - l.dx, Y = y - l.dy;
    if (l.edge == ABOUT) {
        int a = x - ox - cx, b = y - oy - cy;
        X = cx + ((a * l.dx - b * l.dy + 128) >> 8), Y = cy + ((a * l.dy + b * l.dx + 128) >> 8);
    } else if (l.edge) {
        if (x < fx) X = fx - ox + (fx - 1 - x) * l.edge / 16; else if (x >= fx + fw) X = fx + fw - 1 - ox - (x - fx - fw) * l.edge / 16;
        if (y < fy) Y = fy - oy + (fy - 1 - y) * l.edge / 16; else if (y >= fy + fh) Y = fy + fh - 1 - oy - (y - fy - fh) * l.edge / 16;
    }
    if (wrapX) X = ((X % s.w) + s.w) % s.w;
    if (wrapY) Y = ((Y % s.h) + s.h) % s.h;
    if (X < 0 || Y < 0 || X >= s.w || Y >= s.h) return -1;
    int i = Y * s.w + X;
    return s.ok[i] ? i : -1;
}
static float diff(const Label &a, int i, const Label &b, int j) {
    const float *p = &src[a.s].f[(size_t)i * FEAT], *q = &src[b.s].f[(size_t)j * FEAT];
    float d = 0;
    for (int k = 0; k < FEAT; k++) d += (p[k] - q[k]) * (p[k] - q[k]);
    return sqrtf(d);
}
static bool fixedAt(int x, int y) { return x >= fx && x < fx + fw && y >= fy && y < fy + fh; }

int main(int argc, char **argv) {
    ifstream in(argv[1]);
    string line, dir = argv[1];
    dir = dir.substr(0, dir.rfind('/') + 1);
    int seed = 1, rounds = 3, step = 1, many = 6, segment = 16, extra = 80, least = 40, dyMin = -9999, dyMax = 9999, band = 6;
    float kdy = 0, repeat = 2, seam = 10, border = 3, polar = 0, calm = 0, strip = 24, stripCost = 60, sharp = 12, turn = 0, fold = 8, flat = 0;
    struct Rule { string kind; vector<float> v; };
    vector<Rule> rules;
    while (getline(in, line)) {
        istringstream s(line); string k; s >> k;
        if (k.empty() || k[0] == '#') continue;
        if (k == "canvas") s >> W >> H >> ox >> oy;            // ox, oy: where 0, 0 of source 0 is
        else if (k == "fixed") s >> fx >> fy >> fw >> fh;      // the part of the canvas that stays the original
        else if (k == "source") { // file [flip]
            string file, how; s >> file >> how; Source a; int32_t head[2];
            ifstream b(dir + file, ios::binary); b.read((char *)head, 8); a.w = head[0]; a.h = head[1];
            a.px.resize(a.w * a.h); a.ok.resize(a.w * a.h); a.pal.resize(256);
            b.read((char *)a.pal.data(), 512); b.read((char *)a.px.data(), a.px.size()); b.read((char *)a.ok.data(), a.ok.size());
            if (!b) { fprintf(stderr, "bad source %s\n", file.c_str()); return 1; }
            a.cost.assign(a.w * a.h, 0); a.up.assign(a.h, 9999); a.down.assign(a.h, 9999); a.lef.assign(a.w, 9999); a.rig.assign(a.w, 9999); a.of = (int)src.size();
            src.push_back(a);
        } else if (k == "wrap") wrapY = true; else if (k == "wrapx") wrapX = true;
        else if (k == "seed") s >> seed; else if (k == "rounds") s >> rounds; else if (k == "many") s >> many;
        else if (k == "segment") s >> segment; else if (k == "extra") s >> extra; else if (k == "least") s >> least;
        else if (k == "dy") s >> dyMin >> dyMax >> kdy; else if (k == "repeat") s >> repeat; else if (k == "seam") s >> seam;
        else if (k == "border") s >> border; else if (k == "polar") s >> cx >> cy >> polar; else if (k == "calm") s >> calm; else if (k == "turn") s >> cx >> cy >> turn; else if (k == "step") s >> step; else if (k == "sharp") s >> sharp; else if (k == "flat") s >> flat; else if (k == "fold") s >> fold;
        else if (k == "closed") s >> closed[0] >> closed[1] >> closed[2] >> closed[3]; // left, right, top, bottom: dearer there
        else if (k == "strip") s >> strip >> stripCost;        // mirror images right at the edge, to close what it cuts: how deep
        else { Rule r; r.kind = k; float f; while (s >> f) r.v.push_back(f); rules.push_back(r); }
    }
    mt19937 rnd(seed);
    // never S x0 y0 x1 y1 / dear S x0 y0 x1 y1 cost / oval S cx cy rx ry: parts of a source that may not be copied, or
    // only at a price.
    // level S y0 y1 up down: these rows may be moved up and down only so far.
    for (auto &r : rules) if (r.kind == "level") for (int y = (int)r.v[1]; y < (int)r.v[2] && y < src[(int)r.v[0]].h; y++) src[(int)r.v[0]].up[y] = (int)r.v[3], src[(int)r.v[0]].down[y] = (int)r.v[4];
    // column S x0 x1 left right: the same for columns.
    for (auto &r : rules) if (r.kind == "column") for (int x = (int)r.v[1]; x < (int)r.v[2] && x < src[(int)r.v[0]].w; x++) src[(int)r.v[0]].lef[x] = (int)r.v[3], src[(int)r.v[0]].rig[x] = (int)r.v[4];
    for (auto &r : rules) {
        if (r.kind != "never" && r.kind != "dear" && r.kind != "oval") continue;
        Source &s = src[(int)r.v[0]];
        for (int y = 0; y < s.h; y++) for (int x = 0; x < s.w; x++) {
            bool in;
            if (r.kind == "oval") in = pow((x - r.v[1]) / r.v[3], 2) + pow((y - r.v[2]) / r.v[4], 2) <= 1;
            else in = x >= r.v[1] && y >= r.v[2] && x < r.v[3] && y < r.v[4];
            if (in) s.cost[y * s.w + x] = r.kind == "dear" ? (int)r.v[5] : NEVER;
        }
    }
    for (auto &s : src) features(s), calmness(s);
    if (calm > 0) for (auto &s : src) { // detail is dear
        for (int y = 0; y < s.h; y++) for (int x = 0; x < s.w; x++) {
            float lo[3] = {99, 99, 99}, hi[3] = {-99, -99, -99};
            for (int b = -6; b <= 6; b += 2) for (int a = -6; a <= 6; a += 2) {
                int X = min(max(x + a, 0), s.w - 1), Y = min(max(y + b, 0), s.h - 1);
                for (int k = 0; k < 3; k++) { float v = s.f[(Y * s.w + X) * FEAT + 3 + k]; lo[k] = min(lo[k], v); hi[k] = max(hi[k], v); }
            }
            int &c = s.cost[y * s.w + x];
            if (c < NEVER) c += (int)(calm * ((hi[0] - lo[0]) + (hi[1] - lo[1]) + (hi[2] - lo[2])));
        }
    }
    int own = (int)src.size();
    for (int i = 0; i < own; i++) { // each one mirrored too
        for (int how = 1; how < 4; how++) {
            Source m = src[i]; m.flip = how;
            for (int y = 0; y < m.h; y++) for (int x = 0; x < m.w; x++) {
                int a = y * m.w + x, b = m.back(a);
                m.px[a] = src[i].px[b]; m.ok[a] = src[i].ok[b]; m.cost[a] = src[i].cost[b];
                m.calm[a] = src[i].calm[b]; m.up[y] = src[i].up[b / m.w]; m.down[y] = src[i].down[b / m.w];
                for (int k = 0; k < FEAT; k++) m.f[a * FEAT + k] = src[i].f[b * FEAT + k];
            }
            src.push_back(m);
        }
    }
    int flips = 1; // flips 0: never mirrored, 1: left and right, 3: also upside down
    for (auto &r : rules) if (r.kind == "flips") flips = (int)r.v[0];

    label.push_back({0, ox, oy});
    if (strip > 0) for (int k : {16, 21, 28, 37}) label.push_back({0, ox, oy, k});
    if (turn > 0) for (int d = 0; d < 360; d += 6) for (float k : {1.f, 1.15f, 1.3f, 1.5f, 1.7f, 1.9f}) if (d || k > 1)
        label.push_back({0, (int)lround(cos(d * M_PI / 180) * 256 / k), (int)lround(sin(d * M_PI / 180) * 256 / k), ABOUT});
    // plain x0 y0 w h: calm artwork that may stand again and again, close to itself: x0 to x0 + w - 1 beside or above.
    for (auto &r : rules) if (r.kind == "plain") {
        Source t = src[0]; // of its own, so that nothing but this piece is taken
        for (int y = 0; y < t.h; y++) for (int x = 0; x < t.w; x++) if (x < r.v[0] || y < r.v[1] || x >= r.v[0] + r.v[2] || y >= r.v[1] + r.v[3]) t.cost[y * t.w + x] = NEVER; else t.cost[y * t.w + x] = 1;
        src.push_back(t);
        int n = (int)src.size() - 1, w = (int)r.v[2], h = (int)r.v[3];
        for (int j = -60; j <= 60; j++) for (int i = -60; i <= 60; i++) {
            Label l = {n, ox + i * w, oy + j * h, 0, true};
            int X = l.dx + (int)r.v[0], Y = l.dy + (int)r.v[1];
            if ((r.v.size() > 4 && r.v[4] == 1 && j) || (r.v.size() > 4 && r.v[4] == 2 && i) || (r.v.size() > 4 && r.v[4] == 3 && (j || i < 0)) || (r.v.size() > 4 && r.v[4] == 4 && (j || i > 0)) || (r.v.size() > 4 && r.v[4] == 5 && j >= 0) || (r.v.size() > 4 && r.v[4] == 6 && j <= 0)) continue; // 1: only beside, 2: only above and below, 3: right, 4: left, 5: above, 6: below
            if (X + w > 0 && X < W && Y + h > 0 && Y < H) label.push_back(l);
        }
    }
    // The labels to choose from: for each piece of the border the shifts that carry on best, and some more.
    struct Best { float c; Label l; };
    vector<vector<Best>> best;
    struct Seg { int x, y, dx, dy, nx, ny; }; // along (dx, dy), inwards (nx, ny)
    vector<Seg> segs;
    auto addSegs = [&](int x0, int y0, int dx, int dy, int len, int nx, int ny) {
        for (int i = 0; i + segment <= len; i += segment / 2) segs.push_back({x0 + dx * i, y0 + dy * i, dx, dy, nx, ny});
    };
    if (many > 0) {
    if (fx > 0 && !wrapX) addSegs(fx, fy, 0, 1, fh, 1, 0);
    if (fx + fw < W && !wrapX) addSegs(fx + fw - 1, fy, 0, 1, fh, -1, 0);
    if (fy > 0 && !wrapY) addSegs(fx, fy, 1, 0, fw, 0, 1);
    if (fy + fh < H && !wrapY) addSegs(fx, fy + fh - 1, 1, 0, fw, 0, -1);
    }
    map<vector<int>, bool> have;
    auto far = [&](const Label &l) { // a copy close to its original is seen at once
        const Source &s = src[l.s];
        if (s.of || s.flip) return true;
        int dx = l.dx - ox, dy = l.dy - oy;
        return abs(dx) >= least || abs(dy) >= least;
    };
    for (auto &g : segs) {
        vector<Best> top;
        for (int si = 0; si < (int)src.size(); si++) {
            if (src[si].flip > flips) continue;
            const Source &s = src[si];
            for (int Y = -g.ny * band; Y < s.h; Y += step) for (int X = 0; X < s.w; X += step) { // the segment's start is at X, Y of s
                Label l = {si, g.x - X, g.y - Y};
                int dy = s.flip & 2 ? g.y - oy - (s.h - 1 - max(Y, 0)) : l.dy - oy;
                if (dy < dyMin || dy > dyMax || !far(l)) continue;
                float c = 0; int n = 0; bool out = false;
                // something has to follow outside
                int o = at(l, g.x + g.dx * segment / 2 - g.nx * 12, g.y + g.dy * segment / 2 - g.ny * 12);
                if (o < 0 || s.cost[o] >= NEVER || dy < -s.up[o / s.w] || dy > s.down[o / s.w]) continue;
                if (!s.of) {
                    int ax = g.x + g.dx * segment / 2 - g.nx * 12, ay = g.y + g.dy * segment / 2 - g.ny * 12;
                    int bx = ox + s.back(o) % s.w - ax, by = oy + s.back(o) / s.w - ay;
                    if (bx * bx + by * by < least * least) continue;
                }
                float limit = (int)top.size() < many ? 1e9f : top.back().c;
                for (int i = 0; i < segment && !out; i += 1) for (int b = 0; b < band; b++) {
                    int x = g.x + g.dx * i + g.nx * b, y = g.y + g.dy * i + g.ny * b;
                    int p = at(label[0], x, y), q = at(l, x, y);
                    if (p < 0) continue;
                    if (q < 0) { if (b < 2) { out = true; break; } continue; }
                    c += diff(label[0], p, l, q); n++;
                }
                if (out || n < segment * 2) continue;
                c = c / n + kdy * abs(dy) * 0.02f + s.cost[o] * 0.002f;
                if (c >= limit) continue;
                bool near = false;
                for (auto &t : top) if (t.l.s == si && abs(t.l.dx - l.dx) + abs(t.l.dy - l.dy) < 4) { near = true; if (c < t.c) t = {c, l}; break; }
                if (!near) { top.push_back({c, l}); }
                sort(top.begin(), top.end(), [](const Best &a, const Best &b) { return a.c < b.c; });
                if ((int)top.size() > many) top.pop_back();
            }
        }
        for (auto &t : top) { vector<int> k = {t.l.s, t.l.dx, t.l.dy}; if (!have[k]) have[k] = true, label.push_back(t.l); }
    }
    int fromBorder = (int)label.size();
    for (int i = 0; i < extra * 50 && (int)label.size() < fromBorder + extra; i++) {
        int si = rnd() % src.size(); if (src[si].flip > flips) continue;
        Label l = {si, (int)(rnd() % (W + src[si].w)) - src[si].w, (int)(rnd() % (H + src[si].h)) - src[si].h};
        if (dyMin > -9999 && !(src[si].flip & 2)) l.dy = oy + dyMin + rnd() % (dyMax - dyMin + 1);
        if (i % 2 && !(src[si].flip & 2)) l.dy = oy; // half of them at their own height
        if (!far(l)) continue;
        vector<int> k = {l.s, l.dx, l.dy}; if (!have[k]) have[k] = true, label.push_back(l);
    }
    fprintf(stderr, "%d labels, %d from the border\n", (int)label.size(), fromBorder);

    // ---- Energy ----
    int N = W * H, L = (int)label.size();
    vector<int> now(N, 0), used0;
    vector<vector<int>> use(own); // how often each pixel of a source is seen
    auto count = [&](vector<int> &lab) {
        for (int i = 0; i < own; i++) use[i].assign(src[i].w * src[i].h, 0);
        for (int p = 0; p < N; p++) { const Label &l = label[lab[p]]; int i = at(l, p % W, p / W); if (i < 0) continue; const Source &s = src[l.s]; int o = s.back(i); use[s.of][o]++; }
    };
    count(now); // the original part counts
    vector<vector<int>> soft(own); // use, spread over some pixels, as a price
    auto price = [&]() {
        for (int i = 0; i < own; i++) soft[i] = use[i];
    };
    price();
    vector<int> mine(N, 0);
    auto unary = [&](int l, int p) -> int {
        int x = p % W, y = p / W;
        if (fixedAt(x, y)) return l ? NEVER : 0;
        if (!l) return NEVER;
        const Label &a = label[l]; const Source &s = src[a.s]; int i = at(a, x, y);
        if (i < 0) return NEVER;
        int c = s.cost[i];
        if (c >= NEVER) return NEVER;
        int o = s.back(i);
        if (a.edge == ABOUT) { // the further out, the further out
            float r = hypotf(x - ox - cx, y - oy - cy), q = hypotf(o % s.w - cx, o / s.w - cy), d = min(r, 135.f) - q;
            return c + (int)(turn * d * d + repeat * min(soft[s.of][o] - (now[p] == l ? 1 : 0), 4));
        }
        int moved = y - oy - o / s.w; // up or down
        if (!a.edge && !a.near && (moved < -s.up[i / s.w] || moved > s.down[i / s.w])) return NEVER;
        int aside = x - ox - o % s.w; // lef and rig are not mirrored, o is of the source itself
        if (!a.edge && !a.near && (aside < -s.lef[o % s.w] || aside > s.rig[o % s.w])) return NEVER;
        float e0 = 0;
        if (!s.of) { // a copy, or a mirror image, close to its original is seen at once
            int X = ox + o % s.w - x, Y = oy + o / s.w - y;
            if (fixedAt(ox + o % s.w, oy + o / s.w) && X * X + Y * Y < least * least && !a.near) {
                if (!a.edge) return NEVER;
                float deep = x < fx ? fx - x : x >= fx + fw ? x - fx - fw + 1 : 0, high = y < fy ? fy - y : y >= fy + fh ? y - fy - fh + 1 : 0;
                deep = max(deep * (x < fx ? closed[0] : closed[1]), high * (y < fy ? closed[2] : closed[3]));
                e0 = stripCost * (deep / strip) * (deep / strip) * (deep / strip) * (a.edge < 20 ? 3 : 1); // a true mirror image is seen soonest
            } else if (a.edge) return NEVER;
        }
        int u = soft[s.of][o] - (now[p] == l ? 1 : 0);
        float e = e0 + c + repeat * min(u, 4) + (a.edge || a.near ? 0 : kdy * abs(moved));
        if (polar > 0 && !a.edge) { // things around a middle: the same direction from it
            float X = i % s.w, Y = i / s.w;
            float a1 = atan2f(Y - (s.flip & 2 ? s.h - 1 - cy : cy), X - (s.flip & 1 ? s.w - 1 - cx : cx)), a2 = atan2f(y - oy - cy, x - ox - cx), d = fabsf(a1 - a2);
            if (d > M_PI) d = 2 * M_PI - d;
            e += polar * d * d;
        }
        return (int)e;
    };
    auto pairCost = [&](int a, int b, int p, int q) -> int { // neighbours p with a, q with b
        if (a == b) return 0;
        const Label &A = label[a], &B = label[b];
        int px = p % W, py = p / W, qx = q % W, qy = q / W;
        int ap = at(A, px, py), bp = at(B, px, py), aq = at(A, qx, qy), bq = at(B, qx, qy);
        float d = 0;
        if (ap >= 0 && bp >= 0) d += diff(A, ap, B, bp); else if (ap >= 0 && bq >= 0) d += diff(A, ap, B, bq) + 1; else d += 12;
        if (aq >= 0 && bq >= 0) d += diff(A, aq, B, bq); else if (ap >= 0 && bq >= 0) d += diff(A, ap, B, bq) + 1; else d += 12;
        float k = !a || !b || (A.edge && A.edge < ABOUT) || (B.edge && B.edge < ABOUT) ? border : 1; // where the original ends it matters most
        if (fold > 0 && ap >= 0 && bp >= 0 && src[A.s].of == src[B.s].of && src[A.s].flip != src[B.s].flip && A.edge < ABOUT && B.edge < ABOUT) {
            const Source &s = src[A.s]; // a piece beside its own mirror image: a butterfly
            int i = s.back(ap), j = src[B.s].back(bp), u = i % s.w - j % s.w, v = i / s.w - j / s.w;
            if (u * u + v * v < 144) d += fold;
        }
        if (flat > 0 && d > 1.2f && ap >= 0 && bq >= 0) d += flat * src[A.s].calm[ap] * src[B.s].calm[bq]; // two plain surfaces: even a faint line is seen
        d *= 1 + d / sharp; // one hard edge is worse than many soft ones
        return (int)(seam * k * (d + 0.15f) + 0.5f);
    };
    // Start: the cheapest label for each pixel.
    for (int p = 0; p < N; p++) { int c = INT32_MAX; for (int l = 0; l < L; l++) { int u = unary(l, p); if (u < c) c = u, mine[p] = l; } }
    now = mine;
    auto energy = [&]() { double e = 0; for (int p = 0; p < N; p++) { e += unary(now[p], p); int x = p % W; if (x + 1 < W) e += pairCost(now[p], now[p + 1], p, p + 1); int q = p + W; if (q >= N) { if (!wrapY) continue; q -= N; } e += pairCost(now[p], now[q], p, q); } return e; };
    Flow g(W, H, wrapY, wrapX);
    count(now); price();
    for (int round = 0; round < rounds; round++) {
        vector<int> order(L - 1); for (int i = 0; i < L - 1; i++) order[i] = i + 1;
        shuffle(order.begin(), order.end(), rnd);
        int moved = 0;
        for (int a : order) {
            g.clear();
            // source side: keeps its label, sink side: takes a
            vector<int64_t> t(N, 0); // > 0: price of taking a, minus price of keeping
            for (int p = 0; p < N; p++) {
                int keep = unary(now[p], p), take = unary(a, p);
                t[p] += (int64_t)take - keep;
                for (int d = 0; d < 4; d += 2) {
                    int q = g.to(p, d); if (q < 0) continue;
                    int A = pairCost(now[p], now[q], p, q), B = pairCost(now[p], a, p, q), C = pairCost(a, now[q], p, q);
                    // E(keep, keep) = A, E(keep, take) = B, E(take, keep) = C, E(take, take) = 0
                    if (B + C < A) A = B + C;
                    t[p] += C - A; t[q] += -C; // E = A + (C-A) xp + (0-C) xq + (B+C-A) (1-xp) xq
                    g.cap[p * 4 + d] += B + C - A;
                }
            }
            for (int p = 0; p < N; p++) g.tr[p] = (int)max<int64_t>(min<int64_t>(t[p], 1000000000), -1000000000);
            g.run();
            for (int p = 0; p < N; p++) if (g.tree[p] != 1 && now[p] != a && g.tree[p] == 2) if (!fixedAt(p % W, p / W)) now[p] = a, moved++;
            count(now); price();
        }
        fprintf(stderr, "round %d: %d moved, energy %.0f\n", round, moved, energy());
        if (!moved) break;
    }
    // ---- Out ----
    vector<int> number(L, -1); vector<int> list; number[0] = 0; list.push_back(0);
    vector<uint16_t> out(N);
    for (int p = 0; p < N; p++) { if (number[now[p]] < 0) number[now[p]] = (int)list.size(), list.push_back(now[p]); out[p] = number[now[p]]; }
    ofstream o(argv[2], ios::binary); o.write((char *)out.data(), N * 2);
    ofstream tx(string(argv[2]) + ".txt");
    for (int l : list) tx << src[label[l].s].of << ' ' << src[label[l].s].flip << ' ' << label[l].dx << ' ' << label[l].dy << ' ' << label[l].edge << '\n';
    int none = 0; for (int p = 0; p < N; p++) none += unary(now[p], p) >= NEVER;
    if (none) fprintf(stderr, "%d PIXELS WITHOUT A SOURCE, ", none);
    fprintf(stderr, "%d labels used\n", (int)list.size());
}
