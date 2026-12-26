// The tone and noise channels on the computer that builds: pitch, level, envelope, length, sweep,
// stereo, clicks and false tones. Run by `make -C port/ctr psgtest`.
#include "../psg.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define RATE 32731
#define BLOCK 548
#define FRAMES 120
static int32_t L[BLOCK * FRAMES], R[BLOCK * FRAMES];
static Psg p;
static PsgRegs r;
static int bad;

static void Check(const char *what, double got, double want, double off)
{
    int ok = fabs(got - want) <= off;

    printf("%s %-46s %10.2f, expected %.2f +- %.2f\n", ok ? "ok  " : "FAIL", what, got, want, off);
    bad += !ok;
}
static void New(void)
{
    static const uint8_t wave[16] = { 0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF, 0xFE, 0xDC, 0xBA, 0x98, 0x76, 0x54, 0x32, 0x10 };

    PsgReset(&p, RATE);
    memset(&r, 0, sizeof r);
    r.nr50 = 0x77, r.nr51 = 0xFF, r.share = 2, r.on = 1;
    memcpy(r.wave[0], wave, 16);
    memset(L, 0, sizeof L), memset(R, 0, sizeof R);
}
static void Run(int from, int to)
{
    for (; from < to; from++)
        PsgRender(&p, &r, L + from * BLOCK, R + from * BLOCK, BLOCK);
}
static double Rms(const int32_t *s, int from, int n)
{
    double t = 0;
    int i;

    for (i = from; i < from + n; i++)
        t += (double)s[i] * s[i];
    return sqrt(t / n);
}
// Strength of one frequency, with a Blackman window.
static double At(const int32_t *s, int from, int n, double hz)
{
    double a = 0, b = 0;
    int i;

    for (i = 0; i < n; i++) {
        double w = 0.42 - 0.5 * cos(2 * M_PI * i / n) + 0.08 * cos(4 * M_PI * i / n), t = 2 * M_PI * hz * i / RATE;

        a += s[from + i] * w * cos(t), b += s[from + i] * w * sin(t);
    }
    return 2 / 0.42 / n * sqrt(a * a + b * b);
}
static int Pitch(double hz) { return 2048 - (int)lround(131072 / hz); }
static void Pulse(int ch, int pitch, int duty, int env, int len)
{
    uint8_t *n = ch ? r.nr2 : r.nr1;

    if (!ch && !n[0]) n[0] = 8;
    n[1] = duty << 6 | (len ? 64 - len : 0), n[2] = env, n[3] = pitch & 255, n[4] = pitch >> 8 | (len ? 0x40 : 0);
    PsgStart(&p, &r, ch, 0);
}
static double Turns(int from, int n) // rising crossings, in Hz
{
    int i, c = 0;

    for (i = from + 1; i < from + n; i++)
        c += L[i - 1] < 0 && L[i] >= 0;
    return c * (double)RATE / n;
}

int main(void)
{
    int i, pitch;
    double hz, worst;
    char name[80];

    // 1. Pitch and level
    New(); pitch = Pitch(440); Pulse(1, pitch, 2, 0xF0, 0); Run(0, 60);
    hz = 131072.0 / (2048 - pitch);
    Check("pulse 440 Hz: turns", Turns(BLOCK * 10, BLOCK * 50), hz, 2);
    Check("pulse: level, 15 of 15, a quarter of the range", Rms(L, BLOCK * 10, BLOCK * 50), 7680, 160);
    Check("pulse 50 %: fundamental 4 / pi", At(L, BLOCK * 10, BLOCK * 50, hz), 7680 * 4 / M_PI, 40);
    Check("pulse 50 %: second harmonic", At(L, BLOCK * 10, BLOCK * 50, 2 * hz), 0, 8);
    for (i = 0; i < 4; i++) {
        static const double d[4] = { .125, .25, .5, .75 };
        New(); Pulse(0, pitch, i, 0xF0, 0); Run(0, 60);
        snprintf(name, sizeof name, "duty %d: fundamental", i);
        Check(name, At(L, BLOCK * 10, BLOCK * 50, hz), 7680 * 4 / M_PI * sin(M_PI * d[i]), 60);
    }
    New(); r.share = 0; Pulse(1, pitch, 2, 0xF0, 0); Run(0, 30);
    Check("a quarter of the volume (SOUNDCNT_H)", Rms(L, BLOCK * 10, BLOCK * 20), 1920, 50);
    New(); r.nr50 = 0x37; r.nr51 = 0x22; Pulse(1, pitch, 2, 0xF0, 0); Run(0, 30);
    Check("left at volume 3", Rms(L, BLOCK * 10, BLOCK * 20), 3840, 90);
    Check("right at volume 7", Rms(R, BLOCK * 10, BLOCK * 20), 7680, 160);
    New(); r.nr51 = 0x02; Pulse(1, pitch, 2, 0xF0, 0); Run(0, 30);
    Check("only right: left is silent", Rms(L, 0, BLOCK * 30), 0, 0);

    // 2. Envelope: 15 to 0, one step in 3/64 s; length: 32/256 s
    New(); Pulse(1, pitch, 2, 0xF3, 0); Run(0, 60);
    Check("envelope down: 5 steps after 0.25 s", Rms(L, (int)(RATE * .243), 600), 7680 * 10 / 15., 200);
    Check("envelope down: over after 0.75 s", Rms(L, (int)(RATE * .75), 4000), 0, 0);
    New(); Pulse(1, pitch, 2, 0x0A, 0); Run(0, 60);
    Check("envelope up: 7 steps after 0.22 s", Rms(L, (int)(RATE * .222), 400), 7680 * 7 / 15., 160);
    New(); Pulse(1, pitch, 2, 0xF0, 32); Run(0, 60);
    Check("length: sounds until 0.12 s", Rms(L, (int)(RATE * .10), 600), 7680, 200);
    Check("length: silent after 0.13 s", Rms(L, (int)(RATE * .13), 4000), 0, 0);

    // 3. Sweep: up by 1/8 every 4/128 s
    New(); r.nr1[0] = 0x43; pitch = 1024; Pulse(0, pitch, 2, 0xF0, 0); Run(0, 60);
    Check("sweep: after three steps", Turns((int)(RATE * .100), 700), 131072. / (2048 - 1024 * 1.125 * 1.125 * 1.125), 45);
    Check("sweep: past the end the note stops", Rms(L, (int)(RATE * .5), 4000), 0, 0);

    // 4. Wave: a triangle of 32 digits
    New(); r.nr3[0] = 0x80, r.nr3[2] = 0x20, pitch = 2048 - 65536 / 440; r.nr3[3] = pitch & 255, r.nr3[4] = pitch >> 8;
    PsgStart(&p, &r, 2, 0); Run(0, 40);
    hz = 65536. / (2048 - pitch);
    Check("wave: turns", Turns(BLOCK * 10, BLOCK * 30), hz, 3);
    Check("wave: fundamental of a triangle", At(L, BLOCK * 10, BLOCK * 30, hz), 7680 * 16. / 15 * 8 / (M_PI * M_PI), 60);
    r.nr3[2] = 0x40; Run(40, 60);
    Check("wave: half the volume", At(L, BLOCK * 45, BLOCK * 15, hz), 3840 * 16. / 15 * 8 / (M_PI * M_PI), 40);
    r.nr3[2] = 0x80; Run(60, 80);
    Check("wave: three quarters", At(L, BLOCK * 65, BLOCK * 15, hz), 5760 * 16. / 15 * 8 / (M_PI * M_PI), 60);
    r.nr3[0] = 0; Run(80, 90);
    Check("wave: off", Rms(L, BLOCK * 81, BLOCK * 9), 0, 0);
    New(); memset(r.wave[1], 0x88, 16); r.nr3[0] = 0xA0, r.nr3[2] = 0x20, r.nr3[3] = pitch & 255, r.nr3[4] = pitch >> 8;
    PsgStart(&p, &r, 2, 0); Run(0, 40);
    Check("wave of 64 digits: half the pitch", At(L, BLOCK * 10, BLOCK * 30, hz / 2) > 1000, 1, 0);
    r.nr3[0] = 0xC0; Run(40, 80);
    Check("wave: a flat bank is silent", Rms(L, BLOCK * 45, BLOCK * 30), 0, 0);

    // 5. Noise: periods of 127 and 32767 clocks, level
    New(); r.nr4[2] = 0xF0, r.nr4[3] = 0x1A; PsgStart(&p, &r, 3, 0); Run(0, 120); // 524288 / 2 / 4 = 65536 Hz
    hz = 65536. / 127;
    worst = At(L, BLOCK * 10, BLOCK * 100, hz * 1.5) / At(L, BLOCK * 10, BLOCK * 100, hz);
    Check("noise of 7 bits: a tone of 516 Hz", worst < .02, 1, 0);
    New(); r.nr4[2] = 0xF0, r.nr4[3] = 0x52; PsgStart(&p, &r, 3, 0); Run(0, 120);
    Check("slow noise of 15 bits: level", Rms(L, BLOCK * 10, BLOCK * 100), 7680, 400);
    New(); r.nr4[2] = 0xF0, r.nr4[3] = 0x00; PsgStart(&p, &r, 3, 0); Run(0, 120);
    Check("fastest noise: quieter, not silent", Rms(L, BLOCK * 10, BLOCK * 100), 2300, 700);

    // 6. False tones of high notes: the strongest frequency that is no harmonic
    for (hz = 1000; hz < 9000; hz *= 2) {
        double base, f, limit = 10000, where = 0;

        New(); pitch = Pitch(hz); Pulse(1, pitch, 1, 0xF0, 0); Run(0, 60);
        base = 131072. / (2048 - pitch), worst = 0;
        for (f = 60; f < limit; f += 12) {
            double k = f / base, a;

            if (fabs(k - floor(k + .5)) * base < 60)
                continue;
            a = At(L, BLOCK * 10, 8000, f);
            if (a > worst) worst = a, where = f;
        }
        snprintf(name, sizeof name, "note of %.0f Hz: false tones below 10 kHz, dB", base);
        Check(name, 20 * log10(worst / At(L, BLOCK * 10, 8000, base)), -60, 22);
        printf("     at %.0f Hz\n", where);
    }

    // 7. No clicks: switching off in the middle leaves no step larger than the wave's own
    New(); pitch = Pitch(100); r.nr3[0] = 0x80, r.nr3[2] = 0x20; pitch = 2048 - 65536 / 100; r.nr3[3] = pitch & 255, r.nr3[4] = pitch >> 8;
    PsgStart(&p, &r, 2, 0); Run(0, 10);
    for (worst = 0, i = BLOCK * 5; i < BLOCK * 10; i++) worst = fmax(worst, fabs((double)L[i] - L[i - 1]));
    hz = worst; r.nr3[0] = 0; Run(10, 20);
    for (worst = 0, i = BLOCK * 10; i < BLOCK * 12; i++) worst = fmax(worst, fabs((double)L[i] - L[i - 1]));
    Check("switched off: largest step (own steps + ramp)", worst, hz, hz * .5 + 400);
    for (worst = 0, i = BLOCK * 11; i < BLOCK * 20; i++) worst = fmax(worst, fabs((double)L[i]));
    Check("switched off: silent afterwards", worst, 0, 0);

    // 8. A note that starts late sounds like one that started in time
    New(); Pulse(1, Pitch(440), 2, 0xF3, 0); Run(0, 30);
    hz = Rms(L, BLOCK * 20, BLOCK);
    New(); r.nr2[1] = 0x80, r.nr2[2] = 0xF3, r.nr2[3] = Pitch(440) & 255, r.nr2[4] = Pitch(440) >> 8;
    PsgRender(&p, &r, L, R, BLOCK); PsgStart(&p, &r, 1, 18 * BLOCK); Run(1, 10);
    Check("started 18 frames late: same level", Rms(L, BLOCK * 2, BLOCK), hz, 550);

    printf(bad ? "%d FAILED\n" : "all passed\n", bad);
    return bad != 0;
}
