/* A small deterministic game, the same as toy.js: four players and four enemies on a grid. */
#include <stdint.h>
#include <string.h>

struct toy { uint32_t rng; int32_t px[4], py[4]; int32_t ex[4]; uint32_t ehit[4]; uint32_t frame; };
enum { TOY_REGIONS = 3 };
static const char *const toy_regions[TOY_REGIONS] = { "rng", "players", "enemies" };

static uint32_t toy_rand(struct toy *t) { t->rng = t->rng * 1103515245u + 12345u; return t->rng >> 16; }

static void toy_init(struct toy *t, uint32_t seed, const uint8_t *save, uint32_t len)
{
    memset(t, 0, sizeof *t);
    t->rng = seed;
    for (uint32_t i = 0; i < len; i++) t->rng = t->rng * 31 + save[i];
    for (int i = 0; i < 4; i++) t->ex[i] = (int32_t)(toy_rand(t) % 240);
}

static void toy_run(struct toy *t, const uint16_t keys[4], uint8_t cpu)
{
    for (int i = 0; i < 4; i++) {
        uint16_t k = cpu >> i & 1 ? (uint16_t)(toy_rand(t) & 0xF1) : keys[i];
        t->px[i] += (k >> 4 & 1) - (k >> 5 & 1);
        t->py[i] += (k >> 7 & 1) - (k >> 6 & 1);
        if (k & 1) { int e = (int)(toy_rand(t) & 3); t->ehit[e] += (uint32_t)(i + 1); t->ex[e] += t->px[i] & 7; }
    }
    for (int i = 0; i < 4; i++) t->ex[i] += (int32_t)(toy_rand(t) % 3) - 1;
    t->frame++;
}

static uint32_t toy_fnv(const void *p, uint32_t n)
{
    const uint8_t *b = p;
    uint32_t h = 2166136261u;
    while (n--) h = (h ^ *b++) * 16777619u;
    return h;
}
static uint64_t toy_hash(const struct toy *t, uint32_t r[TOY_REGIONS])
{
    r[0] = toy_fnv(&t->rng, 4);
    r[1] = toy_fnv(t->px, 32);
    r[2] = toy_fnv(t->ex, 32);
    return (uint64_t)(r[0] ^ r[1] * 3) << 32 | (r[2] ^ t->frame);
}
