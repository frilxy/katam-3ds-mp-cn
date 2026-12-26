/* Toy game with chaotic state. Every input and CPU flag is mixed into h with a
 * bijection, so one wrong input at any frame changes every later hash. */
#ifndef TOY_H
#define TOY_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond, ...) do { if (!(cond)) { \
    printf("FAIL %s:%d: %s  ", __FILE__, __LINE__, #cond); printf(" " __VA_ARGS__); \
    printf("\n"); fflush(stdout); exit(1); } } while (0)

typedef struct {
    uint64_t h, rng;
    uint32_t frame;
    int32_t pos[4], vel[4];
    uint8_t ram[128];
} toy_state;

static inline uint64_t toy_mix(uint64_t x)
{
    x ^= x >> 30; x *= 0xBF58476D1CE4E5B9u;
    x ^= x >> 27; x *= 0x94D049BB133111EBu;
    return x ^ x >> 31;
}

/* Test random numbers (splitmix64). */
static inline uint64_t rnd(uint64_t *s)
{
    *s += 0x9E3779B97F4A7C15u;
    return toy_mix(*s);
}

static inline uint32_t rnd_below(uint64_t *s, uint32_t n) { return (uint32_t)(rnd(s) % n); }

/* Most saves in one tick with rollback limit r and save interval k: every k-th
 * of r guessed frames, or one more after an unlucky start (k > 2). 60th frames
 * only add one if k does not divide 60. Stalled ticks run one guessed frame less. */
static inline int most_saves(int r, int k, int stalled)
{
    r -= stalled;
    if (r < 1) return 0;
    return (k > 2 && r > 1 ? 1 + (r - 1 + k - 1) / k : (r + k - 1) / k) + (60 % k != 0);
}

static inline void toy_init(toy_state *t, const uint8_t *save, uint32_t len, uint32_t seed)
{
    memset(t, 0, sizeof *t);
    t->rng = seed;
    t->h = seed;
    for (uint32_t i = 0; i < len; i++)
        t->h = toy_mix(t->h ^ save[i]) + 1;
}

static inline void toy_advance(toy_state *t, const uint16_t in[4], uint8_t cpu)
{
    uint64_t packed = (uint64_t)cpu << 40;
    for (int s = 0; s < 4; s++) {
        uint16_t k = in[s];
        packed |= (uint64_t)k << (10 * s);
        if (cpu >> s & 1)
            k = (uint16_t)(toy_mix(t->rng + (uint64_t)s) & 0x3FF);
        uint32_t v = (uint32_t)t->vel[s] * 3u + k + ((uint32_t)t->pos[(s + 1) & 3] >> 3);
        t->vel[s] = (int32_t)v;
        t->pos[s] = (int32_t)((uint32_t)t->pos[s] + v);
        t->ram[((uint32_t)t->pos[s] ^ k) % sizeof t->ram] ^= (uint8_t)(v >> 5);
    }
    t->rng = toy_mix(t->rng + 0x9E3779B97F4A7C15u);
    t->h = toy_mix(t->h ^ packed) + t->frame;
    t->frame++;
}

static inline uint64_t toy_hash(const toy_state *t)
{
    uint64_t h = t->h ^ toy_mix(t->rng) ^ toy_mix(t->frame + 77u);
    for (int i = 0; i < 4; i++)
        h = toy_mix(h ^ ((uint64_t)(uint32_t)t->pos[i] << 32 | (uint32_t)t->vel[i]));
    for (size_t i = 0; i < sizeof t->ram; i++)
        h = toy_mix(h ^ t->ram[i]);
    return h;
}

#endif
