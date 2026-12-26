// The four tone and noise channels of the GBA, from their registers to sound. No game types, so the
// host test can use it alone. Levels and formulas are GBATEK's.
#pragma once
#include <stdint.h>

#define PSG_MAX_BLOCK 600

typedef struct PsgRegs {
    uint8_t nr1[5], nr2[5], nr3[5], nr4[5]; // NRx0 to NRx4; NR20 and NR40 do not exist
    uint8_t nr50, nr51;                     // volume of both sides, channels of both sides
    uint8_t share;                          // SOUNDCNT_H bits 0-1: 25, 50, 100 %
    uint8_t on;                             // SOUNDCNT_X bit 7
    uint8_t wave[2][16];
} PsgRegs;

typedef struct PsgTone { // a wave of 32 or 64 digits, zero on average
    uint32_t phase, step, key; // one turn is 2^32
    int bits;
    int32_t digit[64], sum[64];
} PsgTone;

typedef struct PsgChannel {
    uint8_t on, volume, pace, up, timer, timed;
    uint16_t length;
    int32_t left, right; // gain now, in 16.16
} PsgChannel;

typedef struct Psg {
    uint32_t rate, tick_len, tick_left;
    unsigned tick;
    PsgChannel ch[4];
    PsgTone tone[3];
    uint16_t pitch, pitch_reg; // channel 1, which the sweep can move
    uint8_t sweep_timer, sweep_on;
    uint32_t shift, clock, clock_step, clock_inv;
    int32_t level;
    int32_t past[2][22]; // of the filter
} Psg;

void PsgReset(Psg *p, uint32_t rate);
// Bit 7 of NRx4 was written; ch 0 to 3. `age`: this many samples ago.
void PsgStart(Psg *p, const PsgRegs *r, int ch, uint32_t age);
// Adds n samples to both sides, in the scale of a 16-bit sample.
void PsgRender(Psg *p, const PsgRegs *r, int32_t *left, int32_t *right, int n);
