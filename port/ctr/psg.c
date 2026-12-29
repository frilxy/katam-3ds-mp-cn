#include "psg.h"
#include <string.h>

#define RAMP 64 // samples at twice the rate, 1 ms: a gain never jumps, so nothing clicks
#define CLOCK (1u << 20)

static int32_t sBus[2][22 + 2 * PSG_MAX_BLOCK];
static int32_t sOne[2 * PSG_MAX_BLOCK];

void PsgReset(Psg *p, uint32_t rate)
{
    memset(p, 0, sizeof *p);
    p->rate = rate;
    p->tick_len = p->tick_left = (uint32_t)(((uint64_t)rate << 16) / 512);
    p->tone[0].key = p->tone[1].key = p->tone[2].key = ~0u;
    p->tone[0].bits = p->tone[1].bits = p->tone[2].bits = 5;
    p->shift = 0x4000;
    p->level = -32;
}

static const uint8_t *Regs(const PsgRegs *r, int ch)
{
    return ch == 0 ? r->nr1 : ch == 1 ? r->nr2 : ch == 2 ? r->nr3 : r->nr4;
}

// ---- Volume, length and sweep, stepped 512 times a second --------------------------------------

static uint32_t Swept(const Psg *p, const PsgRegs *r)
{
    uint32_t d = p->pitch >> (r->nr1[0] & 7);

    return r->nr1[0] & 8 ? p->pitch - d : p->pitch + d;
}

static void Tick(Psg *p, const PsgRegs *r, int only)
{
    unsigned t = p->tick & 7;
    int i;

    for (i = 0; i < 4; i++) {
        PsgChannel *c = &p->ch[i];

        if (only >= 0 && i != only)
            continue;
        if (!(t & 1) && c->on && (Regs(r, i)[4] & 0x40) && c->length && --c->length == 0)
            c->on = 0;
        if (t == 7 && i != 2 && c->pace && --c->timer == 0) {
            c->timer = c->pace;
            if (c->up && c->volume < 15)
                c->volume++;
            else if (!c->up && c->volume)
                c->volume--;
        }
    }
    if ((t & 3) == 2 && only <= 0 && p->ch[0].on && p->sweep_on && --p->sweep_timer == 0) {
        int pace = r->nr1[0] >> 4 & 7;

        p->sweep_timer = pace ? pace : 8;
        if (pace) {
            uint32_t to = Swept(p, r);

            if (to > 2047)
                p->ch[0].on = 0;
            else if (r->nr1[0] & 7) {
                p->pitch = (uint16_t)to;
                if (Swept(p, r) > 2047)
                    p->ch[0].on = 0;
            }
        }
    }
}

void PsgStart(Psg *p, const PsgRegs *r, int ch, uint32_t age)
{
    PsgChannel *c = &p->ch[ch];
    const uint8_t *n = Regs(r, ch);
    uint32_t ticks, tick = p->tick;

    c->on = ch == 2 ? n[0] >> 7 : (n[2] & 0xF8) != 0;
    c->length = ch == 2 ? 256 - n[1] : 64 - (n[1] & 63);
    c->volume = n[2] >> 4;
    c->up = n[2] >> 3 & 1;
    c->pace = c->timer = n[2] & 7;
    if (ch == 0) {
        p->pitch = p->pitch_reg = (n[4] & 7) << 8 | n[3];
        p->sweep_timer = n[0] >> 4 & 7 ? n[0] >> 4 & 7 : 8;
        p->sweep_on = (n[0] & 0x77) != 0;
        if ((n[0] & 7) && Swept(p, r) > 2047)
            c->on = 0;
    }
    if (ch == 2)
        p->tone[2].phase = 0;
    if (ch == 3)
        p->shift = n[3] & 8 ? 0x40 : 0x4000;
    ticks = (uint32_t)(((uint64_t)age << 16) / p->tick_len);
    if (ticks > 4096)
        ticks = 4096; // 8 seconds: every envelope and every length is over
    for (p->tick -= ticks; ticks; ticks--, p->tick++)
        Tick(p, r, ch);
    p->tick = tick;
}

// ---- The waves ---------------------------------------------------------------------------------

static void SetWave(PsgTone *t, const int8_t *v, int bits)
{
    int n = 1 << bits, i, mean = 0;
    int32_t sum = 0;

    for (i = 0; i < n; i++)
        mean += v[i];
    t->bits = bits;
    for (i = 0; i < n; i++) {
        t->digit[i] = 32 * v[i] - mean * 32 / n;
        t->sum[i] = sum;
        sum += t->digit[i];
    }
}

static void SetPulse(PsgTone *t, uint32_t duty)
{
    int8_t v[32];
    int i, high = duty ? (int)duty * 8 : 4;

    if (t->key == duty)
        return;
    t->key = duty;
    for (i = 0; i < 32; i++)
        v[i] = i < high ? 1 : -1;
    SetWave(t, v, 5);
}

static void SetDigits(PsgTone *t, const PsgRegs *r)
{
    int two = r->nr3[0] >> 5 & 1, bank = r->nr3[0] >> 6 & 1, n = two ? 64 : 32, i;
    uint32_t key = 5381 + two;
    int8_t v[64];

    for (i = 0; i < n; i++) {
        uint8_t b = r->wave[bank ^ i >> 5][(i & 31) >> 1];

        v[i] = (int8_t)(2 * (i & 1 ? b & 15 : b >> 4) - 15);
        key = key * 33 + (uint8_t)v[i];
    }
    if (key != t->key)
        SetWave(t, v, two ? 6 : 5);
    t->key = key;
}

static struct { uint32_t pitch, rate, step; int bits, known; } sStep[3];

static void SetPitches(Psg *p, const PsgRegs *r)
{
    static const uint8_t mul[3] = { 17, 17, 16 }; // 2^17, 2^17 and 2^16 turns a second / (2048 - n)
    int i;

    for (i = 0; i < 3; i++) {
        const uint8_t *n = Regs(r, i);
        uint32_t pitch = (n[4] & 7) << 8 | n[3];
        uint64_t step;

        if (i == 0) {
            if (pitch != p->pitch_reg)
                p->pitch = p->pitch_reg = (uint16_t)pitch;
            pitch = p->pitch;
        }
        // Called for every step of the envelopes, 9 or 10 times a block, and a pitch seldom changes: the division only for a new one.
        if (sStep[i].pitch != pitch || sStep[i].rate != p->rate || sStep[i].bits != p->tone[i].bits || !sStep[i].known) {
            step = ((uint64_t)1 << (31 + mul[i])) / ((2048 - pitch) * p->rate);
            if (i == 2 && p->tone[2].bits == 6)
                step >>= 1;
            sStep[i].step = step >> 31 ? 0 : (uint32_t)step; // above what can be heard: no tone
            sStep[i].pitch = pitch, sStep[i].rate = p->rate, sStep[i].bits = p->tone[i].bits, sStep[i].known = 1;
        }
        p->tone[i].step = sStep[i].step;
    }
}

// The average of the wave over each sample, not its value at one point: that is what keeps high
// notes from whistling. 64 times a digit.
static struct { uint32_t step; int f; int32_t inv; } sInv[8]; // step 0 never comes here, so an empty entry fits nothing

static void Tone(PsgTone *t, int32_t *out, int n)
{
    uint32_t phase = t->phase, step = t->step;
    int down = 32 - t->bits, i;
    uint32_t digit = 1u << down, k = phase >> down;
    int f = down > 14 ? down - 14 : 0; // the integral has 14 bits below a digit
    int32_t from = t->sum[k] * 16384 + t->digit[k] * (int32_t)((phase & (digit - 1)) >> f);
    int32_t inv;

    if (!step) {
        memset(out, 0, (size_t)n * sizeof *out);
        return;
    }
    i = (int)((step * 2654435761u) >> 29); // three tones, each with its own step most of the time
    if (step != sInv[i].step || f != sInv[i].f)
        sInv[i].step = step, sInv[i].f = f, sInv[i].inv = (int32_t)(((uint64_t)1 << (f + 32)) / step);
    inv = sInv[i].inv;
    for (i = 0; i < n; i++) {
        uint32_t next = phase + step, j = next >> down;
        int32_t to = t->sum[j] * 16384 + t->digit[j] * (int32_t)((next & (digit - 1)) >> f);

        out[i] = j == k && step < digit ? t->digit[j] * 64 : (int32_t)(((int64_t)(to - from) * inv) >> 26);
        phase = next;
        from = to;
        k = j;
    }
    t->phase = phase;
}

static void SetClock(Psg *p, const PsgRegs *r)
{
    static struct { uint32_t n, rate, step, inv; int known; } was;
    uint32_t n = r->nr4[3], s = n >> 4, div = n & 7;

    if (!was.known || was.n != n || was.rate != p->rate) {
        uint64_t f = (uint64_t)(div ? 524288 : 1048576) * CLOCK / (div ? div : 1); // Hz, before the shift

        was.step = s > 13 ? 0 : (uint32_t)((f >> (s + 1)) / (2 * p->rate));
        was.inv = was.step ? (32u << 24) / was.step : 0;
        was.n = n, was.rate = p->rate, was.known = 1;
    }
    p->clock_step = was.step;
    p->clock_inv = was.inv;
}

static void Noise(Psg *p, const PsgRegs *r, int32_t *out, int n)
{
    uint32_t x = p->shift, at = p->clock, step = p->clock_step, inv = p->clock_inv;
    uint32_t tap = r->nr4[3] & 8 ? 0x60 : 0x6000;
    int32_t level = p->level;
    int i;

    for (i = 0; i < n; i++) {
        uint32_t left = step;
        int32_t sum = 0;

        if (at + step < CLOCK) {
            at += step;
            out[i] = level * 64;
            continue;
        }
        while (at + left >= CLOCK) {
            uint32_t part = CLOCK - at, high = x & 1;

            sum += level > 0 ? (int32_t)part : -(int32_t)part;
            left -= part;
            at = 0;
            x = x >> 1 ^ (high ? tap : 0);
            level = high ? 32 : -32;
        }
        sum += level > 0 ? (int32_t)left : -(int32_t)left;
        at = left;
        out[i] = (sum * (int32_t)inv) >> 18;
    }
    p->shift = x;
    p->clock = at;
    p->level = level;
}

// ---- Mixing ------------------------------------------------------------------------------------

static void AddSide(int32_t *bus, const int32_t *in, int n, int32_t *gain, int32_t want)
{
    int32_t g = *gain;
    int i = 0;

    want *= 65536;
    if (g != want) {
        int32_t d = (want - g) / RAMP;

        for (; i < n && i < RAMP; i++) {
            g += d;
            bus[i] += (in[i] * (g >> 16)) >> 9;
        }
        if (i == RAMP)
            g = want;
        *gain = g;
    }
    g >>= 16;
    if (g)
        for (; i < n; i++)
            bus[i] += (in[i] * g) >> 9;
}

// While no channel sounds and the filter has run empty, the bus would be all zeros and add nothing: then it is not even made.
static int sBusMade, sBusSamples;

static void MakeBus(const Psg *p, int n)
{
    int side;

    for (side = 0; side < 2; side++) {
        memcpy(sBus[side], p->past[side], sizeof p->past[side]);
        memset(sBus[side] + 22, 0, 2 * (size_t)n * sizeof(int32_t));
    }
    sBusMade = 1;
}

static void Segment(Psg *p, const PsgRegs *r, int at, int n)
{
    int i;

    for (i = 0; i < 4; i++) {
        PsgChannel *c = &p->ch[i];
        int32_t v = 0, left, right;

        if (r->on && c->on) {
            if (i == 2)
                v = !(r->nr3[0] & 0x80) ? 0 : r->nr3[2] & 0x80 ? 3 : "\0\4\2\1"[r->nr3[2] >> 5 & 3];
            else
                v = c->volume * 4;
        }
        v *= r->share > 2 ? 0 : 1 << r->share;
        left = r->nr51 >> (4 + i) & 1 ? v * ((r->nr50 >> 4 & 7) + 1) : 0;
        right = r->nr51 >> i & 1 ? v * ((r->nr50 & 7) + 1) : 0;
        if (!(left | right | c->left | c->right))
            continue;
        if (!sBusMade)
            MakeBus(p, sBusSamples);
        if (i == 3)
            Noise(p, r, sOne, n);
        else
            Tone(&p->tone[i], sOne, n);
        AddSide(sBus[0] + 22 + at, sOne, n, &c->left, left);
        AddSide(sBus[1] + 22 + at, sOne, n, &c->right, right);
    }
}

// Every second sample, after a low-pass (half-band, 23 taps, Blackman window).
static void Halve(const int32_t *in, int32_t *out, int n)
{
    int i;

    for (i = 0; i < n; i++, in += 2)
        out[i] += (8192 * in[11] + 5069 * (in[10] + in[12]) - 1344 * (in[8] + in[14]) + 501 * (in[6] + in[16])
                   - 165 * (in[4] + in[18]) + 38 * (in[2] + in[20]) - 3 * (in[0] + in[22]) + 8192) >> 14;
}

void PsgRender(Psg *p, const PsgRegs *r, int32_t *left, int32_t *right, int n)
{
    int at = 0, side, busy = 0;

    for (side = 0; side < 2 && !busy; side++)
        for (at = 0; at < 22 && !busy; at++)
            busy = p->past[side][at] != 0;
    sBusMade = 0;
    sBusSamples = n;
    if (busy)
        MakeBus(p, n);
    at = busy = 0;
    SetPulse(&p->tone[0], r->nr1[1] >> 6);
    SetPulse(&p->tone[1], r->nr2[1] >> 6);
    SetDigits(&p->tone[2], r);
    SetClock(p, r);
    SetPitches(p, r);
    while (at < n) {
        int k = (int)((p->tick_left + 0xFFFF) >> 16);

        if (k > n - at)
            k = n - at;
        Segment(p, r, 2 * at, 2 * k);
        at += k;
        if (p->tick_left <= (uint32_t)k << 16) {
            p->tick_left += p->tick_len;
            Tick(p, r, -1);
            p->tick++;
            SetPitches(p, r); // the sweep
        }
        p->tick_left -= (uint32_t)k << 16;
    }
    if (!sBusMade)
        return; // the filter's past is all zeros and stays so
    for (side = 0; side < 2; side++) {
        for (at = 0; at < 2 * n + 22 && !busy; at++)
            busy = sBus[side][at] != 0;
        memcpy(p->past[side], sBus[side] + 2 * n, sizeof p->past[side]);
    }
    if (busy) {
        Halve(sBus[0], left, n);
        Halve(sBus[1], right, n);
    }
}
