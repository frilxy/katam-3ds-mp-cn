#include "sha1.h"
#include <string.h>

static inline uint32_t rol(uint32_t v, int n) { return v << n | v >> (32 - n); }

// All 80 rounds are written out: the names move instead of the values.
#define NEXT(i) (w[(i) & 15] = rol(w[(i + 13) & 15] ^ w[(i + 8) & 15] ^ w[(i + 2) & 15] ^ w[(i) & 15], 1))
#define ROUND(a, b, c, d, e, f, k, x) e += rol(a, 5) + (f) + k + (x), b = rol(b, 30)
#define FIRST(a, b, c, d, e, i) ROUND(a, b, c, d, e, d ^ (b & (c ^ d)), 0x5A827999, w[i] = big(p, i))
#define CH(a, b, c, d, e, i) ROUND(a, b, c, d, e, d ^ (b & (c ^ d)), 0x5A827999, NEXT(i))
#define PAR1(a, b, c, d, e, i) ROUND(a, b, c, d, e, b ^ c ^ d, 0x6ED9EBA1, NEXT(i))
#define MAJ(a, b, c, d, e, i) ROUND(a, b, c, d, e, (b & c) + (d & (b ^ c)), 0x8F1BBCDC, NEXT(i))
#define PAR2(a, b, c, d, e, i) ROUND(a, b, c, d, e, b ^ c ^ d, 0xCA62C1D6, NEXT(i))
#define FIVE(R, i) R(a, b, c, d, e, i); R(e, a, b, c, d, i + 1); R(d, e, a, b, c, i + 2); R(c, d, e, a, b, i + 3); R(b, c, d, e, a, i + 4)
#define TWENTY(R, i) FIVE(R, i); FIVE(R, i + 5); FIVE(R, i + 10); FIVE(R, i + 15)

static inline uint32_t big(const uint8_t *p, int i) {
    uint32_t x;
    memcpy(&x, p + i * 4, 4);
    return __builtin_bswap32(x);
}

static void do_block(uint32_t h[5], const uint8_t *p) {
    uint32_t w[16], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    FIVE(FIRST, 0); FIVE(FIRST, 5); FIVE(FIRST, 10);
    FIRST(a, b, c, d, e, 15); CH(e, a, b, c, d, 16); CH(d, e, a, b, c, 17); CH(c, d, e, a, b, 18); CH(b, c, d, e, a, 19);
    TWENTY(PAR1, 20);
    TWENTY(MAJ, 40);
    TWENTY(PAR2, 60);
    h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
}

void sha1_init(Sha1 *s) {
    static const uint32_t start[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    memset(s, 0, sizeof *s);
    memcpy(s->h, start, sizeof start);
}

void sha1_update(Sha1 *s, const void *data, size_t len) {
    const uint8_t *p = data;
    size_t have = s->bytes & 63;
    if (!len) return;
    s->bytes += len;
    if (have) {
        size_t take = 64 - have < len ? 64 - have : len;
        memcpy(s->block + have, p, take);
        p += take, len -= take;
        if (have + take < 64) return;
        do_block(s->h, s->block);
    }
    for (; len >= 64; p += 64, len -= 64) do_block(s->h, p);
    if (len) memcpy(s->block, p, len);
}

void sha1_final(Sha1 *s, uint8_t out[20]) {
    uint64_t bits = s->bytes * 8;
    uint8_t pad[72] = {0x80};
    size_t n = 64 - ((s->bytes + 8) & 63);
    for (int i = 0; i < 8; i++) pad[n + i] = (uint8_t)(bits >> (56 - 8 * i));
    sha1_update(s, pad, n + 8);
    for (int i = 0; i < 20; i++) out[i] = (uint8_t)(s->h[i / 4] >> (24 - 8 * (i % 4)));
}
