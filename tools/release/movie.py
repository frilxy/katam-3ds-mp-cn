"""Buttons for the exact release file: an input recording for Azahar (tools/azahar.sh -k).
movie.py probe OUT.ctm [SECONDS]        every entry of an unknown kind: the log then lists what is asked for, in order
movie.py make SCRIPT OUT.ctm SECONDS [LOG]    LOG: azahar_log.txt of a probe on the same model (New: also ZL, ZR)
Lines of SCRIPT, seconds after the start: "5 A", "5 hold L+R 0.3", "5 touch 160 80", "5 mash A 20", "9.5 route FILE [FRAMES]"
"""
import re, struct, sys
RATE, HZ = 268111856, 268111856 / (268111856 // 234)
FPS = 16777216 / 280896             # the game; the screen is a little faster
KEYS = dict(A=1, B=2, SELECT=4, START=8, RIGHT=16, LEFT=32, UP=64, DOWN=128, R=256, L=512, X=1024, Y=2048, ZL=1 << 14, ZR=1 << 15)
GBA = [1, 2, 4, 8, 16, 32, 64, 128, 256, 512]

def head(n): return struct.pack("<4sQ20sQQ32sIQ164x", b"CTM\x1b", 0, b"", 1798329600, 1, b"", 0, n)

def order(log, count):
    """The kinds in the order of the probe, continued: P and T together 234 times a second, I every 10 ms."""
    seen = [{"0": "P", "1": "T", "4": "I", "PadAndCircle": "P", "Touch": "T", "IrRst": "I"}[k] for k in
            re.findall(r"Expected to read type (\w+)", open(log, errors="replace").read())]
    if not seen or "I" not in seen: return seen, None
    at, pads = [], 0                 # pads before each I
    for k in seen: pads += k == "P"; at += [pads] * (k == "I")
    step = 2681118 / 1145777
    lo = max(a - 1 - i * step for i, a in enumerate(at)); hi = min(a - i * step for i, a in enumerate(at))
    assert lo <= hi + 1e-3, ("no even rhythm", lo, hi)
    return seen, ((lo + hi) / 2, step, at[0], len(at))

def main():
    if sys.argv[1] == "probe":
        n = int(float((sys.argv + ["12"])[3]) * 700)
        open(sys.argv[2], "wb").write(head(n) + (b"\x63" + bytes(6)) * n); return
    script, out, seconds = sys.argv[2], sys.argv[3], float(sys.argv[4])
    n = int(seconds * HZ); keys, touch = [0] * n, [None] * n
    def put(a, b, k):
        for i in range(max(0, int(a * HZ)), min(n, int(b * HZ))): keys[i] |= k
    mask = lambda names: sum(KEYS[k] for k in names.split("+"))
    for line in open(script):
        w = line.split("#")[0].split()
        if not w: continue
        t = float(w[0])
        if w[1] == "hold": put(t, t + float(w[3]), mask(w[2]))
        elif w[1] == "touch":
            for i in range(int(t * HZ), min(n, int((t + .1) * HZ))): touch[i] = int(w[2]), int(w[3])
        elif w[1] == "mash":
            while t < float(w[3]): put(t, t + .1, mask(w[2])); t += .2
        elif w[1] == "route":
            f = 0
            for l in open(w[2]):
                c, m = l.split(); c, m = int(c), int(m, 16)
                put(t + f / FPS, t + (f + c) / FPS, sum(k for i, k in enumerate(GBA) if m >> i & 1)); f += c
                if len(w) > 3 and f >= int(w[3]): break
        else: put(t, t + .1, mask(w[1]))
    fit = order(sys.argv[5], n)[1] if len(sys.argv) > 5 else None
    data, irs = bytearray(), 0
    def ir(i): return struct.pack("<BhhBB", 4, 0, 0, keys[i] >> 14 & 1, keys[i] >> 15 & 1)
    for i in range(n):
        if fit:
            while i >= fit[2] and fit[0] + irs * fit[1] <= i and i: data += ir(i); irs += 1
        data += struct.pack("<BHhh", 0, keys[i] & 0xfff, 0, 0)
        data += struct.pack("<BHHBx", 1, *(touch[i] or (0, 0)), touch[i] is not None)
    open(out, "wb").write(head(len(data) // 7) + data); print("entries", len(data) // 7, "of C-Stick", irs, "fit", fit)
main()
