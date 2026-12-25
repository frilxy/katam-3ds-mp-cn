// The arithmetic of the GBA's BIOS, bit for bit, in integers.
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

int32_t BiosDiv(int32_t num, int32_t den);
int32_t BiosMod(int32_t num, int32_t den);
uint16_t BiosSqrt(uint32_t v);

// tan: 1.14 fixed point. Result: 0x10000 is a full turn. Good up to a tangent of 1 either way.
int16_t BiosArcTan(int16_t tan);
// 0 to 0xFFFF, counter-clockwise from the x axis. (0, 0) gives 0.
uint16_t BiosArcTan2(int16_t x, int16_t y);

#ifdef __cplusplus
}
#endif
