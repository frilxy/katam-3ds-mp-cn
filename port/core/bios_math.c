// The arithmetic of the GBA's BIOS (calls 06h, 08h, 09h and 0Ah), bit for bit.
//
// Enemies aim with these results, so they must equal the original's, and they must be the same
// on every machine. Hence no floating point.
//
// Sources
//   [G] GBATEK, "BIOS Arithmetic Functions": arguments, results, ranges.
//   [D] Two published listings of the BIOS that agree with each other (camthesaxman/gba_bios,
//       JimB16/GBABios): the constants, the shifts and the choice of case below.
//   [H] Values reported from a console (RavenCore, pull request 24): the last constant, and what
//       a division by zero returns.
#include "bios_math.h"

// [G] The quotient is cut off towards zero and the remainder has the sign of num.
// The most negative number divided by -1 stays what it is, remainder 0: the BIOS divides the
// amounts, unsigned [D].
//
// Division by zero: 0, 1 and -1 give 1, 1 and -1, remainder num [H]. For any other number the
// console never returns [G][H], so the game cannot rely on a result. The same rule goes on here;
// no source says anything about that case.
int32_t BiosDiv(int32_t num, int32_t den)
{
    if (den == 0)
        return num < 0 ? -1 : 1;
    if (den == -1)
        return (int32_t)(0u - (uint32_t)num);
    return num / den;
}

int32_t BiosMod(int32_t num, int32_t den)
{
    if (den == 0)
        return num;
    if (den == -1)
        return 0;
    return num % den;
}

// [G] The root, cut off. The BIOS gets there by repeated averaging [D], starting at a power of
// two that is not below the root and stopping when the value no longer falls. That ends exactly
// at the cut-off root, so the method does not show in the result.
uint16_t BiosSqrt(uint32_t v)
{
    uint32_t root = 0, bit;

    for (bit = 0x8000; bit; bit >>= 1)
        if ((root | bit) * (root | bit) <= v)
            root |= bit;
    return (uint16_t)root;
}

// [D] a = -(tan * tan), then a polynomial in a, then times tan. Every product is cut off towards
// minus infinity. The last constant also stands in [H]; the listings give all of them.
static int32_t ArcTan(int32_t tan)
{
    static const int32_t add[] = { 0x390, 0x91C, 0xFB6, 0x16AA, 0x2081, 0x3651, 0xA2F9 };
    int32_t a = -((tan * tan) >> 14), v = 0xA9;
    uint32_t i;

    for (i = 0; i < sizeof add / sizeof *add; i++)
        v = (int32_t)((uint32_t)v * (uint32_t)a) >> 14, v += add[i];
    return (int32_t)((uint32_t)tan * (uint32_t)v) >> 16;
}

int16_t BiosArcTan(int16_t tan)
{
    return (int16_t)ArcTan(tan);
}

// [D] The smaller side is divided by the larger one, which keeps the tangent within 1. On a
// diagonal y / x is taken, except in the third quadrant.
uint16_t BiosArcTan2(int16_t x, int16_t y)
{
    int32_t w = x < 0 ? -x : x, h = y < 0 ? -y : y;

    if (y == 0)
        return x < 0 ? 0x8000 : 0;
    if (x == 0)
        return y < 0 ? 0xC000 : 0x4000;
    if (w > h || (w == h && !(x < 0 && y < 0)))
        return (uint16_t)((x < 0 ? 0x8000 : 0) + ArcTan(y * 0x4000 / x));
    return (uint16_t)((y < 0 ? 0xC000 : 0x4000) - ArcTan(x * 0x4000 / y));
}
