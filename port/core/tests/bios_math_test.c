// cc -O2 -o build/reference/bios_math_test port/core/tests/bios_math_test.c port/core/bios_math.c -lm
// Properties of the BIOS arithmetic that hold whatever the constants are, and what changes against
// atan2() for every direction between two points on a map.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../bios_math.h"

static int bad;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); bad++; } } while (0)

static uint16_t rounded_down(int16_t x, int16_t y)
{
    return (uint16_t)((int32_t)(atan2(y, x) * 65536.0 / (2.0 * 3.14159265358979323846)) & 0xFFFF);
}

int main(void)
{
    // [H] in bios_math.c, and the examples in GBATEK.
    CHECK(BiosArcTan(0x4000) == 0x2000 && BiosArcTan(-0x4000) == -0x2000 && BiosArcTan(0) == 0);
    CHECK(BiosDiv(-1234, 10) == -123 && BiosMod(-1234, 10) == -4);
    CHECK(BiosSqrt(2) == 1 && BiosSqrt(2u << 30) == 46340);
    CHECK(BiosDiv(0, 0) == 1 && BiosDiv(1, 0) == 1 && BiosDiv(-1, 0) == -1 && BiosMod(-1, 0) == -1);
    CHECK(BiosDiv(INT32_MIN, -1) == INT32_MIN && BiosMod(INT32_MIN, -1) == 0);
    CHECK(BiosDiv(INT32_MIN, 1) == INT32_MIN && BiosDiv(INT32_MIN, INT32_MIN) == 1);

    // The root is the largest number whose square fits.
    for (uint32_t r = 0; r < 0x10000; r++) {
        CHECK(BiosSqrt(r * r) == r);
        if (r) CHECK(BiosSqrt(r * r - 1) == r - 1);
    }
    CHECK(BiosSqrt(0xFFFFFFFF) == 0xFFFF);

    // Axes and diagonals.
    for (int32_t v = 1; v <= 32767; v++) {
        int16_t p = (int16_t)v, n = (int16_t)-v;
        CHECK(BiosArcTan2(p, 0) == 0 && BiosArcTan2(0, p) == 0x4000 && BiosArcTan2(n, 0) == 0x8000 && BiosArcTan2(0, n) == 0xC000);
        CHECK(BiosArcTan2(p, p) == 0x2000 && BiosArcTan2(n, p) == 0x6000 && BiosArcTan2(n, n) == 0xA000 && BiosArcTan2(p, n) == 0xE000);
    }
    CHECK(BiosArcTan2(-32768, 0) == 0x8000 && BiosArcTan2(0, -32768) == 0xC000 && BiosArcTan2(-32768, -32768) == 0xA000);

    // Every direction with both sides up to 4096, then random ones over the full range.
    uint64_t n = 0, differ = 0, by[8] = { 0 }, step12 = 0, step13 = 0, step6 = 0;
    double worst = 0;
    uint32_t s = 1;
    for (int64_t i = 0; i < 8193LL * 8193 + 200000000; i++) {
        int16_t x, y;
        if (i < 8193LL * 8193) { x = (int16_t)(i % 8193 - 4096); y = (int16_t)(i / 8193 - 4096); }
        else { s ^= s << 13; s ^= s >> 17; s ^= s << 5; x = (int16_t)s; y = (int16_t)(s >> 16); }
        uint16_t a = BiosArcTan2(x, y), b = rounded_down(x, y);
        int32_t d = abs((int16_t)(a - b));
        double e = fabs(remainder(a - atan2(y, x) * 32768 / 3.14159265358979323846, 65536));
        if (e > worst) worst = e;
        n++;
        differ += d != 0;
        by[d < 7 ? d : 7]++;
        step12 += a >> 12 != b >> 12;                                                   // 16 directions
        step13 += (((int16_t)a + 0x1000) >> 13 & 7) != (((int16_t)b + 0x1000) >> 13 & 7); // 8 directions
        step6 += (uint16_t)(a + 0x20) >> 6 != (uint16_t)(b + 0x20) >> 6;                 // sine table
        if (i == 8193LL * 8193 - 1 || i == 8193LL * 8193 + 200000000 - 1) {
            printf("%s: %llu directions, %.2f%% differ from atan2(); by 1: %llu, 2: %llu, 3: %llu, 4 or more: %llu\n",
                   i < 8193LL * 8193 ? "sides up to 4096" : "random", (unsigned long long)n, 100.0 * (double)differ / (double)n,
                   (unsigned long long)by[1], (unsigned long long)by[2], (unsigned long long)by[3],
                   (unsigned long long)(by[4] + by[5] + by[6] + by[7]));
            printf("  other result after rounding to 16 directions: %llu, 8 directions: %llu, 1024 (sine table): %llu\n",
                   (unsigned long long)step12, (unsigned long long)step13, (unsigned long long)step6);
            printf("  largest distance from the exact angle: %.2f\n", worst);
            n = differ = step12 = step13 = step6 = 0;
            worst = 0;
            for (int k = 0; k < 8; k++) by[k] = 0;
        }
    }
    CHECK(worst < 4);
    printf("%s\n", bad ? "FAILED" : "ok");
    return bad != 0;
}
